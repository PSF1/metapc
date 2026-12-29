/* Hard disk images (src/hdd/hdd_file.c, MiniVHD, the ramdisk): what the
   guest writes is what it reads, now and after the image is opened again,
   for raw, fixed, dynamic and differencing images and ramdisks; a transfer
   that starts or ends outside the disk touches nothing outside it and says
   so; and no file stays open after an image is closed or refused.

   Run "test-hdd-images DIR" for everything, or "DIR CASE" for one case. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "hdd_file.h"
#include "hdd_hostdisk.h"
#include "minivhd/minivhd.h"
#include "minivhd/minivhd_util.h"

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

/* The rest of the emulator, as hdd_file.c sees it. */
PcemHDC hdc[7];
void pclog(const char *format, ...) { (void)format; }
void sdl_host_message(const char *title, const char *format, ...) {
        (void)title;
        (void)format;
}
void drivesnd_hdd_attach(int d, int cylinders, uint64_t bytes) {}
void drivesnd_hdd_access(int d, int cylinder) {}
int hostdisk_is_device_path(const char *path) { return 0; }
hostdisk_t *hostdisk_open(const char *path, int read_only, char *err, int err_size) { return NULL; }
void hostdisk_close(hostdisk_t *d) {}
uint64_t hostdisk_sectors(hostdisk_t *d) { return 0; }
int hostdisk_read(hostdisk_t *d, uint64_t sector, int count, void *buffer) { return 1; }
int hostdisk_write(hostdisk_t *d, uint64_t sector, int count, const void *buffer) { return 1; }

static const char *dir;

/* An absolute path: differencing images need one. */
static const char *path_of(const char *name) {
        static char paths[8][1024];
        static int next;
        char *p = paths[next++ & 7];
        snprintf(p, sizeof(paths[0]), "%s/%s", dir, name);
        return p;
}

static int64_t file_size(const char *path) {
        int64_t size;
        FILE *f = fopen(path, "rb");
        if (!f)
                return -1;
        mvhd_fseeko64(f, 0, SEEK_END);
        size = mvhd_ftello64(f);
        fclose(f);
        return size;
}

/* 7 MB: 3 blocks of 2 MB and part of another make a dynamic image whose
   last block is not whole. */
#define CYL 100
#define HEADS 4
#define SPT 35
#define TOTAL (CYL * HEADS * SPT)

static uint8_t model[TOTAL][512];
static uint8_t buf[300 * 512];

static uint32_t seed;
static uint32_t rnd(uint32_t n) {
        seed = seed * 1103515245u + 12345u;
        return ((seed >> 8) & 0x7fffff) % n;
}

static void fill(uint8_t *p, int sectors) {
        int i;
        for (i = 0; i < sectors * 512; i++)
                p[i] = (uint8_t)rnd(256);
}

static void open_image(hdd_file_t *hdd, const char *path) {
        memset(hdd, 0, sizeof(*hdd));
        hdd_load_ext(hdd, path, SPT, HEADS, CYL, 0);
        CHECK(hdd->f != NULL, "%s does not open", path);
        if (!hdd->f)
                exit(1);
        CHECK(hdd->sectors == TOTAL, "%s: %i sectors", path, hdd->sectors);
}

static void check_all(hdd_file_t *hdd, const char *what) {
        int s;
        for (s = 0; s < TOTAL; s += 100) {
                int n = (TOTAL - s < 100) ? TOTAL - s : 100;
                memset(buf, 0xcc, sizeof(buf));
                CHECK(hdd_read_sectors(hdd, s, n, buf) == 0, "%s: reading %i says error", what, s);
                if (memcmp(buf, model[s], n * 512)) {
                        CHECK(0, "%s: wrong data at sectors %i-%i", what, s, s + n - 1);
                        return;
                }
        }
}

/* Reads, writes and formats all over the disk, kept in step with model[]. */
static void random_transfers(hdd_file_t *hdd, const char *what) {
        int i;
        for (i = 0; i < 400; i++) {
                int n = 1 + rnd(256);
                int s = rnd(TOTAL - n + 1);
                switch (rnd(4)) {
                case 0:
                        CHECK(hdd_format_sectors(hdd, s, n) == 0, "%s: format %i+%i says error", what, s, n);
                        memset(model[s], 0, n * 512);
                        break;
                case 1:
                case 2:
                        fill(buf, n);
                        memcpy(model[s], buf, n * 512);
                        CHECK(hdd_write_sectors(hdd, s, n, buf) == 0, "%s: write %i+%i says error", what, s, n);
                        break;
                default:
                        memset(buf, 0xcc, sizeof(buf));
                        CHECK(hdd_read_sectors(hdd, s, n, buf) == 0, "%s: read %i+%i says error", what, s, n);
                        CHECK(!memcmp(buf, model[s], n * 512), "%s: read %i+%i gives other data", what, s, n);
                }
        }
}

/* Transfers that start or end outside the disk. */
static void outside(const char *path, const char *what) {
        static const int starts[] = {TOTAL, TOTAL + 1, TOTAL + 5000, 0x0fffffff, -1};
        hdd_file_t hdd;
        int64_t size;
        int i, c;

        open_image(&hdd, path);
        /* Every block exists, so the file has no reason to grow. */
        for (i = 0; i < TOTAL; i += 100) {
                int n = (TOTAL - i < 100) ? TOTAL - i : 100;
                fill(model[i], n);
                hdd_write_sectors(&hdd, i, n, model[i]);
        }
        hdd_close(&hdd);
        size = file_size(path);

        open_image(&hdd, path);
        for (i = 0; i < (int)(sizeof(starts) / sizeof(starts[0])); i++)
                CHECK(hdd_sectors_available(&hdd, starts[i], 2) == 0, "%s: it has a sector %i", what, starts[i]);
        CHECK(hdd_sectors_available(&hdd, 0, 256) == 256 && hdd_sectors_available(&hdd, TOTAL - 1, 1) == 1 &&
                      hdd_sectors_available(&hdd, TOTAL - 3, 256) == 3 && hdd_sectors_available(&hdd, 5, 0) == 0,
              "%s: wrong count of the sectors there are", what);
        hdd_close(&hdd);

        for (i = 0; i < (int)(sizeof(starts) / sizeof(starts[0])); i++) {
                open_image(&hdd, path);
                memset(buf, 0xcc, sizeof(buf));
                hdd_read_sectors(&hdd, 7, 1, buf); /* leaves the file position inside the disk */
                memset(buf, 0xcc, sizeof(buf));
                CHECK(hdd_read_sectors(&hdd, starts[i], 2, buf) != 0, "%s: reading at %i says all is well", what, starts[i]);
                for (c = 0; c < (int)sizeof(buf); c++)
                        if (buf[c] != 0xcc)
                                break;
                CHECK(c == sizeof(buf), "%s: reading at %i changes the buffer", what, starts[i]);
                CHECK(hdd_write_sectors(&hdd, starts[i], 2, buf) != 0, "%s: writing at %i says all is well", what, starts[i]);
                CHECK(hdd_format_sectors(&hdd, starts[i], 70) != 0, "%s: formatting at %i says all is well", what, starts[i]);
                check_all(&hdd, what);
                hdd_close(&hdd);
                CHECK(file_size(path) == size, "%s: the file changed size at %i", what, starts[i]);
        }

        /* Over the end: the part inside the disk is done. */
        open_image(&hdd, path);
        memset(buf, 0xcc, sizeof(buf));
        CHECK(hdd_read_sectors(&hdd, TOTAL - 3, 10, buf) != 0, "%s: reading over the end says all is well", what);
        CHECK(!memcmp(buf, model[TOTAL - 3], 3 * 512), "%s: reading over the end loses the last sectors", what);
        CHECK(buf[3 * 512] == 0xcc, "%s: reading over the end gives more than there is", what);
        fill(buf, 10);
        memcpy(model[TOTAL - 3], buf, 3 * 512);
        CHECK(hdd_write_sectors(&hdd, TOTAL - 3, 10, buf) != 0, "%s: writing over the end says all is well", what);
        check_all(&hdd, what);
        memset(model[TOTAL - 70], 0, 70 * 512);
        CHECK(hdd_format_sectors(&hdd, TOTAL - 70, 100) != 0, "%s: formatting over the end says all is well", what);
        check_all(&hdd, what);
        hdd_close(&hdd);
        CHECK(file_size(path) == size, "%s: the file changed size over the end", what);
        open_image(&hdd, path);
        check_all(&hdd, what);
        hdd_close(&hdd);
}

static void make_raw(const char *path) {
        FILE *f = fopen(path, "wb");
        static uint8_t zero[512];
        int i;
        for (i = 0; i < TOTAL; i++)
                fwrite(zero, 512, 1, f);
        fclose(f);
}

static void make_vhd(const char *path, const char *parent, MVHDType type, int block) {
        MVHDCreationOptions o;
        MVHDMeta *vhd;
        int err = 0;
        remove(path);
        memset(&o, 0, sizeof(o));
        o.type = type;
        o.path = (char *)path;
        o.parent_path = (char *)parent;
        o.block_size_in_sectors = block;
        o.geometry.cyl = CYL;
        o.geometry.heads = HEADS;
        o.geometry.spt = SPT;
        vhd = mvhd_create_ex(o, &err);
        CHECK(vhd != NULL, "%s is not created: %s", path, mvhd_strerr(err));
        if (!vhd)
                exit(1);
        mvhd_close(vhd);
}

static void exercise(const char *path, const char *what) {
        hdd_file_t hdd;
        int round;
        for (round = 0; round < 3; round++) {
                open_image(&hdd, path);
                check_all(&hdd, what);
                random_transfers(&hdd, what);
                check_all(&hdd, what);
                hdd_close(&hdd);
        }
}

static void case_raw(void) {
        const char *p = path_of("raw.img");
        make_raw(p);
        exercise(p, "raw");
}
/* A file shorter than its geometry, such as one just made: what it lacks
   reads as zeros, not as whatever the buffer had. */
static void case_raw_short(void) {
        const char *p = path_of("short.img");
        hdd_file_t hdd;
        remove(p);
        open_image(&hdd, p);
        check_all(&hdd, "empty file");
        fill(model[0], 3);
        CHECK(hdd_write_sectors(&hdd, 0, 3, model[0]) == 0, "empty file: the first write says error");
        check_all(&hdd, "short file");
        random_transfers(&hdd, "short file");
        hdd_close(&hdd);
}
static void case_raw_outside(void) {
        const char *p = path_of("raw-out.img");
        make_raw(p);
        outside(p, "raw");
}
static void case_fixed(void) {
        const char *p = path_of("fixed.vhd");
        make_vhd(p, NULL, MVHD_TYPE_FIXED, 0);
        exercise(p, "fixed");
}
static void case_fixed_outside(void) {
        const char *p = path_of("fixed-out.vhd");
        make_vhd(p, NULL, MVHD_TYPE_FIXED, 0);
        outside(p, "fixed");
}
static void case_dynamic(void) {
        const char *p = path_of("dynamic.vhd");
        make_vhd(p, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_LARGE);
        exercise(p, "dynamic");
        memset(model, 0, sizeof(model));
        make_vhd(p, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_SMALL);
        exercise(p, "dynamic, small blocks");
}
static void case_dynamic_outside(void) {
        const char *p = path_of("dynamic-out.vhd");
        make_vhd(p, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_LARGE);
        outside(p, "dynamic");
}

/* A write of nothing after reading a block that is not in the file must not
   write that block's bitmap: it has no place yet. */
static void case_dynamic_nothing(void) {
        const char *p = path_of("nothing.vhd");
        hdd_file_t hdd;
        int64_t size;
        make_vhd(p, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_LARGE);
        size = file_size(p);
        open_image(&hdd, p);
        hdd_read_sectors(&hdd, 0, 1, buf);
        hdd_write_sectors(&hdd, 0, 0, buf);
        hdd_format_sectors(&hdd, 0, 0);
        hdd_close(&hdd);
        CHECK(file_size(p) == size, "a write of nothing makes the file %lld bytes", (long long)file_size(p));
        open_image(&hdd, p);
        CHECK(hdd.img_type == HDD_IMG_VHD, "a write of nothing leaves something that is no VHD");
        hdd_close(&hdd);
}

/* Child of a child: each sees its parent's data and its own writes, and the
   parents do not change. */
static void case_diff(void) {
        const char *base = path_of("base.vhd"), *mid = path_of("mid.vhd"), *top = path_of("top.vhd");
        static uint8_t base_model[TOTAL][512], mid_model[TOTAL][512];
        hdd_file_t hdd;
        make_vhd(base, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_LARGE);
        exercise(base, "base");
        memcpy(base_model, model, sizeof(model));
        make_vhd(mid, base, MVHD_TYPE_DIFF, MVHD_BLOCK_LARGE);
        exercise(mid, "child");
        memcpy(mid_model, model, sizeof(model));
        make_vhd(top, mid, MVHD_TYPE_DIFF, MVHD_BLOCK_SMALL);
        exercise(top, "grandchild");
        memcpy(model, mid_model, sizeof(model));
        open_image(&hdd, mid);
        check_all(&hdd, "child, after its own child's writes");
        hdd_close(&hdd);
        memcpy(model, base_model, sizeof(model));
        open_image(&hdd, base);
        check_all(&hdd, "base, after its children's writes");
        hdd_close(&hdd);
}

/* On Windows a file that is still open cannot be deleted; elsewhere these
   checks always pass. */
static void case_files_closed(void) {
        const char *base = path_of("closed-base.vhd"), *child = path_of("closed-child.vhd");
        const char *raw = path_of("closed-raw.img"), *conv = path_of("closed-conv.vhd");
        MVHDMeta *vhd;
        int err = 0;

        make_vhd(base, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_LARGE);
        make_vhd(child, base, MVHD_TYPE_DIFF, MVHD_BLOCK_LARGE);
        CHECK(remove(base) == 0, "the parent stays open after a differencing image is made");

        /* Another image in the parent's place: refused, and closed. */
        base = path_of("closed-base2.vhd");
        make_vhd(base, NULL, MVHD_TYPE_DYNAMIC, MVHD_BLOCK_LARGE);
        make_vhd(child, base, MVHD_TYPE_DIFF, MVHD_BLOCK_LARGE);
        {
                /* Another UUID, with the footer's checksum put right. */
                uint8_t foot[512];
                uint32_t sum = 0;
                int i;
                FILE *f = fopen(base, "rb+");
                CHECK(f != NULL, "%s does not open", base);
                if (f) {
                        fseek(f, -512, SEEK_END);
                        fread(foot, 512, 1, f);
                        foot[68] ^= 0x55;
                        memset(&foot[64], 0, 4);
                        for (i = 0; i < 512; i++)
                                sum += foot[i];
                        sum = ~sum;
                        for (i = 0; i < 4; i++)
                                foot[64 + i] = (uint8_t)(sum >> (24 - 8 * i));
                        fseek(f, -512, SEEK_END);
                        fwrite(foot, 512, 1, f);
                        fclose(f);
                }
        }
        vhd = mvhd_open(child, false, &err);
        CHECK(vhd == NULL && err == MVHD_ERR_INVALID_PAR_UUID, "a child opens on another parent (error %i)", err);
        mvhd_close(vhd);
        CHECK(remove(base) == 0, "the parent stays open after it is refused");

        /* Raw to VHD. 4 * 17 * 100 sectors is a size with a geometry. */
        {
                FILE *f = fopen(raw, "wb");
                fill(buf, 100);
                int i;
                for (i = 0; i < 4 * 17; i++)
                        fwrite(buf, 512, 100, f);
                fclose(f);
        }
        err = 0;
        vhd = mvhd_convert_to_vhd_fixed(raw, conv, &err);
        CHECK(vhd != NULL, "a raw image does not become a fixed VHD: %s", mvhd_strerr(err));
        mvhd_close(vhd);
        CHECK(remove(raw) == 0, "the raw image stays open after it is converted");
}

/* An image too big for a ramdisk is refused as one, without writing outside
   the memory got for it. 4 GB and a little more used to look like a little. */
static void case_ramdisk_too_big(void) {
        const char *p = path_of("big.rdvhd");
        MVHDCreationOptions o;
        MVHDMeta *vhd;
        hdd_file_t hdd;
        int err = 0;
        remove(p);
        memset(&o, 0, sizeof(o));
        o.type = MVHD_TYPE_DYNAMIC;
        o.path = (char *)p;
        o.geometry.cyl = 8330;
        o.geometry.heads = 16;
        o.geometry.spt = 63;
        vhd = mvhd_create_ex(o, &err);
        CHECK(vhd != NULL, "%s is not created: %s", p, mvhd_strerr(err));
        mvhd_close(vhd);
        memset(&hdd, 0, sizeof(hdd));
        hdd_load_ext(&hdd, p, 63, 16, 8330, 0);
        CHECK(hdd.img_type != HDD_IMG_RAW_RAM, "4 GB fit in a ramdisk of 2");
        hdd_close(&hdd);
}

static void case_ramdisk(void) {
        const char *p = path_of("ram.rdimg");
        hdd_file_t hdd;
        make_raw(p);
        open_image(&hdd, p);
        CHECK(hdd.img_type == HDD_IMG_RAW_RAM, "ram.rdimg is no ramdisk");
        random_transfers(&hdd, "ramdisk");
        check_all(&hdd, "ramdisk");
        CHECK(hdd_write_sectors(&hdd, TOTAL + 5, 1, buf) != 0, "ramdisk: writing outside says all is well");
        CHECK(hdd_read_sectors(&hdd, TOTAL + 5, 1, buf) != 0, "ramdisk: reading outside says all is well");
        CHECK(hdd_write_sectors(&hdd, -1, 1, buf) != 0, "ramdisk: writing at -1 says all is well");
        check_all(&hdd, "ramdisk");
        hdd_close(&hdd);
        memset(model, 0, sizeof(model));
        open_image(&hdd, p);
        check_all(&hdd, "ramdisk, loaded again"); /* writes are never saved */
        hdd_close(&hdd);
}

static const struct {
        const char *name;
        void (*run)(void);
} cases[] = {
        {"raw", case_raw},
        {"raw-short", case_raw_short},
        {"raw-outside", case_raw_outside},
        {"fixed", case_fixed},
        {"fixed-outside", case_fixed_outside},
        {"dynamic", case_dynamic},
        {"dynamic-outside", case_dynamic_outside},
        {"dynamic-nothing", case_dynamic_nothing},
        {"diff", case_diff},
        {"files-closed", case_files_closed},
        {"ramdisk", case_ramdisk},
        {"ramdisk-too-big", case_ramdisk_too_big},
};

int main(int argc, char **argv) {
        int i;
        if (argc < 2) {
                fprintf(stdout, "usage: %s DIR [CASE]\n", argv[0]);
                return 2;
        }
        dir = argv[1];
        for (i = 0; i < (int)(sizeof(cases) / sizeof(cases[0])); i++) {
                if (argc > 2 && strcmp(argv[2], cases[i].name))
                        continue;
                fprintf(stdout, "%s\n", cases[i].name);
                fflush(stdout);
                seed = 1;
                memset(model, 0, sizeof(model));
                cases[i].run();
        }
        fprintf(stdout, "%d failures\n", failures);
        return failures != 0;
}
