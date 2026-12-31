/* IDE hard disks (src/ide/ide.c): a sector the disk does not have ends the
   command with ERR and "ID not found", as ATA says: the sectors before it are
   transferred, the registers name the sector that failed, nothing outside the
   disk is touched, and the next command works. The same for one the host
   cannot read ("uncorrectable data"). By PIO, multiple and DMA; LBA and CHS. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "hdd.h"
#include "hdd_file.h"
#include "ide.h"
#include "io.h"
#include "pic.h"
#include "scsi.h"
#include "scsi_cd.h"
#include "scsi_zip.h"
#include "timer.h"
#include "x86.h"

void writeidel(int ide_board, uint32_t val);
uint32_t readidel(int ide_board);

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: %s: ", __FILE__, __LINE__, what);                                           \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                        fflush(stdout);                                                                                          \
                }                                                                                                                \
        } while (0)

#define CYL 20
#define HEADS 4
#define SPT 17
#define TOTAL (CYL * HEADS * SPT)

/* The rest of the emulator, as ide.c sees it. */
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX]; /* the CPU's variables (cpu_ctx.h): tsc */
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
PcemHDC hdc[7];
PIC pic2;
int readflash, romset;
ATAPI *atapi;
scsi_device_t scsi_cd, scsi_zip;
uint64_t TIMER_USEC = 1;
static int irqs;
void pclog(const char *format, ...) { (void)format; }
void fatal(const char *format, ...) {
        fprintf(stdout, "fatal: %s\n", format);
        exit(1);
}
void picint(uint16_t num) { irqs++; }
void picintc(uint16_t num) {}
void timer_enable(pc_timer_t *timer) { timer->enabled = 1; }
void timer_disable(pc_timer_t *timer) { timer->enabled = 0; }
void timer_add(pc_timer_t *timer, void (*callback)(void *p), void *p, int start) { timer->enabled = start; }
void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                   uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                   void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv) {}
void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                      uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                      void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv) {}
int hdd_controller_current_is_ide() { return 1; }
void scsi_bus_atapi_init(scsi_bus_t *bus, scsi_device_t *device, int id, struct atapi_device_t *atapi_dev) {}
void atapi_command_start(atapi_device_t *d, uint8_t features) {}
uint16_t atapi_data_read(atapi_device_t *d) { return 0; }
void atapi_data_write(atapi_device_t *d, uint16_t val) {}
void atapi_process_packet(atapi_device_t *d) {}
uint8_t atapi_read_drq(atapi_device_t *d) { return 0; }
uint8_t atapi_read_iir(atapi_device_t *d) { return 0; }
void atapi_reset(atapi_device_t *d) {}

/* The disk: sector n starts as n repeated. bad = a sector the host cannot
   read or write. */
static uint32_t disk[TOTAL][128];
static int bad = -1;
static int outside; /* transfers asked of the disk that it does not have */

static void fresh_disk(void) {
        int s, i;
        for (s = 0; s < TOTAL; s++)
                for (i = 0; i < 128; i++)
                        disk[s][i] = s * 0x10001 + i;
        bad = -1;
        outside = 0;
}
static int inside(int offset, int n) {
        if (offset < 0 || offset + n > TOTAL)
                outside++;
        if (offset < 0 || offset >= TOTAL)
                return 0;
        return offset + n > TOTAL ? TOTAL - offset : n;
}
void hdd_load(hdd_file_t *hdd, int d, const char *fn) {
        memset(hdd, 0, sizeof(*hdd));
        if (d == 0) {
                hdd->f = disk;
                hdd->spt = SPT;
                hdd->hpc = HEADS;
                hdd->tracks = CYL;
                hdd->sectors = TOTAL;
        }
}
void hdd_close(hdd_file_t *hdd) { hdd->f = NULL; }
int hdd_sectors_available(hdd_file_t *hdd, int offset, int n) {
        if (offset < 0 || offset >= TOTAL)
                return 0;
        return offset + n > TOTAL ? TOTAL - offset : n;
}
int hdd_read_sectors(hdd_file_t *hdd, int offset, int n, void *b) {
        int ok = inside(offset, n);
        if (bad >= offset && bad < offset + n)
                return 1;
        if (ok)
                memcpy(b, disk[offset], ok * 512);
        return ok != n;
}
int hdd_write_sectors(hdd_file_t *hdd, int offset, int n, void *b) {
        int ok = inside(offset, n);
        if (bad >= offset && bad < offset + n)
                return 1;
        if (ok)
                memcpy(disk[offset], b, ok * 512);
        return ok != n;
}
int hdd_format_sectors(hdd_file_t *hdd, int offset, int n) {
        int ok = inside(offset, n);
        if (ok)
                memset(disk[offset], 0, ok * 512);
        return ok != n;
}

/* The bus master: it takes what the drive gives, and gives data[]. */
static uint32_t data[256][128];
static int dma_sectors, dma_irqs;
static int dma_read(int channel, uint8_t *d, int size, void *p) {
        memcpy(data[dma_sectors++], d, size);
        return 0;
}
static int dma_write(int channel, uint8_t *d, int size, void *p) {
        memcpy(d, data[dma_sectors++], size);
        return 0;
}
static void dma_irq(int channel, void *p) { dma_irqs++; }

/* Lets the drive work until it is not busy. */
static int wait_ready(void) {
        int i;
        for (i = 0; i < 2000 && (readide(0, 0x3f6) & BUSY_STAT); i++) {
                ide_timer[0].enabled = 0;
                callbackide(0);
        }
        return readide(0, 0x3f6);
}

static void set_lba(uint32_t lba, int count) {
        writeide(0, 0x1f6, 0xe0 | (lba >> 24));
        writeide(0, 0x1f2, count);
        writeide(0, 0x1f3, lba);
        writeide(0, 0x1f4, lba >> 8);
        writeide(0, 0x1f5, lba >> 16);
}
static void set_chs(int c, int h, int s, int count) {
        writeide(0, 0x1f6, 0xa0 | h);
        writeide(0, 0x1f2, count);
        writeide(0, 0x1f3, s);
        writeide(0, 0x1f4, c);
        writeide(0, 0x1f5, c >> 8);
}
static uint32_t get_lba(void) {
        return readide(0, 0x1f3) | (readide(0, 0x1f4) << 8) | (readide(0, 0x1f5) << 16) | ((readide(0, 0x1f6) & 15) << 24);
}

enum { PIO, MULTIPLE, DMA };
static const char *mode_name[] = {"PIO", "multiple", "DMA"};
static const uint8_t read_cmd[] = {0x20, 0xc4, 0xc8}, write_cmd[] = {0x30, 0xc5, 0xca};

/* Sends a command and moves its sectors through data[]. Returns how many. */
static int transfer(int mode, int write, int count) {
        int n = 0, i;
        dma_sectors = dma_irqs = 0;
        irqs = 0;
        writeide(0, 0x1f7, write ? write_cmd[mode] : read_cmd[mode]);
        if (mode == DMA) {
                wait_ready();
                return dma_sectors;
        }
        while ((wait_ready() & (DRQ_STAT | ERR_STAT)) == DRQ_STAT && n < count) {
                for (i = 0; i < 128; i++) {
                        if (write)
                                writeidel(0, data[n][i]);
                        else
                                data[n][i] = readidel(0);
                }
                n++;
        }
        wait_ready();
        return n;
}

static void check_ok(const char *what) {
        uint8_t st = readide(0, 0x3f6);
        CHECK((st & (BUSY_STAT | READY_STAT | ERR_STAT)) == READY_STAT, "status %02X, wanted ready and no error", st);
}
static void check_error(const char *what, uint8_t error) {
        uint8_t st = readide(0, 0x3f6);
        CHECK((st & (BUSY_STAT | READY_STAT | DRQ_STAT | ERR_STAT)) == (READY_STAT | ERR_STAT), "status %02X, wanted ready and error",
              st);
        CHECK(readide(0, 0x1f1) == error, "error register %02X, wanted %02X", readide(0, 0x1f1), error);
        CHECK(irqs > 0, "no interrupt");
        CHECK(outside == 0, "the drive asked the image for sectors it does not have");
        outside = 0;
}
static void check_disk(const char *what, int from, int n) {
        int s, i;
        for (s = 0; s < TOTAL; s++)
                for (i = 0; i < 128; i++) {
                        uint32_t want = (s >= from && s < from + n) ? data[s - from][i] : (uint32_t)(s * 0x10001 + i);
                        if (disk[s][i] != want) {
                                CHECK(0, "sector %i of the disk is wrong", s);
                                return;
                        }
                }
}
static void fill_data(void) {
        int s, i;
        for (s = 0; s < 256; s++)
                for (i = 0; i < 128; i++)
                        data[s][i] = 0xa5000000 + s * 256 + i;
}

/* count sectors from lba on; good of them exist or can be read. */
static void one(int mode, int write, uint32_t lba, int count, int good, uint8_t error) {
        char what[100];
        int n, i;
        int bad_was = bad;
        fresh_disk();
        bad = bad_was;
        snprintf(what, sizeof(what), "%s %s of %i at %u", mode_name[mode], write ? "write" : "read", count, lba);
        fill_data();
        set_lba(lba, count & 0xff);
        n = transfer(mode, write, count);
        if (error) {
                check_error(what, error);
                CHECK(get_lba() == lba + good, "the registers say sector %u, wanted %u", get_lba(), lba + good);
                CHECK(readide(0, 0x1f2) == ((count - good) & 0xff), "sector count %i, wanted %i", readide(0, 0x1f2), count - good);
        } else
                check_ok(what);
        if (mode == DMA)
                CHECK(dma_irqs > 0, "no interrupt for the bus master");
        if (write) {
                check_disk(what, lba, good);
        } else {
                CHECK(n == good, "%i sectors read, wanted %i", n, good);
                for (i = 0; i < good * 128; i++)
                        if (data[i / 128][i % 128] != (lba + i / 128) * 0x10001 + i % 128) {
                                CHECK(0, "sector %u reads wrong", lba + i / 128);
                                break;
                        }
        }
}

static void simple(const char *what, uint8_t cmd, uint8_t error, int from, int zeroed) {
        int i, s;
        irqs = 0;
        writeide(0, 0x1f7, cmd);
        if (cmd == 0x50)
                for (i = 0; i < 128; i++)
                        writeidel(0, 0);
        wait_ready();
        if (error)
                check_error(what, error);
        else
                check_ok(what);
        for (s = 0; s < TOTAL; s++) {
                uint32_t want = (s >= from && s < from + zeroed) ? 0 : (uint32_t)(s * 0x10001 + 5);
                if (disk[s][5] != want) {
                        CHECK(0, "sector %i of the disk is wrong", s);
                        break;
                }
        }
        fresh_disk();
}

int main(int argc, char **argv) {
        const char *what = "setup";
        int mode, write, i;

        hdc[0].spt = SPT;
        hdc[0].hpc = HEADS;
        hdc[0].tracks = CYL;
        cdrom_channel = -1;
        resetide();
        ide_set_bus_master(dma_read, dma_write, dma_irq, NULL);
        fresh_disk();
        set_lba(0, 8);
        writeide(0, 0x1f7, 0xc6); /* blocks of 8 for the multiple commands */
        wait_ready();
        check_ok("set multiple mode");

        for (mode = PIO; mode <= DMA; mode++)
                for (write = 0; write < 2; write++) {
                        one(mode, write, 0, 1, 1, 0);
                        one(mode, write, 100, 20, 20, 0);
                        one(mode, write, TOTAL - 256, 256, 256, 0);
                        one(mode, write, TOTAL - 1, 1, 1, 0);
                        one(mode, write, TOTAL, 1, 0, 0x10);
                        one(mode, write, TOTAL - 2, 5, 2, 0x10);
                        one(mode, write, TOTAL - 10, 32, 10, 0x10);
                        one(mode, write, 0x0ffffff0, 3, 0, 0x10);
                        one(mode, write, 5, 4, 4, 0); /* the drive works after an error */
                }

        /* A sector the host cannot read. */
        for (mode = PIO; mode <= DMA; mode++) {
                bad = 303;
                one(mode, 0, 300, 9, 3, 0x40);
                bad = 303;
                one(mode, 0, 303, 1, 0, 0x40);
                bad = -1;
                one(mode, 0, 300, 9, 9, 0);
        }
        fresh_disk();
        bad = 300;
        what = "write to a sector the host cannot write";
        fill_data();
        set_lba(300, 1);
        transfer(PIO, 1, 1);
        CHECK(readide(0, 0x3f6) & ERR_STAT, "no error");
        fresh_disk();

        /* Verify and format. */
        set_lba(TOTAL - 4, 4);
        simple("verify", 0x40, 0, 0, 0);
        set_lba(TOTAL - 4, 6);
        simple("verify over the end", 0x40, 0x10, 0, 0);
        CHECK(get_lba() == TOTAL, "verify over the end stops at %u", get_lba());
        set_lba(TOTAL + 9, 1);
        simple("verify outside", 0x40, 0x10, 0, 0);
        set_chs(CYL - 1, 3, 1, SPT);
        simple("format", 0x50, 0, TOTAL - SPT, SPT);
        set_chs(CYL, 0, 1, SPT);
        simple("format outside", 0x50, 0x10, 0, 0);

        /* Recalibrate and seek: the low four bits are the step rate of the AT's
           disk controller. The Award 286 BIOS 3.01 recalibrates with 1Fh. */
        for (i = 0; i < 16; i++) {
                char name[40];
                snprintf(name, sizeof(name), "recalibrate, command %02X", 0x10 | i);
                set_chs(3, 0, 1, 1);
                simple(name, 0x10 | i, 0, 0, 0);
                CHECK(irqs == 1, "%s: %i interrupts", name, irqs);
                snprintf(name, sizeof(name), "seek, command %02X", 0x70 | i);
                set_chs(3, 0, 1, 1);
                simple(name, 0x70 | i, 0, 0, 0);
                CHECK(irqs == 1, "%s: %i interrupts", name, irqs);
        }

        /* Cylinder, head and sector. */
        for (write = 0; write < 2; write++) {
                static const struct {
                        int c, h, s, good;
                } at[] = {{0, 0, 1, 1},       {CYL - 1, HEADS - 1, SPT, 1}, {0, 0, 0, 0},     {3, 2, 0, 0},
                          {3, 2, SPT + 1, 0}, {3, HEADS, 1, 0},             {CYL, 0, 1, 0}, {65535, 15, 255, 0}};
                for (i = 0; i < (int)(sizeof(at) / sizeof(at[0])); i++) {
                        char name[80];
                        what = name;
                        fresh_disk();
                        fill_data();
                        snprintf(name, sizeof(name), "%s at C %i H %i S %i", write ? "write" : "read", at[i].c, at[i].h, at[i].s);
                        set_chs(at[i].c, at[i].h, at[i].s, 1);
                        transfer(PIO, write, 1);
                        if (at[i].good)
                                check_ok(name);
                        else {
                                check_error(name, 0x10);
                                check_disk(name, 0, 0);
                        }
                }
        }

        /* IDENTIFY DEVICE. Words 4 and 5, the bytes of a track and of a sector,
           are those of an ATA-1 disk; the Bochs BIOS takes its sector size
           from there and reads nothing if it is 0. */
        {
                uint16_t id[256];
                what = "identify";
                fresh_disk();
                set_lba(0, 1);
                writeide(0, 0x1f7, 0xec);
                wait_ready();
                check_ok(what);
                for (i = 0; i < 256; i++)
                        id[i] = readidew(0);
                CHECK(id[1] == CYL && id[3] == HEADS && id[6] == SPT, "identify: geometry %i/%i/%i", id[1], id[3], id[6]);
                CHECK(id[4] == SPT * 512 && id[5] == 512, "identify: %i bytes per track, %i per sector", id[4], id[5]);
                CHECK((id[60] | id[61] << 16) == TOTAL, "identify: %i sectors", id[60] | id[61] << 16);
        }

        /* More data read or written than the command has. */
        what = "data port after an error";
        fresh_disk();
        set_lba(TOTAL, 1);
        transfer(PIO, 0, 1);
        for (i = 0; i < 20000000; i++)
                readidew(0);
        for (i = 0; i < 1000; i++)
                writeidew(0, 0x1234);
        check_error(what, 0x10);

        fprintf(stdout, "%d failures\n", failures);
        return failures != 0;
}
