/* The file a flash BIOS chip keeps its contents in. */

#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "mem.h"
#include "mem_bios.h"
#include "nvr.h"
#include "rom.h"
#include "rom_probe.h"

/* The end of the file: which BIOS the chip had when the machine first started with it. The chip
   holds the BIOS's code too, so with another version of the BIOS (new ROM files, or another image
   under the same name) the file is not used: it would bring the old one back. */
#define MARK "MetaPCfl"
#define MARK_SIZE 16

static uint8_t rom_mark[MARK_SIZE];

/* The chip's file and BIOS, from when it was opened for reading: by the time the chip is closed
   the settings may have chosen and loaded another BIOS. */
static char chip_file[256];
static uint8_t chip_mark[MARK_SIZE];

void flash_file_rom_loaded(void) {
        uint64_t hash = 0xcbf29ce484222325ull; /* FNV-1a */

        for (uint32_t c = 0; c <= biosmask; c++)
                hash = (hash ^ rom[c]) * 0x100000001b3ull;
        memcpy(rom_mark, MARK, 8);
        for (int c = 0; c < 8; c++)
                rom_mark[8 + c] = hash >> (c * 8);
}

static void name_file(const char *rel_path) {
        if (custom_bios_active()) {
                /* Each BIOS image has its own file. */
                const char *base = custom_bios_path;

                for (const char *p = custom_bios_path; *p; p++) {
                        if (*p == '/' || *p == '\\')
                                base = p + 1;
                }
                snprintf(chip_file, sizeof(chip_file), "flash-%s", base);
                return;
        }
        /* "endeavor/flash.bin" is "<machine>.endeavor.flash.bin" next to the NVR. */
        snprintf(chip_file, sizeof(chip_file), "%s", rel_path);
        for (char *c = chip_file; *c; c++) {
                if (*c == '/')
                        *c = '.';
        }
}

/* Non-zero if the file is of the BIOS in rom[], or has no mark (older versions wrote none). */
static int same_bios(FILE *f) {
        uint8_t mark[MARK_SIZE];
        int same = 1;

        if (!fseek(f, -MARK_SIZE, SEEK_END) && fread(mark, MARK_SIZE, 1, f) == 1 && !memcmp(mark, MARK, 8))
                same = !memcmp(mark, rom_mark, MARK_SIZE);
        fseek(f, 0, SEEK_SET);
        return same;
}

FILE *flash_file_load(char *rel_path) {
        FILE *f;

        /* The flash file is the state a machine saved, not one of its ROMs: the probe has none. */
        if (rom_probe_active)
                return NULL;
        name_file(rel_path);
        memcpy(chip_mark, rom_mark, MARK_SIZE);
        f = nvrfopen(chip_file, "rb");
        if (f) {
                if (same_bios(f))
                        return f;
                pclog("Flash: %s is of another BIOS, not used\n", chip_file);
                fclose(f);
                return NULL;
        }
        return custom_bios_active() ? NULL : romfopen(rel_path, "rb");
}

FILE *flash_file_save(void) {
        if (rom_probe_active)
                return NULL;
        return nvrfopen(chip_file, "wb");
}

void flash_file_save_end(FILE *f) {
        fwrite(chip_mark, MARK_SIZE, 1, f);
        fclose(f);
}
