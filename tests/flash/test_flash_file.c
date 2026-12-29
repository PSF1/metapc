/* Where a flash BIOS chip keeps its contents (src/flash/flash_file.c), with the
   Intel chip that uses it: each machine has a file of its own next to its NVR.
   What an operating system writes to the flash of one machine (the ESCD, which
   can make a BIOS switch its floppy controller off) must not reach another with
   the same motherboard, nor the ROM folder. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#define make_dir(d) _mkdir(d)
#else
#include <sys/stat.h>
#define make_dir(d) mkdir(d, 0777)
#endif

#include "ibm.h"
#include "device.h"
#include "intel_flash.h"
#include "mem.h"
#include "mem_bios.h"
#include "model.h"
#include "nvr.h"
#include "rom.h"
#include "rom_probe.h"
#include "timer.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

/* ---------------------------------------------------------------- stand-ins for the emulator */

int romset;
uint8_t *rom;
int rom_probe_active;
mem_mapping_t bios_mapping[8], bios_high_mapping[9];
char custom_bios_path[512];
static int custom;
static const char *machine = "one";
static int nvr_read_only;
uint32_t biosmask = 0x1ffff;

static uint8_t (*chip_read)(uint32_t addr, void *p);
static void (*chip_write)(uint32_t addr, uint8_t val, void *p);
static void *chip;

void pclog(const char *format, ...) {}
void fatal(const char *format, ...) {
        fprintf(stdout, "FAIL: fatal: %s", format);
        exit(1);
}
int custom_bios_active(void) { return custom; }
int xi8088_bios_128kb(void) { return 1; }
void mem_mapping_disable(mem_mapping_t *mapping) {}
void mem_write_nullw(uint32_t addr, uint16_t val, void *p) {}
void mem_write_nulll(uint32_t addr, uint32_t val, void *p) {}
void mem_mapping_add(mem_mapping_t *mapping, uint32_t base, uint32_t size, uint8_t (*read_b)(uint32_t addr, void *p),
                     uint16_t (*read_w)(uint32_t addr, void *p), uint32_t (*read_l)(uint32_t addr, void *p),
                     void (*write_b)(uint32_t addr, uint8_t val, void *p), void (*write_w)(uint32_t addr, uint16_t val, void *p),
                     void (*write_l)(uint32_t addr, uint32_t val, void *p), uint8_t *exec, uint32_t flags, void *p) {
        chip_read = read_b;
        chip_write = write_b;
        chip = p;
}
void timer_add(pc_timer_t *timer, void (*callback)(void *p), void *p, int start_timer) {}

FILE *romfopen(char *fn, char *mode) {
        char s[600];

        snprintf(s, sizeof(s), "flash-test/roms/%s", fn);
        return fopen(s, mode);
}
FILE *nvrfopen(char *fn, char *mode) {
        char s[600];

        if (nvr_read_only && mode[0] == 'w')
                return NULL;
        snprintf(s, sizeof(s), "flash-test/nvr/%s.%s", machine, fn);
        return fopen(s, mode);
}

/* ---------------------------------------------------------------- the tests */

#define ESCD 0x1d000 /* the second data block of an Intel 28F001BX-T */

/* What loadbios() does: the ROM files in rom[] */
static void load_rom(int val) {
        memset(rom, val, 0x40000);
        flash_file_rom_loaded();
}

static void clean(void) {
        remove("flash-test/roms/endeavor/flash.bin");
        remove("flash-test/nvr/one.endeavor.flash.bin");
        remove("flash-test/nvr/two.endeavor.flash.bin");
        remove("flash-test/nvr/one.flash-mine.bin");
        nvr_read_only = 0;
        custom = 0;
        load_rom(0xEE);
}

static int exists(const char *path) {
        FILE *f = fopen(path, "rb");

        if (f)
                fclose(f);
        return f != NULL;
}

/* Runs the machine: returns what its ESCD starts with, and writes val there (-1: writes nothing). */
static int run(const char *name, int val) {
        void *p;
        int was;

        machine = name;
        p = intel_flash_bxt_device.init();
        was = chip_read(ESCD, chip);
        if (val >= 0) {
                chip_write(ESCD, 0x40, chip);
                chip_write(ESCD, val, chip);
                chip_write(ESCD, 0xff, chip);
        }
        intel_flash_bxt_device.close(p);
        return was;
}

static void shared_file(int val) {
        FILE *f = fopen("flash-test/roms/endeavor/flash.bin", "wb");

        for (int c = 0; c < 0x1e000; c++)
                putc(val, f);
        fclose(f);
}

static void test_each_machine_has_its_own(void) {
        clean();
        CHECK(run("one", 0x11) == 0xEE, "a new machine does not start with the flash of the ROM files");
        CHECK(run("one", -1) == 0x11, "the machine does not find what it wrote");
        CHECK(run("two", 0x22) == 0xEE, "a machine sees what another with the same board wrote");
        CHECK(run("one", -1) == 0x11, "a machine lost its flash to another");
        CHECK(run("two", -1) == 0x22, "the second machine does not find what it wrote");
        CHECK(!exists("flash-test/roms/endeavor/flash.bin"), "the flash was written to the ROM folder");
        CHECK(exists("flash-test/nvr/one.endeavor.flash.bin"), "no flash file next to the NVR");
}

/* The file of the ROM folder: what older versions saved, or what came with the ROMs (the Infoway's logo) */
static void test_rom_folder_file_is_the_start(void) {
        FILE *f;

        clean();
        shared_file(0x77);
        CHECK(run("one", 0x11) == 0x77, "the file in the ROM folder is not read");
        CHECK(run("one", -1) == 0x11, "the ROM folder's file hides the machine's own");
        CHECK(run("two", -1) == 0x77, "the ROM folder's file changed");
        f = fopen("flash-test/roms/endeavor/flash.bin", "rb");
        fseek(f, ESCD, SEEK_SET);
        CHECK(getc(f) == 0x77, "the ROM folder's file was written");
        fclose(f);
}

static void test_custom_bios(void) {
        clean();
        shared_file(0x77);
        custom = 1;
        strcpy(custom_bios_path, "C:/some/folder/mine.bin");
        CHECK(run("one", 0x33) == 0xEE, "a custom BIOS took the flash of the board's own");
        CHECK(run("one", -1) == 0x33, "a custom BIOS does not find its flash");
        CHECK(exists("flash-test/nvr/one.flash-mine.bin"), "a custom BIOS's flash file has another name");
        custom = 0;
        CHECK(run("one", -1) == 0x77, "the board's own BIOS took the flash of the custom one");
}

/* The ROM files, or the image under the same name, are another version of the BIOS: the flash
   holds the code of the old one, which must not come back. */
static void test_other_bios_version(void) {
        clean();
        CHECK(run("one", 0x11) == 0xEE, "wrong flash");
        load_rom(0xAA);
        CHECK(run("one", 0x12) == 0xAA, "the old BIOS came back with new ROM files");
        CHECK(run("one", -1) == 0x12, "the flash of the new BIOS was not kept");

        custom = 1;
        strcpy(custom_bios_path, "C:/some/folder/mine.bin");
        CHECK(run("one", 0x33) == 0xAA, "wrong flash");
        strcpy(custom_bios_path, "C:/other/mine.bin");
        load_rom(0xBB);
        CHECK(run("one", -1) == 0xBB, "the old BIOS came back with another image of the same name");
}

/* The settings of a running machine: the new BIOS is chosen and loaded before the chip of the old one closes. */
static void test_bios_changed_while_running(void) {
        void *p;

        clean();
        machine = "one";
        p = intel_flash_bxt_device.init();
        chip_write(ESCD, 0x40, chip);
        chip_write(ESCD, 0x11, chip);
        custom = 1;
        strcpy(custom_bios_path, "C:/some/folder/mine.bin");
        load_rom(0xAA);
        intel_flash_bxt_device.close(p);
        CHECK(run("one", -1) == 0xAA, "the new BIOS image took the flash of the old BIOS");
        custom = 0;
        load_rom(0xEE);
        CHECK(run("one", -1) == 0x11, "the old BIOS lost its flash when another was chosen");
}

/* Files of older versions have no mark of the BIOS they belong to: they are taken as they are. */
static void test_file_without_mark(void) {
        FILE *f;

        clean();
        f = fopen("flash-test/nvr/one.endeavor.flash.bin", "wb");
        for (int c = 0; c < 0x1e000; c++)
                putc(0x66, f);
        fclose(f);
        CHECK(run("one", -1) == 0x66, "a file of an older version is not read");
}

static void test_probe(void) {
        clean();
        shared_file(0x77);
        rom_probe_active = 1;
        CHECK(flash_file_load("endeavor/flash.bin") == NULL, "the ROM probe sees a flash file");
        rom_probe_active = 0;
}

static void test_folder_that_cannot_be_written(void) {
        clean();
        nvr_read_only = 1;
        CHECK(run("one", 0x11) == 0xEE, "wrong flash");
        nvr_read_only = 0;
        CHECK(run("one", -1) == 0xEE, "wrong flash after a failed save");
}

int main(void) {
        rom = malloc(0x40000);
        romset = ROM_ENDEAVOR;
        make_dir("flash-test");
        make_dir("flash-test/roms");
        make_dir("flash-test/roms/endeavor");
        make_dir("flash-test/nvr");

        test_each_machine_has_its_own();
        test_rom_folder_file_is_the_start();
        test_custom_bios();
        test_other_bios_version();
        test_bios_changed_while_running();
        test_file_without_mark();
        test_probe();
        test_folder_that_cannot_be_written();
        clean();
        fprintf(stdout, failures ? "%d FAILED\n" : "ALL PASSED\n", failures);
        return failures ? 1 : 0;
}
