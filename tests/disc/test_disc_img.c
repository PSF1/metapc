/* Floppy images (src/disc/disc_img.c): raw sector images and IBM SaveDskF
   (.DSK) images load with the right geometry, give the guest the right
   sectors and write back to the right place; images whose boot sector
   describes a geometry that cannot be (no BPB, or a track bigger than the
   track buffer) fall back to their size and never corrupt the other drive;
   an image that is refused or closed twice is closed once. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "disc.h"
#include "disc_img.h"
#include "disc_sector.h"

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

/* The rest of the emulator, as disc_img.c sees it. */
DRIVE drives[2];
int writeprot[2], fwriteprot[2];
int disc_track[2];
extern int bpb_disable;
void (*disc_sector_writeback[2])(int drive, int track);

void pclog(const char *format, ...) {
        (void)format;
}
int fdc_get_bitcell_period() { return 0; }
int fdd_getrpm(int drive) { return 300; }
int fdd_doublestep_40(int drive) {
        (void)drive;
        return 0;
}

/* The sectors the image registers for each side, as the FDC would find them. */
#define MAX_SECTORS 64
static struct {
        int n;
        uint8_t c[MAX_SECTORS], h[MAX_SECTORS], r[MAX_SECTORS], size[MAX_SECTORS];
        uint8_t *data[MAX_SECTORS];
} added[2][2];

void disc_sector_reset(int drive, int side) { added[drive][side].n = 0; }
void disc_sector_add(int drive, int side, uint8_t c, uint8_t h, uint8_t r, uint8_t n, int rate, uint8_t *data) {
        int i = added[drive][side].n;
        (void)rate;
        if (i >= MAX_SECTORS)
                return;
        added[drive][side].c[i] = c;
        added[drive][side].h[i] = h;
        added[drive][side].r[i] = r;
        added[drive][side].size[i] = n;
        added[drive][side].data[i] = data;
        added[drive][side].n++;
}
void disc_sector_readsector(int drive, int sector, int track, int side, int rate, int sector_size) {}
void disc_sector_writesector(int drive, int sector, int track, int side, int rate, int sector_size) {}
void disc_sector_readaddress(int drive, int sector, int side, int rate) {}
void disc_sector_format(int drive, int sector, int side, int rate, uint8_t fill) {}
void disc_sector_poll() {}
void disc_sector_stop() {}

static uint8_t *find_sector(int drive, int side, int r) {
        int i;
        for (i = 0; i < added[drive][side].n; i++)
                if (added[drive][side].r[i] == r)
                        return added[drive][side].data[i];
        return NULL;
}

/* A 1.44 MB disk: 80 tracks, 2 sides, 18 sectors of 512 bytes. Every byte of
   a sector holds the low byte of its LBA, and its first two bytes the whole
   LBA, so a misplaced sector shows. */
#define SPT 18
#define DISK_SIZE (80 * 2 * SPT * 512)

static void fill_disk(uint8_t *d, int with_bpb) {
        int lba;
        for (lba = 0; lba < DISK_SIZE / 512; lba++) {
                memset(d + lba * 512, lba & 0xff, 512);
                d[lba * 512] = lba & 0xff;
                d[lba * 512 + 1] = lba >> 8;
        }
        if (with_bpb) {
                d[0x0b] = 0x00; /* bytes per sector */
                d[0x0c] = 0x02;
                d[0x13] = (DISK_SIZE / 512) & 0xff; /* total sectors */
                d[0x14] = (DISK_SIZE / 512) >> 8;
                d[0x15] = 0xf0; /* media */
                d[0x18] = SPT;  /* sectors per track */
                d[0x19] = 0;
                d[0x1a] = 2; /* sides */
                d[0x1b] = 0;
        }
}

static int lba_of(int track, int side, int r) { return (track * 2 + side) * SPT + r - 1; }

static int sector_is(uint8_t *data, int lba) {
        return data && data[0] == (lba & 0xff) && data[1] == (lba >> 8) && data[511] == (lba & 0xff);
}

static char dir[1024];

static const char *path(const char *name) {
        static char p[1100];
        snprintf(p, sizeof(p), "%s/%s", dir, name);
        return p;
}

static void write_file(const char *name, const uint8_t *header, int header_len, const uint8_t *disk, int disk_len) {
        FILE *f = fopen(path(name), "wb");
        if (!f) {
                fprintf(stdout, "can't create %s\n", path(name));
                exit(1);
        }
        if (header_len)
                fwrite(header, header_len, 1, f);
        fwrite(disk, disk_len, 1, f);
        fclose(f);
}

static void load(int drive, const char *name) {
        char fn[1100];
        strcpy(fn, path(name));
        memset(&drives[drive], 0, sizeof(drives[drive]));
        img_load(drive, fn);
}

/* The 41-byte header IBM's SaveDskF puts before an uncompressed image: magic
   0x59AA, the disk's media byte, sector size, a copy of the geometry, and at
   0x26 the offset the sectors start at. Taken from an OS/2 Warp 4 install
   diskette image. */
static void savedskf_header(uint8_t *h) {
        static const uint8_t warp4[41] = {0xaa, 0x59, 0xf0, 0x00, 0x00, 0x02, 0x00, 0x00, 0x01, 0x00, 0x02, 0xe0, 0x00, 0x21,
                                          0x00, 0x20, 0x0b, 0x09, 0x13, 0x00, 0xe4, 0x63, 0x68, 0x63, 0x50, 0x00, 0x02, 0x00,
                                          0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x0b, 0x28, 0x00, 0x29, 0x00, 0x00};
        memcpy(h, warp4, 41);
}

static void test_raw_image(uint8_t *disk) {
        fill_disk(disk, 1);
        write_file("raw.img", NULL, 0, disk, DISK_SIZE);
        load(0, "raw.img");
        CHECK(drives[0].seek != NULL, "raw 1.44 MB image refused");
        img_seek(0, 5);
        CHECK(added[0][0].n == SPT && added[0][1].n == SPT, "raw: %d and %d sectors per side, want %d", added[0][0].n,
              added[0][1].n, SPT);
        CHECK(sector_is(find_sector(0, 1, 7), lba_of(5, 1, 7)), "raw: track 5 side 1 sector 7 is not LBA %d",
              lba_of(5, 1, 7));
        img_close(0);
}

static void test_savedskf_image(uint8_t *disk) {
        uint8_t h[41];
        FILE *f;
        uint8_t back[512];

        fill_disk(disk, 1);
        savedskf_header(h);
        write_file("warp.dsk", h, sizeof(h), disk, DISK_SIZE);
        load(0, "warp.dsk");
        CHECK(drives[0].seek != NULL, "SaveDskF image refused");
        img_seek(0, 0);
        CHECK(added[0][0].n == SPT && added[0][1].n == SPT, "SaveDskF: %d and %d sectors per side, want %d", added[0][0].n,
              added[0][1].n, SPT);
        CHECK(sector_is(find_sector(0, 0, 1), 0), "SaveDskF: the boot sector is not the first sector after the header");
        img_seek(0, 79);
        CHECK(sector_is(find_sector(0, 1, SPT), lba_of(79, 1, SPT)), "SaveDskF: the last sector is not LBA %d",
              lba_of(79, 1, SPT));

        /* A sector the guest writes lands in its own place, after the header,
           and leaves the header alone. */
        img_seek(0, 3);
        memset(find_sector(0, 0, 2), 0x5a, 512);
        disc_sector_writeback[0](0, 3);
        img_close(0);
        f = fopen(path("warp.dsk"), "rb");
        fseek(f, 41 + lba_of(3, 0, 2) * 512, SEEK_SET);
        fread(back, 512, 1, f);
        CHECK(back[0] == 0x5a && back[511] == 0x5a, "SaveDskF: written sector not at header + LBA * 512");
        fseek(f, 0, SEEK_SET);
        fread(back, 41, 1, f);
        CHECK(!memcmp(back, h, 41), "SaveDskF: the header was overwritten");
        fclose(f);
}

/* The other drive's image must survive whatever this one's boot sector says. */
static void check_drive1_intact(const char *what) {
        img_seek(1, 2);
        CHECK(added[1][0].n == SPT && sector_is(find_sector(1, 0, 4), lba_of(2, 0, 4)), "%s: drive B: image corrupted",
              what);
}

static void test_wild_bpb(uint8_t *disk) {
        /* The Warp 4 image read as raw: the SaveDskF header looks like a BPB of
           224-byte sectors, 80 sectors a track, 2 sides. 80 x 512 bytes do not
           fit a track buffer. */
        uint8_t h[41];

        fill_disk(disk, 1);
        write_file("b.img", NULL, 0, disk, DISK_SIZE);
        load(1, "b.img");

        savedskf_header(h);
        memcpy(disk, h, sizeof(h));
        write_file("wild.img", NULL, 0, disk, DISK_SIZE);
        load(0, "wild.img");
        img_seek(0, 1);
        CHECK(added[0][0].n <= 40, "wild BPB: %d sectors registered for one side", added[0][0].n);
        check_drive1_intact("wild BPB");
        img_close(0);

        /* A BPB with 512-byte sectors and 2 sides but no sectors per track. */
        fill_disk(disk, 1);
        disk[0x18] = 0;
        write_file("nospt.img", NULL, 0, disk, DISK_SIZE);
        load(0, "nospt.img");
        img_seek(0, 1);
        CHECK(added[0][0].n == SPT, "BPB without sectors per track: %d sectors, want %d from the size", added[0][0].n, SPT);
        img_close(0);

        /* An XDF-looking BPB with more sectors than any XDF has: refused, and
           closing it later does no harm. */
        fill_disk(disk, 1);
        disk[0x18] = 30;
        disk[0x13] = (80 * 2 * 30) & 0xff;
        disk[0x14] = (80 * 2 * 30) >> 8;
        write_file("refused.img", NULL, 0, disk, DISK_SIZE);
        load(0, "refused.img");
        img_close(0);
        img_close(0);
        check_drive1_intact("refused image");
        img_close(1);
        img_close(1);
}

int main(int argc, char **argv) {
        uint8_t *disk = malloc(DISK_SIZE);

        if (argc < 2) {
                fprintf(stdout, "usage: test-disc-img <scratch directory>\n");
                return 2;
        }
        strncpy(dir, argv[1], sizeof(dir) - 1);
        img_init();

        test_raw_image(disk);
        test_savedskf_image(disk);
        test_wild_bpb(disk);

        free(disk);
        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "disc-img: all passed\n");
        return 0;
}
