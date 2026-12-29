/* The floppy controller, the drives and the disk images together
   (src/floppy/fdc.c, fdd.c, src/disc, src/fdi2raw.c), used through the ports
   as a BIOS does, with MetaPC's own timers: IMG images of every PC format and
   FDI images with PC tracks are read whole; sectors are written and tracks
   formatted; what a disk or a drive does not have ends in an error, in a
   bounded time, and no parameter makes the controller write outside its
   memory.

   Run "test-floppy DIR" for everything, or "DIR CASE" for one case. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "disc.h"
#include "disc_fdi.h"
#include "disc_img.h"
#include "dma.h"
#include "fdc.h"
#include "fdd.h"
#include "io.h"
#include "pic.h"
#include "sound_drives.h"
#include "timer.h"
#include "x86.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                        fflush(stdout);                                                                                          \
                }                                                                                                                \
        } while (0)

/* The rest of the emulator. */
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX]; /* the CPU's variables (cpu_ctx.h): tsc */
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
int AT = 1, romset, readflash;
int isa_cycles;
static int irqs;
void pclog(const char *format, ...) { (void)format; }
void fatal(const char *format, ...) {
        fprintf(stdout, "FAIL fatal: %s\n", format);
        exit(1);
}
void picint(uint16_t num) { irqs++; }
void picintc(uint16_t num) {}
void drivesnd_fdd_motor(int drive, int on) {}
void drivesnd_fdd_seek(int drive, int track) {}
char *get_extension(char *s) {
        char *p = strrchr(s, '.');
        return p ? p + 1 : s + strlen(s);
}
void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                   uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                   void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv) {}
void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                      uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                      void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *), void *priv) {}

/* DMA channel 2: dma_len bytes to or from dma_buf, then terminal count. */
static uint8_t dma_buf[65536];
static int dma_len, dma_pos;
int dma_channel_write(int channel, uint16_t val) {
        if (dma_pos >= dma_len)
                return DMA_NODATA;
        dma_buf[dma_pos++] = (uint8_t)val;
        return dma_pos == dma_len ? DMA_OVER : 0;
}
int dma_channel_read(int channel) {
        if (dma_pos >= dma_len)
                return DMA_NODATA;
        dma_pos++;
        return dma_buf[dma_pos - 1] | (dma_pos == dma_len ? DMA_OVER : 0);
}

void fdc_write(uint16_t addr, uint8_t val, void *priv);
uint8_t fdc_read(uint16_t addr, void *priv);

/* One tick of the TSC is a microsecond. */
static void run_us(int us) {
        while (us-- > 0) {
                tsc++;
                while (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint32_t)tsc)) {
                        uint32_t was = timer_target;
                        timer_process();
                        if (timer_target == was)
                                break;
                }
        }
}

static uint8_t result[16];
static int results;

/* Sends a command. wait_irq: runs until its interrupt (at most 3 s: a real
   drive gives up after two turns), then takes the results. Returns the
   microseconds it took, or -1 if it did not end. */
static int command(int wait_irq, int n, ...) {
        va_list ap;
        int i, us = 0;
        irqs = 0;
        results = 0;
        va_start(ap, n);
        for (i = 0; i < n; i++) {
                int guard = 1000;
                while ((fdc_read(0x3f4, NULL) & 0xc0) != 0x80 && guard--)
                        run_us(10);
                fdc_write(0x3f5, va_arg(ap, int), NULL);
        }
        va_end(ap);
        if (wait_irq) {
                while (!irqs && us < 3000000) {
                        run_us(16);
                        us += 16;
                }
                if (!irqs)
                        return -1;
        }
        while ((fdc_read(0x3f4, NULL) & 0xd0) == 0xd0 && results < 16)
                result[results++] = fdc_read(0x3f5, NULL);
        return us;
}

static void reset_controller(void) {
        fdc_write(0x3f2, 0x00, NULL);
        run_us(100);
        fdc_write(0x3f2, 0x1c, NULL); /* drive 0, motor on, DMA and interrupts */
        run_us(1000);
        command(0, 1, 0x08);
        command(0, 1, 0x08);
        command(0, 1, 0x08);
        command(0, 1, 0x08);
        command(0, 3, 0x03, 0xdf, 0x02); /* DMA */
}
static void set_rate(int rate) { fdc_write(0x3f7, rate, NULL); }
static void seek(int cyl) {
        command(1, 3, 0x0f, 0, cyl);
        command(0, 1, 0x08);
}
/* op 0xe6 read (MT, MFM, skip), 0xc5 write; h is what the header says, the
   head too as BIOSes do. n sectors from r on. Returns ST0's error bits. */
static int transfer(int op, int c, int h, int r, int n, int eot) {
        int us;
        dma_len = n * 512;
        dma_pos = 0;
        us = command(1, 9, op, (h & 1) << 2, c, h, r, 2, eot, 0x1b, 0xff);
        if (us < 0)
                return -1;
        return result[0] & 0xc0;
}

static const char *dir;
static uint8_t image[84 * 2 * 36 * 512];
static char path[1024];

static void fill_image(int size) {
        uint32_t s = size;
        int i;
        for (i = 0; i < size; i++) {
                s = s * 1103515245u + 12345u;
                image[i] = s >> 16;
        }
        memset(image, 0, 64); /* no BPB */
}
static void write_image(const char *name, int size) {
        FILE *f;
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        f = fopen(path, "wb");
        fwrite(image, 1, size, f);
        fclose(f);
}
static void insert(const char *name, int type) {
        disc_close(0);
        fdd_set_type(0, type);
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        disc_load(0, path);
        command(1, 2, 0x07, 0);
        command(0, 1, 0x08);
        seek(0);
}

/* Every PC format, in the drive made for it and in those that also take it.
   step: 2 = 40 track disk in an 80 track drive. */
static const struct {
        const char *name;
        int type, rate, cyls, heads, spt, step;
} formats[] = {{"160", 1, 2, 40, 1, 8, 1},   {"180", 1, 2, 40, 1, 9, 1},   {"320", 1, 2, 40, 2, 8, 1},
               {"360", 1, 2, 40, 2, 9, 1},   {"360", 2, 1, 40, 2, 9, 2},   {"1200", 2, 0, 80, 2, 15, 1},
               {"720", 4, 2, 80, 2, 9, 1},   {"720", 5, 2, 80, 2, 9, 1},   {"1440", 5, 0, 80, 2, 18, 1},
               {"720", 7, 2, 80, 2, 9, 1},   {"1440", 7, 0, 80, 2, 18, 1}, {"2880", 7, 3, 80, 2, 36, 1}};
#define FORMATS ((int)(sizeof(formats) / sizeof(formats[0])))

static void read_whole(int f, const char *what) {
        int c, h;
        set_rate(formats[f].rate);
        for (c = 0; c < formats[f].cyls; c++) {
                seek(c * formats[f].step);
                for (h = 0; h < formats[f].heads; h++) {
                        int at = ((c * formats[f].heads + h) * formats[f].spt) * 512;
                        int err = transfer(0xe6, c, h, 1, formats[f].spt, formats[f].spt);
                        if (err || memcmp(dma_buf, &image[at], formats[f].spt * 512)) {
                                CHECK(0, "%s %s, drive type %i: cylinder %i head %i: ST0 %02X ST1 %02X ST2 %02X%s", what,
                                      formats[f].name, formats[f].type, c, h, err & 0xff, result[1], result[2],
                                      err ? "" : ", wrong data");
                                return;
                        }
                }
        }
}

static void case_img_read(void) {
        int f;
        for (f = 0; f < FORMATS; f++) {
                int size = formats[f].cyls * formats[f].heads * formats[f].spt * 512;
                fill_image(size);
                write_image("read.img", size);
                insert("read.img", formats[f].type);
                read_whole(f, "IMG");
        }
}

static void case_img_write(void) {
        int size = 80 * 2 * 18 * 512, i, s;
        FILE *f;
        static uint8_t back[80 * 2 * 18 * 512];
        fill_image(size);
        write_image("write.img", size);
        insert("write.img", 5);
        set_rate(0);
        for (i = 0; i < 20; i++) {
                int c = i * 4, h = i & 1, r = 1 + i % 17, at = ((c * 2 + h) * 18 + r - 1) * 512;
                seek(c);
                for (s = 0; s < 1024; s++)
                        image[at + s] = dma_buf[s] = (uint8_t)(i * 31 + s * 7);
                CHECK(transfer(0xc5, c, h, r, 2, 18) == 0, "write at C %i H %i R %i: ST1 %02X", c, h, r, result[1]);
        }
        /* Format cylinder 40 head 1, filled with F6h. */
        seek(40);
        dma_len = 18 * 4;
        dma_pos = 0;
        for (i = 0; i < 18; i++) {
                dma_buf[i * 4] = 40;
                dma_buf[i * 4 + 1] = 1;
                dma_buf[i * 4 + 2] = i + 1;
                dma_buf[i * 4 + 3] = 2;
        }
        CHECK(command(1, 6, 0x4d, 4, 2, 18, 0x6c, 0xf6) >= 0, "format does not end");
        CHECK((result[0] & 0xc0) == 0, "format: ST0 %02X ST1 %02X", result[0], result[1]);
        memset(&image[(40 * 2 + 1) * 18 * 512], 0xf6, 18 * 512);
        read_whole(8, "IMG after writes");
        /* A 360K disk formatted in a 1.2M drive: two steps a cylinder. */
        insert("write.img", 5);
        read_whole(8, "IMG inserted again");
        disc_close(0);
        snprintf(path, sizeof(path), "%s/write.img", dir);
        f = fopen(path, "rb");
        i = fread(back, 1, size, f);
        CHECK(i == size && fgetc(f) == EOF, "the file changed size");
        fclose(f);
        CHECK(!memcmp(back, image, size), "the file has not what was written");

        size = 368640;
        fill_image(size);
        write_image("step.img", size);
        insert("step.img", 2);
        set_rate(1);
        seek(20 * 2);
        dma_len = 36;
        dma_pos = 0;
        CHECK(command(1, 6, 0x4d, 0, 2, 9, 0x50, 0xf6) >= 0 && !(result[0] & 0xc0), "format of a 360K disk in a 1.2M drive");
        memset(&image[20 * 18 * 512], 0xf6, 9 * 512);
        disc_close(0);
        snprintf(path, sizeof(path), "%s/step.img", dir);
        f = fopen(path, "rb");
        i = fread(back, 1, sizeof(back), f);
        fclose(f);
        CHECK(i == size && !memcmp(back, image, size), "cylinder 20 of a 360K disk is formatted somewhere else (%i bytes)", i);

        /* A file shorter than its disk: the rest reads as zeros. */
        size = 737280;
        fill_image(size);
        write_image("short.img", 400 * 1024 + 100);
        memset(&image[400 * 1024 + 100], 0, size - 400 * 1024 - 100);
        insert("short.img", 4);
        read_whole(6, "short IMG");
}

/* READ ID finds a header wherever the disk is when the command comes. */
static void case_read_id(void) {
        int i, bad = 0, size = 80 * 2 * 9 * 512;
        fill_image(size);
        write_image("id.img", size);
        insert("id.img", 5);
        set_rate(2);
        seek(3);
        for (i = 0; i < 300; i++) {
                run_us(777);
                if (command(1, 2, 0x4a, 4) < 0 || (result[0] & 0xc0) || result[3] != 3 || result[4] != 1 || result[6] != 2)
                        bad++;
        }
        CHECK(!bad, "READ ID fails %i times of 300", bad);
}

static void write_fdi(const char *name, int cyls, int heads, int spt, int type);

/* A 1.44M disk answers at its rate only. A 360K track (FDI, which has the
   gaps too) turns in 200 ms at 300 rpm and 167 ms at 360 rpm, 300 kbps. */
static void case_rates(void) {
        int i, us;
        fill_image(1474560);
        write_image("r1440.img", 1474560);
        write_image("r360.img", 368640);
        insert("r1440.img", 5);
        for (i = 0; i < 4; i++) {
                set_rate(i);
                us = transfer(0xe6, 0, 0, 1, 1, 18);
                if (i == 0)
                        CHECK(us == 0, "1.44M at its rate: ST1 %02X", result[1]);
                else
                        CHECK(us == 0x40, "1.44M is read at rate %i", i);
        }
        for (i = 1; i < 4; i++) { /* formatting and READ TRACK end too */
                set_rate(i);
                dma_len = 72;
                dma_pos = 0;
                CHECK(command(1, 6, 0x4d, 0, 2, 18, 0x6c, 0xf6) >= 0, "a format at rate %i does not end", i);
                dma_len = 512;
                dma_pos = 0;
                CHECK(command(1, 9, 0x42, 0, 0, 0, 1, 2, 1, 0x1b, 0xff) >= 0, "READ TRACK at rate %i does not end", i);
        }
        fill_image(368640);
        write_fdi("turn.fdi", 40, 2, 9, 6);
        for (i = 0; i < 2; i++) {
                int turn, wanted = i ? 166667 : 200000;
                insert("turn.fdi", i ? 2 : 1);
                set_rate(i ? 1 : 2);
                CHECK(transfer(0xe6, 0, 0, 1, 1, 9) == 0, "360K FDI: ST1 %02X", result[1]);
                turn = 0;
                for (us = 0; us < 5; us++) {
                        dma_len = 512;
                        dma_pos = 0;
                        turn += command(1, 9, 0xe6, 0, 0, 0, 1, 2, 9, 0x1b, 0xff) / 5;
                }
                CHECK(turn > wanted * 0.92 && turn < wanted * 1.08, "360K at %i kbps: %i us per turn, wanted %i", i ? 300 : 250,
                      turn, wanted);
        }
}

static void case_errors(void) {
        int size = 80 * 2 * 18 * 512, i;
        FILE *f;
        static const struct {
                int c, h, r;
        } none[] = {{0, 0, 19}, {0, 0, 0}, {5, 0, 1}, {0, 2, 1}, {0, 3, 1}, {0, 254, 1}, {0, 255, 1}, {255, 0, 1}};
        fill_image(size);
        write_image("err.img", size);
        insert("err.img", 5);
        set_rate(0);
        for (i = 0; i < (int)(sizeof(none) / sizeof(none[0])); i++) {
                memset(dma_buf, 0x77, 512);
                CHECK(transfer(0xe6, none[i].c, none[i].h, none[i].r, 1, 255) == 0x40 && dma_pos == 0,
                      "read of C %i H %i R %i, which is not there: ST0 %02X, %i bytes", none[i].c, none[i].h, none[i].r, result[0],
                      dma_pos);
                CHECK(transfer(0xc5, none[i].c, none[i].h, none[i].r, 1, 255) == 0x40 && dma_pos == 0,
                      "write of C %i H %i R %i, which is not there: ST0 %02X, %i bytes", none[i].c, none[i].h, none[i].r,
                      result[0], dma_pos);
        }
        CHECK(transfer(0xe6, 0, 0, 1, 1, 18) == 0 && !memcmp(dma_buf, image, 512), "the drive does not work after errors");

        /* The heads go over the last cylinder of the disk: nothing there. */
        seek(81);
        CHECK(transfer(0xe6, 81, 0, 1, 1, 18) == 0x40, "cylinder 81 of an 80 cylinder disk is read");
        CHECK(transfer(0xc5, 81, 0, 1, 1, 18) == 0x40, "cylinder 81 of an 80 cylinder disk is written");
        CHECK(command(1, 2, 0x4a, 0) >= 0 && (result[0] & 0xc0) == 0x40, "cylinder 81 has a header");
        for (i = 0; i < 2; i++) {
                disc_close(0);
                snprintf(path, sizeof(path), "%s/err.img", dir);
                f = fopen(path, "rb");
                fseek(f, 0, SEEK_END);
                CHECK(ftell(f) == (i ? 82 * 36 * 512 : size), "the image has %li bytes", ftell(f));
                fclose(f);
                if (i)
                        break;
                /* Formatted, it is there, as in a real drive. */
                insert("err.img", 5);
                seek(81);
                dma_len = 72;
                dma_pos = 0;
                CHECK(command(1, 6, 0x4d, 0, 2, 18, 0x6c, 0xf6) >= 0 && !(result[0] & 0xc0), "cylinder 81 cannot be formatted");
                CHECK(transfer(0xe6, 81, 0, 18, 1, 18) == 0 && dma_buf[0] == 0xf6 && dma_buf[511] == 0xf6,
                      "cylinder 81, formatted, is not read");
        }

        /* Side 1 of a single sided disk, after a double sided one. */
        insert("r360.img", 1);
        set_rate(2);
        transfer(0xe6, 0, 1, 1, 1, 9);
        write_image("r160.img", 163840);
        insert("r160.img", 1);
        CHECK(transfer(0xe6, 0, 0, 1, 1, 8) == 0, "single sided disk: ST1 %02X", result[1]);
        CHECK(transfer(0xe6, 0, 1, 1, 1, 8) == 0x40, "a single sided disk has a side 1");
        CHECK(transfer(0xc5, 0, 1, 1, 1, 8) == 0x40, "side 1 of a single sided disk is written");
}

/* FORMAT TRACK with any number of sectors. */
static void case_format_counts(void) {
        static const int counts[] = {0, 1, 64, 65, 128, 255};
        int size = 80 * 2 * 18 * 512, i;
        fill_image(size);
        write_image("fmt.img", size);
        for (i = 0; i < (int)(sizeof(counts) / sizeof(counts[0])); i++) {
                insert("fmt.img", 5);
                set_rate(0);
                seek(70);
                dma_len = 65536;
                dma_pos = 0;
                memset(dma_buf, 0xff, sizeof(dma_buf));
                CHECK(command(1, 6, 0x4d, 0, 2, counts[i], 0x6c, 0xf6) >= 0, "a format of %i sectors does not end", counts[i]);
                CHECK(dma_pos == counts[i] * 4, "a format of %i sectors takes %i bytes", counts[i], dma_pos);
                reset_controller();
                set_rate(0);
                seek(0);
                CHECK(transfer(0xe6, 0, 0, 1, 1, 18) == 0 && !memcmp(dma_buf, image, 512),
                      "the controller does not work after a format of %i sectors", counts[i]);
        }
}

/* An FDI image of PC tracks: type is that of the tracks (6 to 9). */
static void write_fdi(const char *name, int cyls, int heads, int spt, int type) {
        static uint8_t header[1024];
        int t;
        FILE *f;
        memset(header, 0, sizeof(header));
        memcpy(header, "Formatted Disk Image file\r\n", 27);
        header[140] = 2;
        header[143] = cyls - 1;
        header[144] = heads - 1;
        header[145] = 0;
        header[146] = 300 - 128;
        for (t = 0; t < cyls * heads; t++) {
                header[152 + t * 2] = type;
                header[153 + t * 2] = spt * 2;
        }
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        f = fopen(path, "wb");
        fwrite(header, 1, 512, f);
        fwrite(image, 1, cyls * heads * spt * 512, f);
        fclose(f);
}

static void case_fdi(void) {
        int f, i;
        for (f = 0; f < FORMATS; f++) {
                int spt = formats[f].spt;
                int type = spt == 8 ? 5 : spt == 9 ? 6 : spt == 15 ? 7 : spt == 18 ? 8 : 9;
                if (formats[f].heads == 1)
                        continue;
                fill_image(formats[f].cyls * 2 * spt * 512);
                write_fdi("pc.fdi", formats[f].cyls, 2, spt, type);
                insert("pc.fdi", formats[f].type);
                read_whole(f, "FDI");
                seek(0);
                CHECK(command(1, 2, 0x4a, 4) >= 0 && !(result[0] & 0xc0) && result[4] == 1 && result[5] >= 1 && result[5] <= spt,
                      "FDI %s: READ ID gives %02X, H %i R %i", formats[f].name, result[0], result[4], result[5]);
                CHECK(transfer(0xe6, 0, 0, spt + 1, 1, 255) == 0x40, "FDI %s: a sector it does not have: ST0 %02X", formats[f].name,
                      result[0]);
                CHECK(transfer(0xe6, 0, 254, 1, 1, 255) == 0x40 || dma_pos <= 512, "FDI %s: head 254", formats[f].name);
                CHECK(transfer(0xc5, 0, 0, 1, 1, spt) == 0x40 && (result[1] & 2), "FDI %s is not write protected", formats[f].name);
                for (i = 0; i < 4; i++) {
                        set_rate(i);
                        if (i != formats[f].rate && !(i == 1 && formats[f].rate == 2) && !(i == 2 && formats[f].rate == 1))
                                CHECK(transfer(0xe6, 0, 0, 1, 1, spt) == 0x40, "FDI %s is read at rate %i", formats[f].name, i);
                }
        }
        /* Past its last cylinder. */
        set_rate(3);
        seek(82);
        CHECK(transfer(0xe6, 82, 0, 1, 1, 36) == 0x40, "FDI: cylinder 82 of 80 is read");
        CHECK(command(1, 2, 0x4a, 0) >= 0 && (result[0] & 0xc0) == 0x40, "FDI: cylinder 82 of 80 has a header");
}

/* Files that are no FDI: refused, and the drive is as if empty. */
static void case_fdi_bad(void) {
        memset(image, 0x55, 4096);
        write_image("bad.fdi", 4096);
        disc_close(0);
        disc_load(0, path);
        CHECK(drive_empty[0], "a file that is no FDI is a disk in the drive");
        run_us(1000);
        write_image("bad2.fdi", 0);
        disc_close(0);
        disc_load(0, path);
        CHECK(drive_empty[0], "an empty .FDI is a disk in the drive");
        run_us(1000);
        fdd_getrpm(0);
        disc_close(0);
        CHECK(remove(path) == 0, "a file that is no FDI stays open");

        /* Headers that lie. */
        fill_image(40 * 2 * 9 * 512);
        write_fdi("odd.fdi", 40, 2, 9, 0x0f);
        insert("odd.fdi", 1);
        set_rate(2);
        CHECK(transfer(0xe6, 0, 0, 1, 1, 9) == 0x40, "an FDI track of a type that does not exist is read");
        write_fdi("odd.fdi", 40, 2, 9, 0);
        insert("odd.fdi", 1);
        CHECK(transfer(0xe6, 0, 0, 1, 1, 9) == 0x40, "an empty FDI track is read");
        memset(image, 0, sizeof(image));
        memcpy(image, "Formatted Disk Image file\r\n", 27);
        image[140] = 2;
        image[142] = image[143] = image[144] = 0xff;
        write_image("odd.fdi", 65536);
        insert("odd.fdi", 5);
        seek(80);
        CHECK(transfer(0xe6, 80, 1, 1, 1, 9) == 0x40, "an FDI of 256 heads is read");
        disc_close(0);
}

static const struct {
        const char *name;
        void (*run)(void);
} cases[] = {{"img-read", case_img_read},           {"img-write", case_img_write}, {"read-id", case_read_id},
             {"rates", case_rates},                 {"errors", case_errors},       {"format-counts", case_format_counts},
             {"fdi", case_fdi},                     {"fdi-bad", case_fdi_bad}};

int main(int argc, char **argv) {
        int i;
        if (argc < 2) {
                fprintf(stdout, "usage: %s DIR [CASE]\n", argv[0]);
                return 2;
        }
        dir = argv[1];
        TIMER_USEC = 1ull << 32;
        timer_reset();
        fdi_init();
        disc_init();
        fdc_init();
        fdc_add();
        fdc_bus_reset();
        fill_image(368640);
        write_image("r360.img", 368640);
        for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
                if (argc > 2 && strcmp(argv[2], cases[i].name))
                        continue;
                fprintf(stdout, "%s\n", cases[i].name);
                fflush(stdout);
                reset_controller();
                cases[i].run();
        }
        fprintf(stdout, "%d failures\n", failures);
        return failures != 0;
}
