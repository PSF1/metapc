/* The CD-R/RW and DVD recorders: the recorder models of src/scsi/scsi_cd.c
   burning to a recordable image (src/cdrom/cdrom-recorder.c), driven command
   by command as a host adapter would. A blank disc is written at its next
   writable address, its track and session are closed, and what comes back
   (the image, the TOC, the disc and track information, a reread) is a plain
   ISO; and the rest: CD-ROM XA mode 2 form 1 data (Windows XP's IMAPI), CD-RW
   blanking, test writes, reserved tracks, a disc ejected half burnt, write
   pacing, and drives that cannot write. DVDs as growisofs burns them: DVD+R
   sequential, DVD+RW formatted and written anywhere, DVD-R incremental and
   disc at once, DVD-RW sequential, blanked and formatted to restricted
   overwrite; write speeds (GET PERFORMANCE, SET STREAMING). And what an ISO
   cannot hold, burnt to a BIN file with a CUE sheet and read back through the
   CD image reader: audio tracks written at once, sessions at once from a cue
   sheet (audio, mixed mode) and raw. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#include <winioctl.h>
#endif

#include "ibm.h"
#include "ide.h"
#include "ide_atapi.h"
#include "scsi.h"
#include "scsi_cd.h"
#include "cdrom-image.h"
#include "cdrom-recorder.h"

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

/* ---------------------------------------------------------------- what scsi_cd.c takes from the emulator */

ATAPI *atapi;
int cdrom_drive = CDROM_IMAGE, old_cdrom_drive = CDROM_IMAGE;
int ins;
int readflash;
static cpu_ctx_time_t cpu_time; /* tsc: the CPU's (cpu_ctx_time.h) */
#define CPU_CUR_FIRST ((struct cpu_ctx_t *)&cpu_time)
#include "cpu_cur_impl.h"
uint64_t TIMER_USEC = 1ull << 32;

void pclog(const char *format, ...) {}
void fatal(const char *format, ...) {
        fprintf(stdout, "fatal: %s\n", format);
        exit(1);
}

static pc_timer_t *cd_timer;
void timer_add(pc_timer_t *timer, void (*callback)(void *p), void *p, int start_timer) {
        timer->callback = callback;
        timer->p = p;
        timer->enabled = start_timer;
        cd_timer = timer;
}
void timer_enable(pc_timer_t *timer) { timer->enabled = 1; }
void timer_disable(pc_timer_t *timer) { timer->enabled = 0; }

static int kicked;
void scsi_bus_kick(scsi_bus_t *bus) { kicked = 1; }
void atapi_set_transfer_granularity(atapi_device_t *atapi_dev, int size) {}
void drivesnd_cd_attach(int max_speed, int is_dvd) {}
void drivesnd_cd_read(uint32_t lba) {}
void drivesnd_cd_audio(int playing) {}
void drivesnd_cd_tray(int open) {}
void sound_cd_audio_changed(void) {}
void ide_padstr(char *str, const char *src, int len) {
        int i;
        for (i = 0; i < len; i++)
                str[i ^ 1] = *src ? *src++ : ' ';
}

/* ---------------------------------------------------------------- a host adapter */

static void *dev;
static uint8_t din[65536 * 2];
static int din_len;
static int timer_waits; /* how many timer expiries the last command waited for */

/* Runs one command: sends dout (DATA OUT), collects DATA IN into din. Returns the status byte. */
static int exec(const uint8_t *cdb12, const uint8_t *dout, int dout_len) {
        uint8_t cdb[CDB_MAX_LEN];
        int out_pos = 0, phase;

        memset(cdb, 0, sizeof(cdb));
        memcpy(cdb, cdb12, 12);
        din_len = 0;
        timer_waits = 0;
        scsi_cd.start_command(dev);
        phase = scsi_cd.command(cdb, dev);
        for (;;) {
                if (phase == SCSI_PHASE_COMMAND) {
                        kicked = 0;
                        while (!kicked) {
                                if (!cd_timer || !cd_timer->enabled) {
                                        fprintf(stdout, "command %02x waits with no timer running\n", cdb[0]);
                                        exit(1);
                                }
                                cd_timer->enabled = 0;
                                timer_waits++;
                                cd_timer->callback(cd_timer->p);
                        }
                        phase = scsi_cd.command(cdb, dev);
                } else if (phase == SCSI_PHASE_DATA_OUT) {
                        while (!scsi_cd.write_complete(dev)) {
                                if (out_pos >= dout_len) {
                                        fprintf(stdout, "command %02x wants more data than sent\n", cdb[0]);
                                        exit(1);
                                }
                                scsi_cd.write(dout[out_pos++], dev);
                        }
                        phase = scsi_cd.command(cdb, dev);
                } else if (phase == SCSI_PHASE_DATA_IN) {
                        while (!scsi_cd.read_complete(dev) && din_len < (int)sizeof(din))
                                din[din_len++] = scsi_cd.read(dev);
                        break;
                } else
                        break;
        }
        return scsi_cd.get_status(dev);
}

static int sense_key, sense_asc, sense_ascq;

/* Runs a command and, when it fails, reads its sense. Returns the status byte. */
static int cmd(const uint8_t *cdb12, const uint8_t *dout, int dout_len) {
        int status = exec(cdb12, dout, dout_len);
        sense_key = sense_asc = sense_ascq = 0;
        if (status) {
                uint8_t save[256];
                int save_len = din_len;
                uint8_t rs[12] = {0x03, 0, 0, 0, 18};

                memcpy(save, din, sizeof(save));
                exec(rs, NULL, 0);
                sense_key = din[2] & 0x0f;
                sense_asc = din[12];
                sense_ascq = din[13];
                memcpy(din, save, sizeof(save));
                din_len = save_len;
        }
        return status;
}

/* After a disc goes in, the drive reports the change once: clear it. */
static void settle(void) {
        uint8_t tur[12] = {0};
        cmd(tur, NULL, 0);
        cmd(tur, NULL, 0);
}

static int be16(const uint8_t *b) { return (b[0] << 8) | b[1]; }

static uint32_t be32(const uint8_t *b) { return ((uint32_t)b[0] << 24) | ((uint32_t)b[1] << 16) | ((uint32_t)b[2] << 8) | b[3]; }

static void fill(uint8_t *b, uint32_t lba, int count) {
        int i;
        for (i = 0; i < count * 2048; i++)
                b[i] = (uint8_t)((lba * 2048 + i) * 7 + (lba + i / 2048) * 13);
}

static int write10(uint32_t lba, int count) {
        static uint8_t buf[2048 * 256];
        uint8_t cdb[12] = {0x2a, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, count >> 8, count};
        fill(buf, lba, count);
        return cmd(cdb, buf, count * 2048);
}

static int write12(uint32_t lba, int count) {
        static uint8_t buf[2048 * 256];
        uint8_t cdb[12] = {0xaa, 0, lba >> 24, lba >> 16, lba >> 8, lba, count >> 24, count >> 16, count >> 8, count};
        fill(buf, lba, count);
        return cmd(cdb, buf, count * 2048);
}

static int close_track(void) {
        uint8_t cdb[12] = {0x5b, 0, 1, 0, 0, 1};
        return cmd(cdb, NULL, 0);
}

static int close_session(void) {
        uint8_t cdb[12] = {0x5b, 0, 2};
        return cmd(cdb, NULL, 0);
}

static int sync_cache(void) {
        uint8_t cdb[12] = {0x35, 0x02};
        return cmd(cdb, NULL, 0);
}

static int disc_info(void) {
        uint8_t cdb[12] = {0x51, 0, 0, 0, 0, 0, 0, 0, 34};
        return cmd(cdb, NULL, 0);
}

/* READ TRACK INFORMATION by track number (0xff: the invisible track). */
static int track_info(int track) {
        uint8_t cdb[12] = {0x52, 1, 0, 0, 0, track, 0, 0, 36};
        return cmd(cdb, NULL, 0);
}

/* With what layer jump recording adds at the end. */
static int track_info_long(int track) {
        uint8_t cdb[12] = {0x52, 1, 0, 0, 0, track, 0, 0, 48};
        return cmd(cdb, NULL, 0);
}

static int read_toc(int format, int len) {
        uint8_t cdb[12] = {0x43, 0, format, 0, 0, 0, 0, len >> 8, len};
        return cmd(cdb, NULL, 0);
}

static int get_config(int rt, int start) {
        uint8_t cdb[12] = {0x46, rt, start >> 8, start, 0, 0, 0, 0x04, 0x00};
        return cmd(cdb, NULL, 0);
}

/* Is feature code in the last GET CONFIGURATION reply, and current? Returns -1 if absent. */
static int feature_current(int code) {
        int pos = 8, len = be32(din) + 4;
        while (pos + 4 <= len && pos + 4 <= din_len) {
                int c = (din[pos] << 8) | din[pos + 1];
                if (c == code)
                        return din[pos + 2] & 1;
                pos += 4 + din[pos + 3];
        }
        return -1;
}

static int mode_sense10(int page, int pc) {
        uint8_t cdb[12] = {0x5a, 0, (pc << 6) | page, 0, 0, 0, 0, 0x01, 0x00};
        return cmd(cdb, NULL, 0);
}

/* Offset of a page in the last MODE SENSE (10) reply, or -1. */
static int find_page(int page) {
        int pos = 8 + ((din[6] << 8) | din[7]);
        while (pos + 2 <= din_len) {
                if ((din[pos] & 0x3f) == page)
                        return pos;
                pos += 2 + din[pos + 1];
        }
        return -1;
}

/* MODE SELECT (10) of the write parameters page, built from the current one with changes. */
static int set_write_params(int write_type, int test, int block_type) {
        uint8_t buf[8 + 2 + 0x32];
        uint8_t cdb[12] = {0x55, 0x10, 0, 0, 0, 0, 0, 0, sizeof(buf)};
        int p;

        mode_sense10(5, 0);
        p = find_page(5);
        if (p < 0)
                return -1;
        memset(buf, 0, 8);
        memcpy(&buf[8], &din[p], 2 + 0x32);
        buf[8 + 2] = (buf[8 + 2] & ~0x1f) | (test ? 0x10 : 0) | write_type;
        buf[8 + 4] = (buf[8 + 4] & ~0x0f) | block_type;
        return cmd(cdb, buf, sizeof(buf));
}

static long file_size(const char *path) {
        FILE *f = fopen(path, "rb");
        long size;
        if (!f)
                return -1;
        fseek(f, 0, SEEK_END);
        size = ftell(f);
        fclose(f);
        return size;
}

static int file_matches(const char *path, int sectors) {
        static uint8_t want[2048], got[2048];
        FILE *f = fopen(path, "rb");
        int s, ok = 1;
        if (!f)
                return 0;
        for (s = 0; s < sectors && ok; s++) {
                fill(want, s, 1);
                ok = fread(got, 2048, 1, f) == 1 && !memcmp(want, got, 2048);
        }
        fclose(f);
        return ok;
}

static void state_has(const char *path, const char *line) {
        char sp[1100], buf[256];
        int found = 0;
        FILE *f;
        snprintf(sp, sizeof(sp), "%s%s", path, RECORDER_STATE_SUFFIX);
        f = fopen(sp, "r");
        CHECK(f, "no state file %s", sp);
        if (!f)
                return;
        while (fgets(buf, sizeof(buf), f))
                if (!strncmp(buf, line, strlen(line)))
                        found = 1;
        fclose(f);
        CHECK(found, "%s: no line \"%s\"", sp, line);
}

static void load(const char *path) {
        CHECK(!recorder_open(path), "can't open %s", path);
        settle();
}

static void use_model(const char *model) {
        cd_set_model((char *)model);
}

/* ---------------------------------------------------------------- tests */

static const char *RECORDER = "PCemCDRW (CD-RW recorder)";
#define CDR "cdrec-test-cdr.iso"
#define CDRW "cdrec-test-cdrw.iso"

/* Is a feature current, asked now? */
static int feature_current_now(int code) { return get_config(0, 0) ? -1 : feature_current(code); }

/* A blank CD-R burnt as cdrecord does it, and read back. */
static void test_burn_cdr(void) {
        uint32_t cap = recorder_capacity_for_minutes(80);
        uint8_t cdb[12];
        int p;

        use_model(RECORDER);
        CHECK(!recorder_create_blank(CDR, CD_MEDIA_CDR, 80), "can't create blank");
        CHECK(recorder_is_image(CDR), "blank disc not recognised");
        CHECK(cap == 359850, "80 minutes hold %u sectors", cap);
        load(CDR);

        /* What a recorder says it is. */
        CHECK(get_config(0, 0) == 0, "GET CONFIGURATION failed");
        CHECK(((din[6] << 8) | din[7]) == 0x0009, "current profile %04x, want CD-R", (din[6] << 8) | din[7]);
        CHECK(feature_current(0x002d) == 1, "Track at Once feature not current on a blank CD-R");
        CHECK(feature_current(0x0021) == 1, "Incremental Streaming Writable not current");
        CHECK(feature_current(0x0010) == 0, "a blank disc is not random readable");
        CHECK(get_config(2, 0x002d) == 0 && feature_current(0x002d) == 1 && feature_current(0x0000) == -1,
              "GET CONFIGURATION RT=2 should give the one feature");
        CHECK(mode_sense10(0x2a, 0) == 0 && (p = find_page(0x2a)) >= 0, "no capabilities page");
        if (p >= 0) {
                CHECK((din[p + 3] & 0x07) == 0x07, "page 2A write bits %02x", din[p + 3]);
                CHECK(din[p + 1] == 0x14, "page 2A length %02x", din[p + 1]);
                CHECK(((din[p + 18] << 8) | din[p + 19]) == 16 * 176, "max write speed %d", (din[p + 18] << 8) | din[p + 19]);
        }
        CHECK(mode_sense10(5, 0) == 0 && (p = find_page(5)) >= 0, "no write parameters page");
        if (p >= 0)
                CHECK((din[p + 2] & 0x0f) == 1 && (din[p + 4] & 0x0f) == 8, "default write parameters %02x %02x", din[p + 2],
                      din[p + 4]);
        CHECK(mode_sense10(5, 1) == 0 && (p = find_page(5)) >= 0 && din[p + 2] == 0x1f, "write parameters not changeable");

        /* The blank disc. */
        CHECK(disc_info() == 0 && (din[2] & 0x1f) == 0x00, "blank disc status %02x", din[2]);
        CHECK(din[21] == 80 && din[22] == 0 && din[23] == 0, "last possible lead-out %d:%d:%d", din[21], din[22], din[23]);
        CHECK(track_info(0xff) == 0, "track info of the invisible track failed");
        CHECK(din[2] == 1 && (din[7] & 1) && be32(&din[12]) == 0 && be32(&din[16]) == cap && (din[6] & 0x40),
              "blank track: track %d nwa_v %d nwa %u free %u", din[2], din[7] & 1, be32(&din[12]), be32(&din[16]));
        CHECK(read_toc(4, 28) == 0 && (din[6] & 0xc0) == 0x80 && din[12] == 80 && din[13] == 0 && din[14] == 0,
              "ATIP: type %02x lead-out %02x:%02x:%02x", din[6], din[12], din[13], din[14]);
        CHECK(read_toc(0, 12) == 2 && sense_key == 5, "a blank disc has a TOC");

        /* Writes go to the next writable address only. */
        CHECK(write10(5, 2) == 2 && sense_key == 5 && sense_asc == 0x21 && sense_ascq == 0x02,
              "write past the NWA: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        CHECK(write10(0, 40) == 0, "WRITE (10) of 40 sectors failed");
        CHECK(write12(40, 10) == 0, "WRITE (12) of 10 sectors failed");
        CHECK(track_info(1) == 0 && be32(&din[12]) == 50 && be32(&din[16]) == cap - 50 && !(din[6] & 0x40),
              "open track: nwa %u free %u", be32(&din[12]), be32(&din[16]));
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x05, "disc with an open track: %02x", din[2]);
        state_has(CDR, "track open");

        /* Close the track and the session. */
        CHECK(close_track() == 0, "CLOSE TRACK failed");
        state_has(CDR, "track closed");
        CHECK(read_toc(0, 100) == 0 && din_len == 20, "TOC after closing the track: %d bytes", din_len);
        CHECK(din[6] == 1 && be32(&din[8]) == 0 && din[14] == 0xaa && be32(&din[16]) == 50, "TOC: track %d at %u, lead-out at %u",
              din[6], be32(&din[8]), be32(&din[16]));
        CHECK(read_toc(3, 100) == 0 && din_len == 15 && din[7] == 1, "PMA: %d bytes", din_len);
        CHECK(track_info(0xff) == 0 && din[2] == 2 && be32(&din[8]) == 50 + 157, "next track %d starts at %u", din[2],
              be32(&din[8]));
        CHECK(track_info(1) == 0 && be32(&din[24]) == 50 && !(din[7] & 1), "closed track: size %u", be32(&din[24]));
        CHECK(close_session() == 0, "CLOSE SESSION failed");
        state_has(CDR, "disc complete");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "closed disc status %02x", din[2]);
        CHECK(get_config(0, 0) == 0 && feature_current(0x002d) == 0 && feature_current(0x0010) == 1,
              "features of a closed CD-R");
        CHECK(write10(50, 1) == 2 && sense_asc == 0x21, "a closed CD-R took a write");
        {
                uint8_t blank[12] = {0xa1, 1};
                CHECK(cmd(blank, NULL, 0) == 2 && sense_key == 5, "a CD-R was blanked");
        }

        /* What was burnt: the image, and reads. */
        CHECK(file_size(CDR) == 50 * 2048, "image is %ld bytes", file_size(CDR));
        CHECK(file_matches(CDR, 50), "image holds other data");
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x28;
        cdb[5] = 16;
        cdb[8] = 16;
        CHECK(cmd(cdb, NULL, 0) == 0 && din_len == 16 * 2048, "READ (10) gave %d bytes", din_len);
        {
                static uint8_t want[16 * 2048];
                fill(want, 16, 16);
                CHECK(!memcmp(din, want, sizeof(want)), "READ (10) read other data");
        }

        /* It stays burnt. */
        recorder_close();
        load(CDR);
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x25;
        CHECK(cmd(cdb, NULL, 0) == 0 && be32(din) == 49 && be32(&din[4]) == 2048, "READ CAPACITY %u", be32(din));
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "closed disc status %02x after reloading", din[2]);
        recorder_close();
}

/* -dummy: the disc is left as it was. */
static void test_test_write(void) {
        use_model(RECORDER);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 74);
        load(CDR);
        CHECK(set_write_params(1, 1, 8) == 0, "MODE SELECT of a test write failed");
        CHECK(write10(0, 20) == 0, "test write failed");
        CHECK(close_track() == 0 && close_session() == 0, "closing after a test write failed");
        CHECK(file_size(CDR) == 0, "a test write wrote %ld bytes", file_size(CDR));
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0, "a test write changed the disc: %02x", din[2]);
        CHECK(set_write_params(4, 0, 8) == 2 && sense_asc == 0x26, "write type 4 accepted");
        CHECK(set_write_params(1, 0, 1) == 2 && sense_asc == 0x26, "track at once accepted blocks with sub-channels");
        /* In as many writes as a real burn (each one after the first was refused, as the disc does not grow). */
        CHECK(set_write_params(1, 1, 8) == 0, "MODE SELECT of a test write failed");
        CHECK(write10(0, 20) == 0 && write10(20, 20) == 0 && write12(40, 20) == 0, "a test write of three commands: %d/%02x/%02x",
              sense_key, sense_asc, sense_ascq);
        CHECK(close_track() == 0 && close_session() == 0 && file_size(CDR) == 0, "the end of the test write");
        CHECK(set_write_params(1, 0, 8) == 0, "back to a real write failed");
        recorder_close();
}

/* CD-ROM XA, as Windows XP's IMAPI burns it: mode 2 form 1 data, 2048-byte blocks
   (data block type 10), or with their 8-byte subheader (type 11, cdrecord -xa1).
   The image keeps the 2048 bytes of user data of each sector. */
static void test_xa_mode2(void) {
        /* IMAPI's MODE SELECT (10), as captured from Windows XP SP3: track at once,
           next session allowed, track mode 4, data block type 10, session format 20h. */
        static const uint8_t imapi_page5[16] = {0x05, 0x32, 0x01, 0xc4, 0x0a, 0x00, 0x00, 0x00,
                                                0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x96};
        uint8_t sel[8 + 2 + 0x32];
        uint8_t sel_cdb[12] = {0x55, 0x10, 0, 0, 0, 0, 0, 0, sizeof(sel)};
        uint8_t close_session_immed[12] = {0x5b, 0x01, 0x02, 0, 0, 0x01};
        static uint8_t buf[2056 * 10];
        int p, s;

        use_model(RECORDER);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        memset(sel, 0, sizeof(sel));
        memcpy(&sel[8], imapi_page5, sizeof(imapi_page5));
        CHECK(cmd(sel_cdb, sel, sizeof(sel)) == 0, "IMAPI's write parameters refused: %d/%02x/%02x", sense_key, sense_asc,
              sense_ascq);
        CHECK(mode_sense10(5, 0) == 0 && (p = find_page(5)) >= 0, "no write parameters page");
        if (p >= 0)
                CHECK((din[p + 4] & 0x0f) == 10 && din[p + 8] == 0x20, "write parameters after IMAPI's: %02x %02x", din[p + 4],
                      din[p + 8]);
        CHECK(write10(0, 20) == 0, "mode 2 form 1 write failed");
        CHECK(close_track() == 0 && cmd(close_session_immed, NULL, 0) == 0, "closing the XA disc failed");
        CHECK(file_size(CDR) == 20 * 2048 && file_matches(CDR, 20), "XA image: %ld bytes", file_size(CDR));
        recorder_close();

        /* With the subheader: 2056-byte blocks, the subheader left out of the image. */
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_params(1, 0, 11) == 0, "data block type 11 refused");
        for (s = 0; s < 10; s++) {
                static const uint8_t subheader[8] = {0, 0, 0x08, 0, 0, 0, 0x08, 0};
                memcpy(&buf[s * 2056], subheader, 8);
                fill(&buf[s * 2056 + 8], s, 1);
        }
        {
                uint8_t cdb[12] = {0x2a, 0, 0, 0, 0, 0, 0, 0, 10};
                CHECK(cmd(cdb, buf, 10 * 2056) == 0, "WRITE of 2056-byte blocks failed");
        }
        CHECK(close_track() == 0 && close_session() == 0, "closing the XA disc failed");
        CHECK(file_size(CDR) == 10 * 2048 && file_matches(CDR, 10), "XA image with subheaders: %ld bytes", file_size(CDR));
        recorder_close();

        /* Mode 2 formless, form 2 and mixed form can't go to an ISO. */
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_params(1, 0, 9) == 2 && sense_asc == 0x26, "mode 2 formless accepted");
        CHECK(set_write_params(1, 0, 12) == 2 && sense_asc == 0x26, "mode 2 form 2 accepted");
        CHECK(set_write_params(1, 0, 13) == 2 && sense_asc == 0x26, "mode 2 mixed form accepted");
        recorder_close();
}

/* A CD-RW made from an image, blanked and burnt again. */
static void test_cdrw(void) {
        FILE *f = fopen(CDRW, "wb");
        static uint8_t buf[20 * 2048];
        use_model(RECORDER);
        fwrite(buf, sizeof(buf), 1, f);
        fclose(f);
        CHECK(!recorder_make_rewritable(CDRW), "can't make a CD-RW");
        load(CDRW);
        CHECK(get_config(0, 0) == 0 && ((din[6] << 8) | din[7]) == 0x000a, "CD-RW profile %04x", (din[6] << 8) | din[7]);
        CHECK(feature_current(0x002d) == 1, "a complete CD-RW can be written after blanking");
        CHECK(disc_info() == 0 && din[2] == 0x1e, "complete CD-RW: %02x", din[2]);
        {
                uint8_t blank[12] = {0xa1, 1};
                CHECK(cmd(blank, NULL, 0) == 0, "BLANK failed");
        }
        CHECK(file_size(CDRW) == 0, "blanked image is %ld bytes", file_size(CDRW));
        CHECK(disc_info() == 0 && din[2] == 0x10, "blanked CD-RW: %02x", din[2]);
        CHECK(write10(0, 8) == 0 && close_session() == 0, "burning the CD-RW again failed");
        CHECK(file_size(CDRW) == 8 * 2048 && file_matches(CDRW, 8), "CD-RW image after burning: %ld bytes", file_size(CDRW));
        recorder_close();
}

/* A disc ejected half burnt is continued later. */
static void test_eject_and_continue(void) {
        use_model(RECORDER);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(write10(0, 20) == 0, "first part failed");
        recorder_close();
        load(CDR);
        CHECK(track_info(0xff) == 0 && din[2] == 1 && be32(&din[12]) == 20, "after reloading: track %d nwa %u", din[2],
              be32(&din[12]));
        CHECK(write10(20, 5) == 0 && close_track() == 0 && close_session() == 0, "finishing the disc failed");
        CHECK(file_size(CDR) == 25 * 2048 && file_matches(CDR, 25), "image after continuing: %ld bytes", file_size(CDR));
        recorder_close();
}

/* RESERVE TRACK: the track gets its size, and is padded when closed. */
static void test_reserve(void) {
        uint8_t cdb[12] = {0x53, 0, 0, 0, 0, 0, 0, 0, 30};
        use_model(RECORDER);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(cmd(cdb, NULL, 0) == 0, "RESERVE TRACK failed");
        CHECK(track_info(1) == 0 && (din[6] & 0x80) && be32(&din[24]) == 30 && be32(&din[16]) == 30,
              "reserved track: size %u free %u", be32(&din[24]), be32(&din[16]));
        CHECK(write10(0, 10) == 0, "writing a reserved track failed");
        CHECK(write10(10, 21) == 2 && sense_asc == 0x21, "wrote past the reserved size");
        CHECK(close_track() == 0 && close_session() == 0, "closing the reserved track failed");
        CHECK(file_size(CDR) == 30 * 2048 && file_matches(CDR, 10), "reserved track image: %ld bytes", file_size(CDR));
        CHECK(cmd(cdb, NULL, 0) == 2, "reserved a track on a closed disc");
        recorder_close();
}

/* Paced writes take the time they would at the write speed. */
static void test_pacing(void) {
        use_model(RECORDER);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        cd_write_pacing = 0;
        CHECK(write10(0, 32) == 0 && timer_waits == 0, "unpaced write waited %d ms", timer_waits);
        cd_write_pacing = 1;
        CHECK(write10(32, 160) == 0, "paced write failed");
        /* 160 sectors at 16x: 160 * 12 ms / 16 = 120 ms. */
        CHECK(timer_waits >= 115 && timer_waits <= 125, "paced write waited %d ms", timer_waits);
        cd_write_pacing = 0;
        CHECK(file_size(CDR) == 192 * 2048 && file_matches(CDR, 192), "paced image: %ld bytes", file_size(CDR));
        recorder_close();
}

/* Drives and discs that can't write. */
static void test_read_only(void) {
        use_model("PCemCD");
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(write10(0, 1) == 2 && sense_key == 5 && sense_asc == 0x20, "a CD-ROM drive took a WRITE: %d/%02x", sense_key,
              sense_asc);
        CHECK(get_config(0, 0) == 2 && sense_asc == 0x20, "a CD-ROM drive answered GET CONFIGURATION");
        CHECK(mode_sense10(5, 0) == 2, "a CD-ROM drive has a write parameters page");
        CHECK(mode_sense10(0x2a, 0) == 0 && din[find_page(0x2a) + 3] == 0, "a CD-ROM drive says it writes");
        recorder_close();
        use_model("PCemDVD (DVD-ROM)");
        load(CDR);
        CHECK(get_config(0, 0) == 0 && feature_current(0x002d) == -1, "a DVD-ROM drive has Track at Once");
        recorder_close();
}

/* ---------------------------------------------------------------- audio, session at once, BIN/CUE */

#define ACD "cdrec-test-audio.cue"
#define ABIN "cdrec-test-audio.bin"

static void remove_disc(const char *path) {
        static const char *suffixes[] = {"", RECORDER_STATE_SUFFIX, ".bin", ".cue"};
        char p[1100];
        int i;
        for (i = 0; i < 4; i++) {
                snprintf(p, sizeof(p), "%s%s", path, suffixes[i]);
                remove(p);
        }
}

/* Blocks of size bytes with what sector lba + n would have: byte i of a block is lba * 7 + i / 256 + i, so that two of
   them never look the same. */
static void fill_blocks(uint8_t *b, uint32_t lba, int count, int size) {
        int n, i;
        for (n = 0; n < count; n++)
                for (i = 0; i < size; i++)
                        b[n * size + i] = (uint8_t)((lba + n) * 7 + (i >> 8) + i);
}

static int write_blocks(uint32_t lba, int count, int size, const uint8_t *data) {
        static uint8_t buf[2448 * 64];
        uint8_t cdb[12] = {0x2a, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, count >> 8, count};
        if (!data) {
                fill_blocks(buf, lba, count, size);
                data = buf;
        }
        return cmd(cdb, data, count * size);
}

/* MODE SELECT of the whole start of the write parameters page. */
static int set_write_page(int write_type, int multi, int track_mode, int block_type) {
        uint8_t buf[8 + 2 + 0x32] = {0};
        uint8_t cdb[12] = {0x55, 0x10, 0, 0, 0, 0, 0, 0, sizeof(buf)};
        buf[8] = 5;
        buf[9] = 0x32;
        buf[10] = write_type;
        buf[11] = (multi << 6) | track_mode;
        buf[12] = block_type;
        buf[23] = 150;
        return cmd(cdb, buf, sizeof(buf));
}

static int read_cd_raw(uint32_t lba, int count) {
        uint8_t cdb[12] = {0xbe, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, 0, count, 0xf8};
        return cmd(cdb, NULL, 0);
}

static int read10(uint32_t lba, int count) {
        uint8_t cdb[12] = {0x28, 0, lba >> 24, lba >> 16, lba >> 8, lba, 0, 0, count};
        return cmd(cdb, NULL, 0);
}

/* Does the sector read back hold what fill_blocks made of lba? */
static int raw_is(uint32_t at, uint32_t lba) {
        uint8_t want[2352];
        fill_blocks(want, lba, 1, 2352);
        return read_cd_raw(at, 1) == 0 && din_len == 2352 && !memcmp(din, want, 2352);
}

static int raw_is_zero(uint32_t at) {
        static const uint8_t zero[2352];
        return read_cd_raw(at, 1) == 0 && din_len == 2352 && !memcmp(din, zero, 2352);
}

static int data_is(uint32_t at, uint32_t lba) {
        uint8_t want[2048];
        fill_blocks(want, lba, 1, 2048);
        return read10(at, 1) == 0 && din_len == 2048 && !memcmp(din, want, 2048);
}

/* Where the normal TOC says a track (0xaa: the lead-out) starts, -1: it is not there; its control in *ctl. */
static long toc_start(int track, int *ctl) {
        int p;
        if (read_toc(0, 1000))
                return -2;
        for (p = 4; p + 8 <= din_len; p += 8)
                if (din[p + 2] == track) {
                        if (ctl)
                                *ctl = din[p + 1] & 0x0f;
                        return (long)be32(&din[p + 4]);
                }
        return -1;
}

static int gf_times(int a, int b) {
        int r = 0;
        for (; b; b >>= 1, a = (a << 1) ^ ((a & 0x80) ? 0x11d : 0))
                if (b & 1)
                        r ^= a;
        return r;
}

/* A mode 1 sector: sync, address, mode, EDC, and every P and Q codeword a Reed-Solomon one (its
   bytes add up to 0, and so do they times the powers of 2). Checked bit by bit, not as the recorder makes them. */
static int sector_is_sound(const uint8_t *s, uint32_t lba) {
        static const uint8_t sync[12] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
        uint32_t f = lba + 150, crc = 0;
        int m = f / 4500, sec = (f / 75) % 60, fr = f % 75, i, j, pass, ok = 1;

        ok &= !memcmp(s, sync, 12) && s[12] == (m / 10) * 16 + m % 10 && s[13] == (sec / 10) * 16 + sec % 10 &&
              s[14] == (fr / 10) * 16 + fr % 10;
        if (s[15] == 1) {
                for (i = 0; i < 2068; i++)
                        for (j = 0; j < 8; j++) {
                                int bit = (s[i] >> j) & 1;
                                crc = (crc >> 1) ^ (((crc ^ bit) & 1) ? 0xd8018001u : 0);
                        }
                ok &= crc == 0;
        }
        for (pass = 0; pass < 2; pass++) {
                int count = pass ? 52 : 86, len = pass ? 45 : 26, c, n;
                for (c = 0; c < count; c++) {
                        int s0 = 0, s1 = 0;
                        for (n = 0; n < len; n++) {
                                int pos, v;
                                if (pass)
                                        pos = n < 43 ? ((c / 2) * 86 + n * 88) % 2236 + (c & 1) : 2236 + (n - 43) * 52 + c;
                                else
                                        pos = n * 86 + c;
                                v = (s[15] == 2 && pos < 4) ? 0 : s[12 + pos];
                                s0 ^= v;
                                s1 = gf_times(s1, 2) ^ v;
                        }
                        ok &= !s0 && !s1;
                }
        }
        return ok;
}

/* Two audio tracks written at once on a disc whose image is an .iso: what an ISO can't hold goes to a BIN file. */
static void test_tao_audio(void) {
        int ctl = -1;

        use_model(RECORDER);
        remove_disc(CDR);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_page(1, 0, 0, 0) == 0, "audio blocks refused: %d/%02x", sense_key, sense_asc);
        CHECK(write_blocks(0, 40, 2352, NULL) == 0 && write_blocks(40, 60, 2352, NULL) == 0, "audio write failed: %d/%02x/%02x",
              sense_key, sense_asc, sense_ascq);
        CHECK(track_info(1) == 0 && !(din[5] & 4) && be32(&din[12]) == 100, "open audio track: mode %02x nwa %u", din[5],
              be32(&din[12]));
        /* Ejected in the middle of a track, and continued. */
        recorder_close();
        load(CDR);
        CHECK(set_write_page(1, 0, 4, 8) == 0 && write10(100, 1) == 2 && sense_asc == 0x64, "data in an audio track: %02x", sense_asc);
        CHECK(set_write_page(1, 0, 0, 0) == 0 && write_blocks(100, 20, 2352, NULL) == 0, "the track was not continued");
        CHECK(close_track() == 0, "CLOSE TRACK failed");
        CHECK(track_info(0xff) == 0 && din[2] == 2 && be32(&din[12]) == 120 + 157, "next track %d at %u", din[2], be32(&din[12]));
        CHECK(set_write_page(1, 0, 2, 0) == 0 && write_blocks(277, 50, 2352, NULL) == 0 && close_track() == 0, "track 2 failed");
        CHECK(read_toc(0, 100) == 2, "a TOC before the session is closed");
        CHECK(read_toc(3, 100) == 0 && din_len == 4 + 11 * 2 && din[4 + 11 + 3] == 2 && (din[5] & 4) == 0, "PMA: %d bytes", din_len);
        CHECK(close_session() == 0, "CLOSE SESSION failed");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && din[3] == 1 && din[4] == 1 && din[6] == 2, "closed disc %02x, tracks to %d",
              din[2], din[6]);
        CHECK(toc_start(1, &ctl) == 0 && ctl == 0 && toc_start(2, &ctl) == 277 && ctl == 0 && toc_start(0xaa, NULL) == 327,
              "TOC: %ld %ld, lead-out %ld", toc_start(1, NULL), toc_start(2, NULL), toc_start(0xaa, NULL));
        CHECK(track_info(2) == 0 && be32(&din[8]) == 277 && be32(&din[24]) == 50, "track 2 at %u, %u sectors", be32(&din[8]),
              be32(&din[24]));
        CHECK(raw_is(0, 0) && raw_is(119, 119) && raw_is(277, 277) && raw_is(326, 326), "audio read back");
        CHECK(raw_is_zero(200), "the gap between the tracks is not silent");
        CHECK(file_size(CDR) == 0 && file_size(CDR ".bin") == 170 * 2352, "files: %ld %ld", file_size(CDR), file_size(CDR ".bin"));
        /* It plays. */
        {
                uint8_t play[12] = {0x47, 0, 0, 0, 5, 52, 0, 5, 54}; /* LBA 277 to 279 */
                uint8_t sub[12] = {0x42, 0, 0x40, 1, 0, 0, 0, 0, 16};
                static int16_t out[588 * 2];
                uint8_t want[2352];
                CHECK(cmd(play, NULL, 0) == 0, "PLAY AUDIO MSF failed: %d/%02x", sense_key, sense_asc);
                CHECK(cmd(sub, NULL, 0) == 0 && din[1] == 0x11 && din[6] == 2, "sub-channel: status %02x track %d", din[1], din[6]);
                image_audio_callback(out, 588 * 2);
                fill_blocks(want, 277, 1, 2352);
                CHECK(!memcmp(out, want, sizeof(want)), "the disc plays other audio");
        }
        /* The same when it is loaded again, and in a drive that only reads the sheet. */
        recorder_close();
        load(CDR);
        CHECK(toc_start(2, NULL) == 277 && raw_is(326, 326), "after loading it again");
        CHECK(image_open((char *)CDR ".cue") == 0, "the sheet can't be read");
        settle();
        CHECK(toc_start(2, NULL) == 277 && toc_start(0xaa, NULL) == 327 && raw_is(326, 326), "the sheet reads otherwise");
        image_close();
        remove_disc(CDR);
}

static int msf_entry(uint8_t *e, int ctladr, int track, int index, int form, int lba) {
        e[0] = ctladr;
        e[1] = track;
        e[2] = index;
        e[3] = form;
        e[4] = 0;
        e[5] = (lba + 150) / 4500;
        e[6] = ((lba + 150) / 75) % 60;
        e[7] = (lba + 150) % 75;
        return 8;
}

static int send_cue_sheet(const uint8_t *cue, int len) {
        uint8_t cdb[12] = {0x5d, 0, 0, 0, 0, 0, len >> 16, len >> 8, len};
        return cmd(cdb, cue, len);
}

static int sheet_has(const char *path, const char *text) {
        static char buf[65536];
        FILE *f = fopen(path, "r");
        size_t n = f ? fread(buf, 1, sizeof(buf) - 1, f) : 0;
        if (f)
                fclose(f);
        buf[n] = 0;
        return strstr(buf, text) != NULL;
}

/* An audio CD, disc at once: three tracks, one with a pregap of its own and a second index, a pause the drive makes,
   catalogue number and ISRC. */
static void test_dao_audio(void) {
        uint8_t cue[8 * 16];
        int n = 0, lba;

        use_model(RECORDER);
        remove_disc(ACD);
        remove(ABIN);
        CHECK(!recorder_create_blank(ACD, CD_MEDIA_CDR, 74), "can't create a blank .cue");
        load(ACD);
        CHECK(get_config(0, 0) == 0 && feature_current(0x002e) == 1, "CD Mastering not current on a blank CD-R");
        CHECK(set_write_page(2, 0, 0, 0) == 0, "session at once refused: %d/%02x", sense_key, sense_asc);
        CHECK(write_blocks(0u - 150, 1, 2352, NULL) == 2 && sense_asc == 0x2c, "written without a cue sheet");

        memcpy(&cue[n], "\x02" "1234567", 8);
        n += 8;
        memcpy(&cue[n], "\x02" "890123\0", 8);
        n += 8;
        n += msf_entry(&cue[n], 0x01, 0, 0, 0x01, -150);
        n += msf_entry(&cue[n], 0x01, 1, 0, 0x00, -150);
        n += msf_entry(&cue[n], 0x01, 1, 1, 0x00, 0);
        memcpy(&cue[n], "\x03\x02" "ESAAA2", 8);
        n += 8;
        memcpy(&cue[n], "\x03\x02" "600001", 8);
        n += 8;
        n += msf_entry(&cue[n], 0x21, 2, 0, 0x00, 100);
        n += msf_entry(&cue[n], 0x21, 2, 1, 0x00, 130);
        n += msf_entry(&cue[n], 0x21, 2, 2, 0x00, 180);
        n += msf_entry(&cue[n], 0x01, 3, 0, 0x01, 200);
        n += msf_entry(&cue[n], 0x01, 3, 1, 0x00, 250);
        n += msf_entry(&cue[n], 0x01, 0xaa, 1, 0x01, 300);
        CHECK(send_cue_sheet(cue, n) == 0, "cue sheet refused: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 3) == 0, "a cue sheet alone changed the disc");
        /* As cdrecord: the first pregap too, then all but the pause of track 3. */
        CHECK(write_blocks(0u - 140, 10, 2352, NULL) == 0, "the start of the pregap can't be left out");
        for (lba = -130; lba < 200; lba += 30)
                CHECK(write_blocks(lba, 30, 2352, NULL) == 0, "session at once write at %d: %02x/%02x", lba, sense_asc, sense_ascq);
        CHECK(write_blocks(200, 1, 2352, NULL) == 2, "wrote where the drive makes the pause");
        CHECK(write_blocks(240, 1, 2352, NULL) == 2, "wrote where the drive makes the pause");
        CHECK(write_blocks(260, 1, 2352, NULL) == 2 && sense_asc == 0x21, "a hole in a session at once");
        CHECK(write_blocks(250, 49, 2352, NULL) == 0, "after the pause: %02x/%02x", sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x05, "session at once under way: %02x", din[2]);
        CHECK(write_blocks(299, 2, 2352, NULL) == 2, "wrote past the lead-out");
        CHECK(write_blocks(299, 1, 2352, NULL) == 0, "last sector");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && din[6] == 3, "the drive did not close the disc: %02x", din[2]);
        CHECK(sync_cache() == 0, "SYNCHRONIZE CACHE after it");

        CHECK(toc_start(1, NULL) == 0 && toc_start(2, NULL) == 130 && toc_start(3, NULL) == 250 && toc_start(0xaa, NULL) == 300,
              "TOC: %ld %ld %ld, lead-out %ld", toc_start(1, NULL), toc_start(2, NULL), toc_start(3, NULL), toc_start(0xaa, NULL));
        CHECK(raw_is(0, 0) && raw_is(99, 99) && raw_is(100, 100) && raw_is(130, 130) && raw_is(199, 199) && raw_is(250, 250) &&
                      raw_is(299, 299),
              "audio read back");
        CHECK(raw_is_zero(200) && raw_is_zero(249), "the pause is not silent");
        CHECK(file_size(ABIN) == 300 * 2352, "BIN file of %ld bytes", file_size(ABIN));
        CHECK(sheet_has(ACD, "FILE \"" ABIN "\" BINARY\n") && sheet_has(ACD, "CATALOG 1234567890123\n") &&
                      sheet_has(ACD, "  TRACK 02 AUDIO\n    FLAGS DCP\n    ISRC ESAAA2600001\n    INDEX 00 00:01:25\n"
                                     "    INDEX 01 00:01:55\n    INDEX 02 00:02:30\n"),
              "the sheet is missing something");
        recorder_close();
        load(ACD);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && toc_start(3, NULL) == 250 && raw_is(299, 299), "after loading it again");
        recorder_close();
        remove(ACD RECORDER_STATE_SUFFIX);
        CHECK(image_open((char *)ACD) == 0, "the sheet can't be read");
        settle();
        CHECK(toc_start(2, NULL) == 130 && toc_start(0xaa, NULL) == 300 && raw_is(130, 130), "the sheet reads otherwise");
        image_close();
}

/* Mixed mode: a data track and two of audio, disc at once. */
static void test_dao_mixed(void) {
        uint8_t cue[8 * 9], s[2352];
        int n = 0, ctl = 0;
        FILE *f;

        use_model(RECORDER);
        remove_disc(ACD);
        remove(ABIN);
        recorder_create_blank(ACD, CD_MEDIA_CDRW, 80);
        load(ACD);
        CHECK(set_write_page(2, 0, 4, 8) == 0, "session at once refused");
        n += msf_entry(&cue[n], 0x41, 0, 0, 0x14, -150);
        n += msf_entry(&cue[n], 0x41, 1, 0, 0x10, -150);
        n += msf_entry(&cue[n], 0x41, 1, 1, 0x10, 0);
        n += msf_entry(&cue[n], 0x01, 2, 0, 0x00, 60);
        n += msf_entry(&cue[n], 0x01, 2, 1, 0x00, 210);
        n += msf_entry(&cue[n], 0x01, 3, 0, 0x00, 260);
        n += msf_entry(&cue[n], 0x01, 3, 1, 0x00, 261);
        n += msf_entry(&cue[n], 0x01, 0xaa, 1, 0x01, 300);
        CHECK(send_cue_sheet(cue, n) == 0, "cue sheet refused: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        CHECK(write_blocks(0u - 150, 60, 2048, NULL) == 0 && write_blocks(0u - 90, 60, 2048, NULL) == 0 &&
                      write_blocks(0u - 30, 60, 2048, NULL) == 0 && write_blocks(30, 30, 2048, NULL) == 0,
              "data blocks: %02x/%02x", sense_asc, sense_ascq);
        CHECK(write_blocks(60, 60, 2352, NULL) == 0 && write_blocks(120, 60, 2352, NULL) == 0 && write_blocks(180, 60, 2352, NULL) == 0 &&
                      write_blocks(240, 60, 2352, NULL) == 0,
              "audio blocks: %02x/%02x", sense_asc, sense_ascq);
        CHECK(toc_start(1, &ctl) == 0 && ctl == 4 && toc_start(2, &ctl) == 210 && ctl == 0 && toc_start(3, NULL) == 261 &&
                      toc_start(0xaa, NULL) == 300,
              "TOC: %ld %ld %ld", toc_start(1, NULL), toc_start(2, NULL), toc_start(3, NULL));
        CHECK(data_is(0, 0) && data_is(59, 59) && raw_is(60, 60) && raw_is(210, 210) && raw_is(299, 299), "read back");
        CHECK(track_info(1) == 0 && (din[5] & 4) && (din[6] & 0x0f) == 1 && track_info(2) == 0 && !(din[5] & 4), "modes of the tracks");
        f = fopen(ABIN, "rb");
        fseek(f, 59 * 2352, SEEK_SET);
        CHECK(f && fread(s, 2352, 1, f) == 1 && s[15] == 1 && sector_is_sound(s, 59), "the raw data sector is wrong");
        if (f)
                fclose(f);
        s[1000] ^= 1;
        CHECK(!sector_is_sound(s, 59), "the check of the sector finds nothing wrong");
        CHECK(sheet_has(ACD, "TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n    INDEX 00 00:00:60\n    INDEX 01 00:02:60\n"),
              "sheet of a mixed mode disc");
        /* Blanked, nothing of it is left. */
        {
                uint8_t blank[12] = {0xa1, 1};
                CHECK(cmd(blank, NULL, 0) == 0 && disc_info() == 0 && (din[2] & 0x0f) == 0, "BLANK: %02x", din[2]);
                CHECK(file_size(ABIN) <= 0 && file_size(ACD) == 0, "blanked disc: %ld and %ld bytes", file_size(ABIN), file_size(ACD));
                CHECK(read10(0, 1) == 2, "a blanked disc reads");
        }
        recorder_close();
}

/* One data track at once is still an ISO; and cue sheets a drive refuses. */
static void test_dao_data(void) {
        uint8_t cue[8 * 5], bad[8 * 5];
        int n = 0, lba;

        use_model(RECORDER);
        remove_disc(CDR);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_page(2, 0, 4, 8) == 0, "session at once refused");
        n += msf_entry(&cue[n], 0x41, 0, 0, 0x14, -150);
        n += msf_entry(&cue[n], 0x41, 1, 0, 0x10, -150);
        n += msf_entry(&cue[n], 0x41, 1, 1, 0x10, 0);
        n += msf_entry(&cue[n], 0x41, 0xaa, 1, 0x14, 90);

        CHECK(send_cue_sheet(cue, n - 8) == 2 && sense_asc == 0x26, "a cue sheet without lead-out");
        memcpy(bad, cue, n);
        bad[8 * 2 + 1] = 3;
        CHECK(send_cue_sheet(bad, n) == 2 && sense_asc == 0x26, "a cue sheet with tracks missing");
        memcpy(bad, cue, n);
        bad[8 * 1 + 3] = bad[8 * 2 + 3] = 0x40;
        CHECK(send_cue_sheet(bad, n) == 2 && sense_asc == 0x26, "a cue sheet with sub-channels");
        memcpy(bad, cue, n);
        bad[8 * 3 + 5] = 81;
        CHECK(send_cue_sheet(bad, n) == 2 && sense_asc == 0x21, "a cue sheet longer than the disc: %02x", sense_asc);

        CHECK(send_cue_sheet(cue, n) == 0, "cue sheet refused");
        for (lba = -150; lba < 90; lba += 30)
                CHECK(write10(lba, 30) == 0, "write at %d: %02x/%02x", lba, sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "disc not closed: %02x", din[2]);
        CHECK(file_size(CDR) == 90 * 2048 && file_matches(CDR, 90) && file_size(CDR ".bin") < 0 && file_size(CDR ".cue") < 0,
              "not an ISO: %ld bytes", file_size(CDR));
        CHECK(send_cue_sheet(cue, n) == 2 && sense_asc == 0x2c, "a cue sheet for a closed disc");
        recorder_close();

        /* The same as a test write. */
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_page(0x12, 0, 4, 8) == 0 && send_cue_sheet(cue, n) == 0, "a test write of a session at once");
        for (lba = -150; lba < 90; lba += 30)
                CHECK(write10(lba, 30) == 0, "test write at %d: %02x/%02x", lba, sense_asc, sense_ascq);
        CHECK(sync_cache() == 0 && disc_info() == 0 && (din[2] & 3) == 0 && file_size(CDR) == 0, "it wrote the disc");
        CHECK(set_write_page(1, 0, 4, 8) == 0 && track_info(0xff) == 0 && be32(&din[12]) == 0,
              "a cue sheet not used moves the start of a track at once to %d", (int)be32(&din[12]));
        recorder_close();
        CHECK(set_write_page(1, 0, 4, 8) == 0, "back to track at once");
}

/* Bits of a data sector as the disc has them, made here a bit at a time. */
static void scramble(uint8_t *s) {
        int reg = 1, i, j;
        for (i = 12; i < 2352; i++)
                for (j = 0; j < 8; j++) {
                        int out = reg & 1, in = (reg ^ (reg >> 1)) & 1;
                        s[i] ^= out << j;
                        reg = (reg >> 1) | (in << 14);
                }
}

/* A raw session as cdrecord -raw96r writes it: lead-in, a data track, one of audio, lead-out, each block with its
   sub-channels. Also with 16 bytes of P and Q. */
static void test_raw(int block_type) {
        int size = block_type == 1 ? 2368 : 2448, lba, ctl = 0;
        uint8_t b[2448];

        use_model(RECORDER);
        remove_disc(CDR);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_page(3, 0, 0, 0) == 2 && sense_asc == 0x26, "raw without sub-channels accepted");
        CHECK(set_write_page(3, 0, 0, block_type) == 0, "raw write refused: %d/%02x", sense_key, sense_asc);
        for (lba = -300; lba < 280; lba++) {
                uint8_t q[12] = {0};
                int track = lba < -150 ? 0 : lba < 60 ? 1 : lba < 250 ? 2 : 0xaa, i;

                memset(b, 0, sizeof(b));
                if (track == 1 && lba >= 0) {
                        memset(&b[1], 0xff, 10);
                        b[15] = 1;
                        fill_blocks(&b[16], lba, 1, 2048);
                } else if (track == 1) {
                        memset(&b[1], 0xff, 10);
                        b[15] = 1;
                } else if (track == 2)
                        fill_blocks(b, lba, 1, 2352);
                if (track == 1)
                        scramble(b);
                q[0] = track == 1 ? 0x41 : 0x01;
                q[1] = track;
                q[2] = lba < 0 || (lba >= 60 && lba < 210) ? 0 : 1;
                if (lba == 100) /* the catalogue number comes in some sectors in place of the position */
                        q[0] = 0x02, q[1] = 0x12, q[2] = 0x34;
                if (block_type == 1)
                        memcpy(&b[2352], q, 12);
                else
                        for (i = 0; i < 96; i++)
                                b[2352 + i] = ((q[i / 8] >> (7 - i % 8)) & 1) ? 0x40 : 0;
                if (write_blocks(lba, 1, size, b)) {
                        CHECK(0, "raw write at %d: %d/%02x/%02x", lba, sense_key, sense_asc, sense_ascq);
                        break;
                }
        }
        CHECK(write_blocks(290, 1, size, b) == 2 && sense_asc == 0x21, "a hole in a raw session");
        CHECK(sync_cache() == 0, "SYNCHRONIZE CACHE failed");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && din[6] == 2, "raw disc not closed: %02x", din[2]);
        CHECK(toc_start(1, &ctl) == 0 && ctl == 4 && toc_start(2, &ctl) == 210 && ctl == 0 && toc_start(0xaa, NULL) == 250,
              "TOC: %ld %ld, lead-out %ld", toc_start(1, NULL), toc_start(2, NULL), toc_start(0xaa, NULL));
        CHECK(data_is(0, 0) && data_is(59, 59) && raw_is(60, 60) && raw_is(210, 210) && raw_is(249, 249), "read back");
        recorder_close();
        remove_disc(CDR);
}

static int blank_disc(int type) {
        uint8_t cdb[12] = {0xa1, type};
        return cmd(cdb, NULL, 0);
}

static int session_track(int session) {
        uint8_t cdb[12] = {0x52, 2, 0, 0, 0, session, 0, 0, 36};
        return cmd(cdb, NULL, 0);
}

/* What everyone says of a disc with 100 sectors in its first session and 50 at 11500 in its second one. */
static void check_two_sessions(const char *what) {
        CHECK(disc_info() == 0 && din[4] == 2 && din[5] == 2 && din[6] == 2, "%s: %d sessions, tracks %d-%d in the last", what, din[4],
              din[5], din[6]);
        CHECK(toc_start(1, NULL) == 0 && toc_start(2, NULL) == 11500 && toc_start(0xaa, NULL) == 11550, "%s: TOC %ld %ld, lead-out %ld",
              what, toc_start(1, NULL), toc_start(2, NULL), toc_start(0xaa, NULL));
        CHECK(read_toc(1, 100) == 0 && din_len == 12 && din[2] == 1 && din[3] == 2 && din[6] == 2 && be32(&din[8]) == 11500,
              "%s: last session %d, track %d at %u", what, din[3], din[6], be32(&din[8]));
        /* Every session has its A0, A1 and A2. */
        CHECK(read_toc(2, 200) == 0 && din_len == 4 + 11 * 8 && din[4] == 1 && din[4 + 11 * 4] == 2 && din[4 + 11 * 4 + 3] == 0xa0 &&
                      din[4 + 11 * 4 + 8] == 2 && din[4 + 11 * 2 + 3] == 0xa2 && din[4 + 11 * 2 + 9] == 3 && din[4 + 11 * 2 + 10] == 25,
              "%s: raw TOC of %d bytes", what, din_len);
        CHECK(track_info(2) == 0 && din[3] == 2 && be32(&din[8]) == 11500 && be32(&din[24]) == 50, "%s: track 2 in session %d", what,
              din[3]);
        CHECK(session_track(2) == 0 && din[2] == 2 && session_track(1) == 0 && din[2] == 1 && session_track(3) == 2,
              "%s: tracks by session", what);
        CHECK(data_is(0, 0) && data_is(99, 99) && data_is(11500, 11500) && data_is(11549, 11549), "%s: read back", what);
        CHECK(read10(5000, 1) == 2, "%s: read between the sessions", what);
        CHECK(mode_sense10(0x2a, 0) == 0 && (din[find_page(0x2a) + 4] & 0x40), "%s: the drive does not say it reads sessions", what);
}

/* Two sessions of data, track at once, as cdrecord -multi and then without it. */
static void test_multisession(int media) {
        use_model(RECORDER);
        remove_disc(CDR);
        recorder_create_blank(CDR, media, 80);
        load(CDR);
        CHECK(set_write_page(1, 3, 4, 8) == 0 && write_blocks(0, 50, 2048, NULL) == 0 && write_blocks(50, 50, 2048, NULL) == 0 &&
                      close_track() == 0 && close_session() == 0,
              "session 1: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01 && din[4] == 2 && din[5] == 2 && din[6] == 2,
              "an open disc: %02x, %d sessions, tracks %d-%d", din[2], din[4], din[5], din[6]);
        CHECK(din[17] == 1 && din[18] == 33 && din[19] == 25, "next lead-in at %d:%d:%d", din[17], din[18], din[19]);
        CHECK(track_info(0xff) == 0 && din[2] == 2 && din[3] == 2 && be32(&din[8]) == 11500 && be32(&din[12]) == 11500,
              "next track %d of session %d at %u", din[2], din[3], be32(&din[12]));
        CHECK(read_toc(0, 100) == 0 && toc_start(0xaa, NULL) == 100 && data_is(99, 99), "session 1 can't be read");
        CHECK(file_size(CDR) == 100 * 2048 && file_size(CDR ".bin") < 0, "session 1 is not a plain ISO");
        recorder_close(); /* another day */
        load(CDR);
        CHECK(set_write_page(1, 0, 4, 8) == 0 && write_blocks(100, 1, 2048, NULL) == 2 && sense_asc == 0x21, "wrote in the lead-out");
        CHECK(write_blocks(11500, 50, 2048, NULL) == 0, "session 2: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x05, "session 2 under way: %02x", din[2]);
        CHECK(toc_start(0xaa, NULL) == 100, "session 2 is in the TOC before it is closed");
        CHECK(close_track() == 0 && close_session() == 0, "closing session 2 failed");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "closed disc: %02x", din[2]);
        check_two_sessions("burnt");
        CHECK(write_blocks(22950, 1, 2048, NULL) == 2, "wrote to a closed disc");
        CHECK(file_size(CDR) == 100 * 2048 && file_size(CDR ".bin") == 50 * 2352, "files: %ld %ld", file_size(CDR),
              file_size(CDR ".bin"));
        CHECK(sheet_has(CDR ".cue", "REM SESSION 02\n"), "a sheet without sessions");
        recorder_close();
        load(CDR);
        check_two_sessions("loaded again");
        CHECK(image_open((char *)CDR ".cue") == 0, "the sheet can't be read");
        settle();
        check_two_sessions("the sheet");
        image_close();

        load(CDR);
        if (media == CD_MEDIA_CDR)
                CHECK(blank_disc(6) == 2, "a CD-R was blanked");
        else {
                CHECK(blank_disc(6) == 0, "blanking the last session: %02x", sense_asc);
                CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01 && din[4] == 2 && toc_start(0xaa, NULL) == 100 && data_is(99, 99),
                      "without its last session: %02x, lead-out %ld", din[2], toc_start(0xaa, NULL));
                CHECK(track_info(0xff) == 0 && be32(&din[12]) == 11500 && read10(11500, 1) == 2 && file_size(CDR ".bin") <= 0,
                      "the last session is still there");
                CHECK(blank_disc(5) == 0 && disc_info() == 0 && (din[2] & 0x0f) == 0x05 && din[4] == 1, "session 1 opened: %02x", din[2]);
                CHECK(track_info(0xff) == 0 && be32(&din[12]) == 100 + 157, "goes on at %u", be32(&din[12]));
                CHECK(blank_disc(0) == 0 && disc_info() == 0 && (din[2] & 0x0f) == 0 && file_size(CDR) == 0, "blanked: %02x", din[2]);
        }
        recorder_close();
        remove_disc(CDR);
}

/* Sessions at once: audio, then data, and a third one that closes the disc. The times of the cue sheet are those of
   the disc in the second session; in the third one they count from the start of the session, as cdrecord has them
   (it learns where to write from the next writable address the drive gives after it). */
static void test_multisession_dao(void) {
        uint8_t cue[8 * 6];
        static const int first[] = {0, 11600, 18600};
        int s, n, ctl;

        use_model(RECORDER);
        remove_disc(ACD);
        remove(ABIN);
        recorder_create_blank(ACD, CD_MEDIA_CDR, 80);
        load(ACD);
        for (s = 0; s < 3; s++) {
                int c = s ? 0x41 : 0x01, form = s ? 0x10 : 0x00, size = s ? 2048 : 2352, at = first[s], lba, from = s == 2 ? 0 : at;
                CHECK(set_write_page(2, s < 2 ? 3 : 0, s ? 4 : 0, s ? 8 : 0) == 0, "session at once refused");
                CHECK(track_info(0xff) == 0 && be32(&din[12]) == (uint32_t)at, "session %d goes at %u", s + 1, be32(&din[12]));
                n = msf_entry(cue, c, 0, 0, s ? 0x14 : 0x01, from - 150);
                n += msf_entry(&cue[n], c, 1, 0, form, from - 150);
                n += msf_entry(&cue[n], c, 1, 1, form, from);
                n += msf_entry(&cue[n], c, 0xaa, 1, s ? 0x14 : 0x01, from + (s ? 100 : 200));
                CHECK(send_cue_sheet(cue, n) == 0, "cue sheet %d refused: %02x/%02x", s + 1, sense_asc, sense_ascq);
                CHECK(track_info(0xff) == 0 && be32(&din[8]) == (uint32_t)at && (int)be32(&din[12]) == at - 150,
                      "the pregap of session %d goes at %d", s + 1, (int)be32(&din[12]));
                for (lba = at - 150; lba < at + (s ? 100 : 200); lba += 25)
                        CHECK(write_blocks(lba, 25, size, NULL) == 0, "write at %d: %02x/%02x", lba, sense_asc, sense_ascq);
                CHECK(disc_info() == 0 && (din[2] & 0x0f) == (s < 2 ? 0x01 : 0x0e), "after session %d: %02x", s + 1, din[2]);
        }
        CHECK(din[4] == 3 && din[5] == 3 && din[6] == 3, "%d sessions, tracks %d-%d", din[4], din[5], din[6]);
        CHECK(toc_start(1, &ctl) == 0 && ctl == 0 && toc_start(2, &ctl) == 11600 && ctl == 4 && toc_start(3, NULL) == 18600 &&
                      toc_start(0xaa, NULL) == 18700,
              "TOC: %ld %ld %ld", toc_start(1, NULL), toc_start(2, NULL), toc_start(3, NULL));
        CHECK(raw_is(199, 199) && data_is(11600, 11600) && data_is(11699, 11699) && data_is(18699, 18699), "read back");
        recorder_close();
        remove(ACD RECORDER_STATE_SUFFIX);
        CHECK(image_open((char *)ACD) == 0, "the sheet can't be read");
        settle();
        CHECK(read_toc(1, 100) == 0 && din[3] == 3 && din[6] == 3 && be32(&din[8]) == 18600 && raw_is(0, 0) && data_is(18600, 18600),
              "the sheet reads otherwise");
        image_close();
        remove(ABIN);
        remove_disc(ACD);
}

/* State files as they were before a disc could hold more than one data track, and files that are not of the disc. */
static void test_old_discs(void) {
        FILE *f;
        static uint8_t buf[2048 * 30];

        use_model(RECORDER);
        remove_disc(CDR);
        fill(buf, 0, 30);
        f = fopen(CDR, "wb");
        fwrite(buf, sizeof(buf), 1, f);
        fclose(f);
        f = fopen(CDR RECORDER_STATE_SUFFIX, "w");
        fprintf(f, "metapc-recordable-disc 1\nmedia cd-rw\ncapacity 359850\ndisc complete\ntrack closed\nwritten 30\nreserved 0\n");
        fclose(f);
        load(CDR);
        CHECK(disc_info() == 0 && din[2] == 0x1e && toc_start(0xaa, NULL) == 30 && read10(29, 1) == 0, "an old complete disc: %02x",
              din[2]);
        recorder_close();
        f = fopen(CDR RECORDER_STATE_SUFFIX, "w");
        fprintf(f, "metapc-recordable-disc 1\nmedia cd-r\ncapacity 359850\ndisc appendable\ntrack open\nwritten 10\nreserved 0\n");
        fclose(f);
        load(CDR);
        CHECK(track_info(0xff) == 0 && din[2] == 1 && be32(&din[12]) == 30, "an old open track: track %d nwa %u", din[2],
              be32(&din[12]));
        CHECK(set_write_page(1, 0, 4, 8) == 0 && write10(30, 5) == 0 && close_track() == 0 && close_session() == 0,
              "an old disc can't be finished");
        recorder_close();
        /* And what is written of a disc like those is as it was. */
        {
                char got[512];
                size_t n;
                f = fopen(CDR RECORDER_STATE_SUFFIX, "r");
                n = f ? fread(got, 1, sizeof(got) - 1, f) : 0;
                got[n] = 0;
                if (f)
                        fclose(f);
                CHECK(!strcmp(got, "metapc-recordable-disc 1\nmedia cd-r\ncapacity 359850\ndisc complete\ntrack closed\n"
                                   "written 35\nreserved 0\n"),
                      "state of a plain disc:\n%s", got);
        }
        remove_disc(CDR);

        f = fopen(ABIN, "wb");
        fwrite(buf, 100, 1, f);
        fclose(f);
        remove_disc(ACD);
        CHECK(recorder_create_blank(ACD, CD_MEDIA_CDR, 80) != 0 && file_size(ABIN) == 100, "a blank took a BIN file that is not its own");
        remove(ABIN);
        f = fopen(ACD, "wb");
        fwrite("REM\n", 4, 1, f);
        fclose(f);
        CHECK(recorder_make_rewritable(ACD) != 0 && file_size(ACD) == 4, "a CUE sheet made a CD-RW");
        remove_disc(ACD);
        CHECK(recorder_create_blank(ACD, CD_MEDIA_DVDR, 0) != 0, "a DVD in a CUE sheet");
}

/* ---------------------------------------------------------------- DVD recorder */

static const char *DVD_RECORDER = "PCemDVDRW (DVD-RW recorder)";
static const char *DL_RECORDER = "PCemDVDRWDL (DVD-RW recorder, dual layer)";
#define DVD "cdrec-test-dvd.iso"

static int profile(void) {
        get_config(0, 0);
        return (din[6] << 8) | din[7];
}

static int read_format_capacities(void) {
        uint8_t cdb[12] = {0x23, 0, 0, 0, 0, 0, 0, 0, 252};
        return cmd(cdb, NULL, 0);
}

/* The format descriptor of that type in the last READ FORMAT CAPACITIES reply: its blocks, or -1. */
static long format_blocks(int type) {
        int pos;
        for (pos = 12; pos + 8 <= 4 + din[3] && pos + 8 <= din_len; pos += 8)
                if ((din[pos + 4] >> 2) == type)
                        return (long)be32(&din[pos]);
        return -1;
}

/* FORMAT UNIT as growisofs sends it: IMMED, one descriptor. */
static int format_unit(int type, uint32_t blocks, int last_byte) {
        uint8_t cdb[12] = {0x04, 0x11};
        uint8_t list[12] = {0, 0x02, 0, 8, blocks >> 24, blocks >> 16, blocks >> 8, blocks, type << 2, 0, 0, last_byte};
        return cmd(cdb, list, sizeof(list));
}

static int read_dvd_structure(int format) {
        uint8_t cdb[12] = {0xad, 0, 0, 0, 0, 0, 0, format, 0x08, 0x04};
        return cmd(cdb, NULL, 0);
}

static int close_function(int function) {
        uint8_t cdb[12] = {0x5b, 0x01, function, 0, 0, function == 1 ? 1 : 0};
        return cmd(cdb, NULL, 0);
}

static uint32_t read_capacity(void) {
        uint8_t cdb[12] = {0x25};
        return cmd(cdb, NULL, 0) ? 0xffffffff : be32(din);
}

/* Page 05 as growisofs sets it for a DVD-R: write type (0 incremental, 2 disc at once), BUFE, link size 16,
   multisession, fixed packets of 16, track mode 5, data block type 8. */
static int set_dvd_minus_write_params(int write_type, int test) {
        uint8_t buf[8 + 2 + 0x32];
        uint8_t cdb[12] = {0x55, 0x10, 0, 0, 0, 0, 0, 0, sizeof(buf)};
        uint8_t *p = &buf[8];

        memset(buf, 0, sizeof(buf));
        p[0] = 0x05;
        p[1] = 0x32;
        p[2] = 0x40 | 0x20 | (test ? 0x10 : 0) | write_type;
        p[3] = 0xc0 | 0x20 | 5;
        p[4] = 8;
        p[5] = 0x10;
        p[13] = 0x10;
        return cmd(cdb, buf, sizeof(buf));
}

/* A DVD+R as growisofs burns it: written from LBA 0, track closed, disc finalized (-dvd-compat). */
static void test_dvd_plus_r(void) {
        uint8_t cdb[12];
        int p;

        use_model(DVD_RECORDER);
        CHECK(!recorder_create_blank(DVD, CD_MEDIA_DVDPR, 0), "can't create a blank DVD+R");
        state_has(DVD, "media dvd+r");
        state_has(DVD, "capacity 2295104");
        load(DVD);

        CHECK(profile() == 0x001b, "DVD+R profile %04x", profile());
        CHECK(feature_current(0x002b) == 1, "DVD+R feature not current");
        CHECK(feature_current(0x002a) == 0, "DVD+RW feature current on a DVD+R");
        CHECK(feature_current(0x002d) == 0, "CD Track at Once current on a DVD");
        CHECK(feature_current(0x0021) == 0, "Incremental Streaming current on a DVD+R");
        CHECK(feature_current(0x0107) == 1, "no Real Time Streaming");
        CHECK(feature_current(0x001f) == 0, "a blank DVD+R is DVD readable");
        {
                int pos = 8, n = 0;
                while (pos + 4 <= din_len && ((din[pos] << 8) | din[pos + 1]) != 0)
                        pos += 4 + din[pos + 3];
                if (pos + 4 <= din_len)
                        n = din[pos + 3] / 4;
                CHECK(n == 9, "%d profiles", n);
        }
        CHECK(mode_sense10(0x2a, 0) == 0 && (p = find_page(0x2a)) >= 0, "no capabilities page");
        if (p >= 0) {
                CHECK((din[p + 2] & 0x18) == 0x18 && (din[p + 3] & 0x10), "page 2A DVD bits %02x %02x", din[p + 2], din[p + 3]);
                CHECK(((din[p + 18] << 8) | din[p + 19]) == 16 * 1385, "max DVD write speed %d", (din[p + 18] << 8) | din[p + 19]);
        }

        CHECK(disc_info() == 0 && (din[2] & 0x13) == 0, "blank DVD+R: %02x", din[2]);
        CHECK(be32(&din[20]) == 2295104, "last possible lead-out %u", be32(&din[20]));
        CHECK(track_info(1) == 0 && (din[7] & 1) && be32(&din[12]) == 0 && be32(&din[16]) == 2295104,
              "blank DVD+R track: nwa %u free %u", be32(&din[12]), be32(&din[16]));
        CHECK((din[6] & 0x0f) == 0x0f || (din[6] & 0x0f) == 1, "data mode %x", din[6] & 0x0f);
        CHECK(read_dvd_structure(0) == 0 && din[4] == 0xa1 && (din[6] & 0x06) == 0x02, "physical format: %02x %02x", din[4],
              din[6]);
        CHECK(be32(&din[12]) == 0x30000 + 2295104 - 1, "end of the data zone %x", be32(&din[12]));
        CHECK(read_toc(4, 28) == 2 && sense_key == 5, "a DVD has an ATIP");
        CHECK(read_format_capacities() == 0 && din[3] == 8 && (din[8] & 3) == 1 && be32(&din[4]) == 2295104,
              "format capacities of a blank DVD+R: len %d type %d blocks %u", din[3], din[8] & 3, be32(&din[4]));

        /* Write speeds. */
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0xac;
        cdb[9] = 1;
        cdb[10] = 3;
        CHECK(cmd(cdb, NULL, 0) == 0 && din_len == 24, "GET PERFORMANCE of one write speed: %d bytes", din_len);
        CHECK(be32(din) == 4 + 4 * 16 && be32(&din[8 + 12]) == 16 * 1385 && be32(&din[8 + 4]) == 2295104 - 1,
              "write speeds: length %u, first %u, end %u", be32(din), be32(&din[8 + 12]), be32(&din[8 + 4]));
        cdb[9] = 4;
        CHECK(cmd(cdb, NULL, 0) == 0 && din_len == 8 + 64 && be32(&din[8 + 48 + 12]) == 2 * 1385, "all write speeds: %d bytes",
              din_len);
        {
                uint8_t sel[28];
                uint8_t ss[12] = {0xb6, 0, 0, 0, 0, 0, 0, 0, 0, 0, 28};
                memset(sel, 0, sizeof(sel));
                sel[8] = 0x00, sel[9] = 0x23, sel[10] = 0x05, sel[11] = 0x3f;
                sel[12] = 0, sel[13] = 0, sel[14] = 0x56, sel[15] = 0x90;
                sel[18] = 0x03, sel[19] = 0xe8;
                sel[20] = 0, sel[21] = 0, (sel[22] = (4 * 1385) >> 8), sel[23] = (4 * 1385) & 0xff;
                sel[26] = 0x03, sel[27] = 0xe8;
                CHECK(cmd(ss, sel, sizeof(sel)) == 0, "SET STREAMING failed");
        }
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0xac;
        cdb[1] = 0x04;
        cdb[9] = 1;
        CHECK(cmd(cdb, NULL, 0) == 0 && be32(&din[12]) == 4 * 1385 && (din[4] & 2), "current write performance %u",
              be32(&din[12]));
        CHECK(mode_sense10(0x2a, 0) == 0 && (p = find_page(0x2a)) >= 0 && ((din[p + 20] << 8) | din[p + 21]) == 4 * 1385,
              "page 2A current write speed after SET STREAMING");

        /* growisofs: writes in 32 KB blocks from 0, closes the track, finalizes. */
        CHECK(write10(0, 16) == 0 && write10(16, 32) == 0 && write12(48, 16) == 0, "writing the DVD+R failed");
        CHECK(write10(100, 16) == 2 && sense_asc == 0x21, "a DVD+R took a write past its NWA");
        CHECK(sync_cache() == 0 && close_function(1) == 0, "closing the DVD+R track failed");
        CHECK(track_info(0xff) == 0 && din[2] == 2 && be32(&din[8]) == 64, "next DVD+R track %d at %u", din[2], be32(&din[8]));
        CHECK(close_function(6) == 0, "finalizing the DVD+R failed");
        state_has(DVD, "disc complete");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "finalized DVD+R: %02x", din[2]);
        CHECK(profile() == 0x001b && feature_current(0x002b) == 1 && feature_current(0x001f) == 1 &&
                      feature_current(0x0010) == 1,
              "features of a finalized DVD+R");
        CHECK(read_toc(0, 100) == 0 && be32(&din[16]) == 64, "TOC lead-out %u", be32(&din[16]));
        CHECK(read_capacity() == 63, "READ CAPACITY %u", read_capacity());
        CHECK(read_dvd_structure(0) == 0 && be32(&din[12]) == 0x30000 + 63, "end of the data zone %x", be32(&din[12]));
        CHECK(file_size(DVD) == 64 * 2048 && file_matches(DVD, 64), "DVD+R image: %ld bytes", file_size(DVD));
        CHECK(format_unit(0x26, 2295104, 0) == 2 && sense_asc == 0x30, "a DVD+R was formatted");
        recorder_close();
}

/* A DVD+RW: formatted (growisofs: READ FORMAT CAPACITIES, FORMAT UNIT 26h), then written anywhere. */
static void test_dvd_plus_rw(void) {
        static uint8_t zero[16 * 2048];
        uint8_t cdb[12];

        use_model(DVD_RECORDER);
        CHECK(!recorder_create_blank(DVD, CD_MEDIA_DVDPRW, 0), "can't create a blank DVD+RW");
        load(DVD);
        CHECK(profile() == 0x001a && feature_current(0x002a) == 1 && feature_current(0x0023) == 1, "DVD+RW profile %04x",
              profile());
        CHECK(feature_current(0x0020) == 0, "a blank DVD+RW is random writable");
        CHECK(disc_info() == 0 && (din[2] & 0x13) == 0x10 && (din[7] & 3) == 0, "blank DVD+RW: %02x %02x", din[2], din[7]);
        CHECK(read_format_capacities() == 0 && din[3] == 16 && (din[8] & 3) == 1 && format_blocks(0x26) == 2295104,
              "format capacities of a blank DVD+RW: len %d type %d 26h %ld", din[3], din[8] & 3, format_blocks(0x26));
        CHECK(write10(0, 16) == 2 && sense_asc == 0x30 && sense_ascq == 0x10, "an unformatted DVD+RW took a write: %02x/%02x",
              sense_asc, sense_ascq);

        CHECK(format_unit(0x26, 2295104, 0) == 0, "FORMAT UNIT failed: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        state_has(DVD, "formatted 1");
        CHECK(disc_info() == 0 && (din[2] & 0x1f) == 0x1e && (din[7] & 3) == 3, "formatted DVD+RW: %02x %02x", din[2], din[7]);
        CHECK(read_format_capacities() == 0 && (din[8] & 3) == 2 && be32(&din[4]) == 2295104, "formatted DVD+RW capacity");
        CHECK(profile() == 0x001a && feature_current(0x0020) == 1 && feature_current(0x0010) == 1, "formatted DVD+RW features");
        CHECK(read_capacity() == 2295104 - 1, "DVD+RW READ CAPACITY %u", read_capacity());
        CHECK(track_info(1) == 0 && be32(&din[24]) == 2295104 && (din[6] & 0x10) && be32(&din[20]) == 16,
              "DVD+RW track: size %u", be32(&din[24]));

        /* Written anywhere, in place. */
        CHECK(write10(1000, 16) == 0 && write10(0, 32) == 0 && write10(16, 16) == 0, "writing the DVD+RW failed");
        CHECK(write10(2295104 - 8, 16) == 2 && sense_asc == 0x21, "wrote past the end of the DVD+RW");
        CHECK(file_size(DVD) == 1016 * 2048 && file_matches(DVD, 32), "DVD+RW image: %ld bytes", file_size(DVD));
        memset(cdb, 0, sizeof(cdb));
        cdb[0] = 0x28;
        cdb[2] = 0x00, cdb[3] = 0x00, cdb[4] = 0x01, cdb[5] = 0xf4; /* 500: never written */
        cdb[8] = 16;
        CHECK(cmd(cdb, NULL, 0) == 0 && din_len == 16 * 2048 && !memcmp(din, zero, sizeof(zero)), "reading unwritten sectors");
        cdb[2] = 0x00, cdb[3] = 0x23, cdb[4] = 0x05, cdb[5] = 0x30; /* the last sectors of the disc */
        CHECK(cmd(cdb, NULL, 0) == 0 && din_len == 16 * 2048, "reading the end of the DVD+RW");

        /* growisofs' end: flush, stop de-icing, close the session. Nothing changes. */
        CHECK(sync_cache() == 0, "SYNCHRONIZE CACHE failed");
        state_has(DVD, "written 1016"); /* the state file is up to date with the disc still in the drive */
        CHECK(close_function(0) == 0 && close_function(2) == 0, "closing the DVD+RW failed");
        recorder_close();
        load(DVD);
        CHECK(read_capacity() == 2295104 - 1 && profile() == 0x001a && feature_current(0x0020) == 1,
              "reloaded DVD+RW is not formatted");
        CHECK(format_unit(0x26, 2295104, 1) == 0 && file_size(DVD) == 1016 * 2048 && file_matches(DVD, 32),
              "restarting the format lost data");
        {
                uint8_t blank[12] = {0xa1, 1};
                CHECK(cmd(blank, NULL, 0) == 2 && sense_asc == 0x30, "a DVD+RW was blanked");
        }
        CHECK(format_unit(0x15, 2295104, 0) == 2 && sense_asc == 0x26, "a DVD+RW took a DVD-RW format");
        recorder_close();
}

/* A DVD-R written incrementally, as growisofs does by default. */
static void test_dvd_minus_r(void) {
        use_model(DVD_RECORDER);
        recorder_create_blank(DVD, CD_MEDIA_DVDR, 0);
        load(DVD);
        CHECK(profile() == 0x0011, "DVD-R profile %04x", profile());
        CHECK(feature_current(0x0021) == 1 && feature_current(0x002f) == 1, "DVD-R write features not current");
        CHECK(get_config(2, 0x0021) == 0 && din[8 + 4 + 4] == 16, "DVD-R link size %d", din[8 + 4 + 4]);
        CHECK(track_info(1) == 0 && !(din[6] & 0x10) && ((din[6] & 0x0f) == 1 || (din[6] & 0x0f) == 0x0f),
              "blank DVD-R track: %02x", din[6]);
        CHECK(read_dvd_structure(0) == 0 && din[4] == 0x21, "DVD-R book type %02x", din[4]);
        CHECK(set_dvd_minus_write_params(0, 0) == 0, "growisofs' page 05 refused: %d/%02x", sense_key, sense_asc);
        CHECK(disc_info() == 0 && din[2] == 0 && be32(&din[20]) == 2298496, "blank DVD-R: %02x, %u", din[2], be32(&din[20]));
        CHECK(write10(0, 32) == 0 && sync_cache() == 0 && close_function(1) == 0 && close_function(2) == 0,
              "burning the DVD-R failed");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01, "a DVD-R whose page 05 allows another session, closed: %02x",
              din[2]);
        CHECK(file_size(DVD) == 32 * 2048 && file_matches(DVD, 32), "DVD-R image: %ld bytes", file_size(DVD));
        recorder_close();

        /* Test write: nothing reaches the disc. */
        recorder_create_blank(DVD, CD_MEDIA_DVDR, 0);
        load(DVD);
        CHECK(set_dvd_minus_write_params(0, 1) == 0 && write10(0, 16) == 0 && close_function(1) == 0, "DVD-R test write failed");
        CHECK(file_size(DVD) == 0 && disc_info() == 0 && din[2] == 0, "a DVD-R test write wrote");
        recorder_close();
}

/* A DVD-R disc at once: a reserved track the size of the data, closed by the drive once full. */
static void test_dvd_minus_r_dao(void) {
        uint8_t reserve[12] = {0x53, 0, 0, 0, 0, 0, 0, 0, 48};

        use_model(DVD_RECORDER);
        recorder_create_blank(DVD, CD_MEDIA_DVDR, 0);
        load(DVD);
        CHECK(set_dvd_minus_write_params(2, 0) == 0, "disc at once refused: %d/%02x", sense_key, sense_asc);
        CHECK(cmd(reserve, NULL, 0) == 0, "RESERVE TRACK failed");
        CHECK(write10(0, 32) == 0 && sync_cache() == 0, "first part of the DAO burn failed");
        CHECK(disc_info() == 0 && (din[2] & 3) == 1, "half burnt DAO disc: %02x", din[2]);
        CHECK(write10(32, 16) == 0 && sync_cache() == 0, "last part of the DAO burn failed");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "DAO disc not closed by the drive: %02x", din[2]);
        CHECK(file_size(DVD) == 48 * 2048 && file_matches(DVD, 48), "DAO image: %ld bytes", file_size(DVD));
        recorder_close();

        /* A CD has no session at once without a cue sheet. */
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(set_write_params(2, 0, 8) == 0, "a DVD recorder refused write type 2");
        CHECK(write10(0, 1) == 2 && sense_asc == 0x2c, "a CD took a session at once write: %02x", sense_asc);
        CHECK(set_write_params(1, 0, 8) == 0, "back to track at once");
        recorder_close();
}

/* A DVD-RW: sequential, blanked, formatted to restricted overwrite (and back). */
static void test_dvd_rw(void) {
        uint8_t blank[12] = {0xa1, 1};

        use_model(DVD_RECORDER);
        recorder_create_blank(DVD, CD_MEDIA_DVDRW, 0);
        load(DVD);
        CHECK(profile() == 0x0014 && feature_current(0x0021) == 1 && feature_current(0x002f) == 1 &&
                      feature_current(0x0023) == 1,
              "DVD-RW sequential profile %04x", profile());
        CHECK(read_format_capacities() == 0 && format_blocks(0x00) == 2298496 && format_blocks(0x15) == 2298496 &&
                      format_blocks(0x13) == -1,
              "DVD-RW formats");
        CHECK(read_dvd_structure(0) == 0 && din[4] == 0x31 && (din[6] & 0x04), "DVD-RW physical format %02x", din[4]);
        CHECK(write10(0, 16) == 0 && close_session() == 0, "burning the DVD-RW failed");
        CHECK(disc_info() == 0 && din[2] == 0x1e, "closed DVD-RW: %02x", din[2]);
        CHECK(get_config(0, 0) == 0 && feature_current(0x0021) == 1, "a closed DVD-RW can be written once blanked");
        CHECK(cmd(blank, NULL, 0) == 0 && file_size(DVD) == 0 && disc_info() == 0 && din[2] == 0x10, "blanking the DVD-RW");

        /* Restricted overwrite. */
        CHECK(format_unit(0x15, 2298496, 16) == 0, "quick format of the DVD-RW failed: %02x", sense_asc);
        CHECK(profile() == 0x0013 && feature_current(0x0026) == 1 && feature_current(0x0020) == 1 &&
                      feature_current(0x0021) == 0,
              "restricted overwrite features, profile %04x", profile());
        CHECK(track_info(1) == 0 && (din[6] & 0x10) && be32(&din[20]) == 16, "restricted overwrite track: fixed packets");
        CHECK(write10(100, 16) == 0 && write10(0, 16) == 0, "writing a restricted overwrite DVD-RW failed");
        CHECK(read_format_capacities() == 0 && (din[8] & 3) == 2 && format_blocks(0x13) == 2298496, "quick grow not offered");
        CHECK(format_unit(0x13, 2298496, 16) == 0 && file_size(DVD) == 116 * 2048, "quick grow failed or lost data");
        CHECK(close_session() == 0, "closing a restricted overwrite DVD-RW failed");
        recorder_close();
        load(DVD);
        CHECK(profile() == 0x0013 && read_capacity() == 2298496 - 1, "reloaded DVD-RW not in restricted overwrite");
        CHECK(cmd(blank, NULL, 0) == 0 && profile() == 0x0014 && file_size(DVD) == 0, "blanking back to sequential");
        recorder_close();
}

/* A CD recorder takes no recordable DVD. */
static void test_dvd_in_cd_recorder(void) {
        use_model(RECORDER);
        recorder_create_blank(DVD, CD_MEDIA_DVDPR, 0);
        load(DVD);
        CHECK(profile() == 0, "a CD recorder has a profile %04x for a DVD+R", profile());
        CHECK(write10(0, 16) == 2 && sense_asc == 0x30 && sense_ascq == 0, "a CD recorder wrote a DVD: %02x/%02x", sense_asc,
              sense_ascq);
        CHECK(format_unit(0x26, 2295104, 0) == 2 && sense_asc == 0x30, "a CD recorder formatted a DVD");
        CHECK(file_size(DVD) == 0, "the DVD was written");
        recorder_close();
}

/* A DVD recorder burns CDs as the CD recorder does. */
static void test_cd_in_dvd_recorder(void) {
        int p;

        use_model(DVD_RECORDER);
        recorder_create_blank(CDR, CD_MEDIA_CDR, 80);
        load(CDR);
        CHECK(profile() == 0x0009 && feature_current(0x002d) == 1 && feature_current(0x002f) == 0, "CD-R in a DVD recorder");
        CHECK(mode_sense10(0x2a, 0) == 0 && (p = find_page(0x2a)) >= 0 && ((din[p + 18] << 8) | din[p + 19]) == 48 * 176,
              "max CD write speed");
        CHECK(read_toc(4, 28) == 0, "no ATIP for a CD-R");
        CHECK(write10(0, 20) == 0 && close_track() == 0 && close_session() == 0, "burning a CD-R in a DVD recorder failed");
        CHECK(file_size(CDR) == 20 * 2048 && file_matches(CDR, 20), "CD-R image: %ld bytes", file_size(CDR));
        recorder_close();
}

/* Paced DVD writes: 1x is about 9 times a CD's 1x. */
static void test_dvd_pacing(void) {
        use_model(DVD_RECORDER);
        recorder_create_blank(DVD, CD_MEDIA_DVDPR, 0);
        load(DVD);
        cd_write_pacing = 1;
        /* 1440 sectors at 16x: 1440 * 12 ms / (16 * 9) = 120 ms. */
        {
                int i, waits = 0;
                for (i = 0; i < 6; i++) {
                        CHECK(write10(i * 240, 240) == 0, "paced DVD write failed");
                        waits += timer_waits;
                }
                CHECK(waits >= 114 && waits <= 126, "paced DVD writes waited %d ms", waits);
        }
        cd_write_pacing = 0;
        recorder_close();
}

/* GET EVENT STATUS NOTIFICATION, polled (as growisofs does until no event is left): new media once after a disc
   goes in, then no change. */
static void test_media_events(void) {
        uint8_t gesn[12] = {0x4a, 0x01, 0, 0, 0x10, 0, 0, 0, 8};

        use_model(DVD_RECORDER);
        recorder_create_blank(DVD, CD_MEDIA_DVDPR, 0);
        CHECK(!recorder_open(DVD), "can't open the disc");
        CHECK(cmd(gesn, NULL, 0) == 0 && (din[2] & 7) == 4 && din[4] == 2 && din[5] == 2, "first poll: event %d status %d",
              din[4], din[5]);
        CHECK(cmd(gesn, NULL, 0) == 0 && din[4] == 0 && din[5] == 2, "second poll: event %d status %d", din[4], din[5]);
        CHECK(cmd(gesn, NULL, 0) == 0 && din[4] == 0, "third poll: event %d", din[4]);
        recorder_close();
}

/* Do the 16 sectors at lba read back as write10() writes them? */
static int written_there(uint32_t lba) {
        static uint8_t want[16 * 2048];
        fill(want, lba, 16);
        return read10(lba, 16) == 0 && din_len == sizeof(want) && !memcmp(din, want, sizeof(want));
}

/* The image sparse, as other systems make it by themselves: only what is written takes room on the host's disk. */
static void make_sparse(const char *path) {
#ifdef _WIN32
        HANDLE h = CreateFileA(path, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);
        DWORD got;

        DeviceIoControl(h, FSCTL_SET_SPARSE, NULL, 0, NULL, 0, &got, NULL);
        CloseHandle(h);
#endif
}

/* The size of the image in sectors, past 2 GB too. */
static long dvd_sectors(const char *path) {
        FILE *f = fopen(path, "rb");
        long sectors;

        if (!f)
                return -1;
#ifdef _WIN32
        _fseeki64(f, 0, SEEK_END);
        sectors = (long)(_ftelli64(f) / 2048);
#else
        fseeko(f, 0, SEEK_END);
        sectors = (long)(ftello(f) / 2048);
#endif
        fclose(f);
        return sectors;
}

/* A new blank DVD in the DVD recorder, or in the one of dual layer discs. */
static void load_blank_dvd(int media) {
        use_model(CD_MEDIA_IS_DL(media) ? DL_RECORDER : DVD_RECORDER);
        CHECK(!recorder_create_blank(DVD, media, 0), "can't create a blank %s", recorder_media_name(media));
        make_sparse(DVD);
        load(DVD);
}

/* The page 05 of a DVD-R that allows no session after this one. */
static int set_dvd_minus_last_session(void) {
        uint8_t buf[8 + 2 + 0x32];
        uint8_t cdb[12] = {0x55, 0x10, 0, 0, 0, 0, 0, 0, sizeof(buf)};
        int p;

        mode_sense10(5, 0);
        p = find_page(5);
        memset(buf, 0, 8);
        memcpy(&buf[8], &din[p], 2 + 0x32);
        buf[8 + 3] &= 0x3f;
        return cmd(cdb, buf, sizeof(buf));
}

/* Burns count sectors, in 16s, where the next track starts, as growisofs does. Returns that address. */
static uint32_t burn_session(int count, int close) {
        uint32_t start;
        int i;

        CHECK(track_info(0xff) == 0 && (din[7] & 1), "no next writable address");
        start = be32(&din[12]);
        for (i = 0; i < count; i += 16)
                CHECK(write10(start + i, 16) == 0, "writing at %u failed: %d/%02x/%02x", start + i, sense_key, sense_asc,
                      sense_ascq);
        CHECK(sync_cache() == 0 && close_function(1) == 0 && close_function(close) == 0, "closing the session failed: %d/%02x/%02x",
              sense_key, sense_asc, sense_ascq);
        return start;
}

static uint32_t toc_at(int track) { return (uint32_t)toc_start(track, NULL); }

/* The sheet next to a DVD of several sessions, as a drive that is no recorder reads it. */
static void check_dvd_sheet(uint32_t second, uint32_t end) {
        recorder_close();
        CHECK(!image_open(DVD RECORDER_SHEET_SUFFIX), "can't open the sheet");
        settle();
        CHECK(read_toc(1, 12) == 0 && din[3] == 2 && din[6] == 2 && be32(&din[8]) == second,
              "sheet: session %d, track %d at %u", din[3], din[6], be32(&din[8]));
        CHECK(read_toc(0, 100) == 0 && toc_at(1) == 0 && toc_at(2) == second && toc_at(0xaa) == end,
              "sheet: TOC %u %u %u", toc_at(1), toc_at(2), toc_at(0xaa));
        CHECK(written_there(0) && written_there(second), "the sheet reads other data");
        image_close();
}

/* Two sessions and then the last one on a sequential DVD: the disc stays appendable, each session starts past the gap
   its media leaves, and the image is one flat file with all of them. */
static void test_dvd_multisession(int media, uint32_t gap_end) {
        int plus = media == CD_MEDIA_DVDPR, n;
        uint32_t second, third;
        uint8_t cdb[12] = {0x25};

        load_blank_dvd(media);
        if (!plus)
                CHECK(set_dvd_minus_write_params(0, 0) == 0, "page 05 refused");
        CHECK(burn_session(64, 2) == 0, "the first session does not start at 0");

        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01, "after a session: status %02x", din[2]);
        CHECK(din[4] == 2 && din[5] == 2 && din[6] == 2, "after a session: %d sessions, tracks %d to %d in the last", din[4],
              din[5], din[6]);
        CHECK(be32(&din[20]) == recorder_capacity(media, 0), "last possible lead-out %u", be32(&din[20]));
        CHECK(track_info(0xff) == 0 && din[2] == 2 && din[3] == 2 && be32(&din[8]) == gap_end && (din[6] & 0x40),
              "the next track: %d, session %d, at %u", din[2], din[3], be32(&din[8]));
        CHECK(be32(&din[16]) == recorder_capacity(media, 0) - gap_end, "free %u", be32(&din[16]));
        CHECK(track_info(1) == 0 && din[3] == 1 && be32(&din[8]) == 0 && be32(&din[24]) == 64, "track 1: %u sectors",
              be32(&din[24]));
        CHECK(read_toc(0, 100) == 0 && din_len == 20 && be32(&din[16]) == 64, "TOC with a session: %d bytes, lead-out %u",
              din_len, be32(&din[16]));
        CHECK(dvd_sectors(DVD) == 64 && file_size(DVD RECORDER_SHEET_SUFFIX) == -1, "one session is not a plain ISO");
        CHECK(feature_current_now(plus ? 0x002b : 0x002f) == 1 && feature_current_now(0x0010) == 1, "features between sessions");
        CHECK(write10(64, 16) == 2 && sense_asc == 0x21, "a write went to the gap between the sessions");

        /* The disc is taken out, and the second session is burnt later. */
        recorder_close();
        load(DVD);
        second = burn_session(32, 2);
        CHECK(second == gap_end, "the second session starts at %u", second);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01 && din[4] == 3 && din[5] == 3, "after two sessions: %02x, %d, %d",
              din[2], din[4], din[5]);
        CHECK(cmd(cdb, NULL, 0) == 0 && be32(din) == second + 31, "READ CAPACITY %u", be32(din));
        CHECK(track_info(2) == 0 && din[3] == 2 && be32(&din[8]) == second && be32(&din[24]) == 32, "track 2: %u sectors at %u",
              be32(&din[24]), be32(&din[8]));
        CHECK(read_toc(0, 100) == 0 && din_len == 4 + 3 * 8 && din[2] == 1 && din[3] == 2 && toc_at(1) == 0 &&
                      toc_at(2) == second && toc_at(0xaa) == second + 32,
              "TOC: tracks %d to %d at %u %u, lead-out %u", din[2], din[3], toc_at(1), toc_at(2), toc_at(0xaa));
        CHECK(read_toc(1, 12) == 0 && din[2] == 1 && din[3] == 2 && din[6] == 2 && be32(&din[8]) == second,
              "last session %d, its first track %d at %u", din[3], din[6], be32(&din[8]));
        CHECK(read_toc(2, 200) == 0 && din[2] == 1 && din[3] == 2, "raw TOC: sessions %d to %d", din[2], din[3]);
        for (n = 4; n + 11 <= din_len; n += 11) {
                uint32_t at = din[n + 8] * 4500 + din[n + 9] * 75 + din[n + 10] - 150;

                if (din[n + 3] == 0xa2)
                        CHECK(at == (din[n] == 1 ? 64 : second + 32), "raw TOC: lead-out of session %d at %u", din[n], at);
                if (din[n + 3] < 0xa0)
                        CHECK(din[n] == din[n + 3] && at == (din[n] == 1 ? 0 : second), "raw TOC: track %d of session %d at %u",
                              din[n + 3], din[n], at);
        }
        CHECK(din_len == 4 + 8 * 11, "raw TOC: %d bytes", din_len);
        CHECK(written_there(0) && written_there(48) && written_there(second) && written_there(second + 16),
              "the sessions read back wrong");
        CHECK(read10(1000, 1) == 0 && din_len == 2048 && !din[0] && !din[2047], "the gap between the sessions is not readable");
        CHECK(dvd_sectors(DVD) == (long)second + 32, "the image has %ld sectors", dvd_sectors(DVD));

        check_dvd_sheet(second, second + 32);

        /* The last session finalizes the disc. */
        load(DVD);
        if (!plus)
                CHECK(set_dvd_minus_last_session() == 0, "page 05 refused");
        third = burn_session(16, plus ? 6 : 2);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && din[4] == 3 && din[5] == 3 && din[6] == 3,
              "finalized: %02x, session %d, tracks %d to %d", din[2], din[4], din[5], din[6]);
        CHECK(third > second && read_toc(1, 12) == 0 && be32(&din[8]) == third, "the last session is at %u", be32(&din[8]));
        /* A DVD+R lists every session as a track; a DVD-R, two: the last session, and all that is before it. */
        CHECK(read_toc(0, 100) == 0 && din[3] == (plus ? 3 : 2) && toc_at(din[3]) == third && toc_at(0xaa) == third + 16,
              "TOC of three sessions: %d tracks, the last at %u", din[3], toc_at(din[3]));
        CHECK(write10(third + 16, 16) == 2 && sense_asc == 0x21, "a finalized disc took a write");
        CHECK(written_there(0) && written_there(second) && written_there(third), "a session reads back wrong at the end");
        recorder_close();
        load(DVD);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && written_there(third), "finalized and loaded again: %02x", din[2]);
        recorder_close();
        remove_disc(DVD);
}

/* Several tracks (fragments) in a session of a DVD+R: once closed, the session is one track. A DVD-R keeps them. */
static void test_dvd_tracks_in_session(int media) {
        int plus = media == CD_MEDIA_DVDPR;

        load_blank_dvd(media);
        if (!plus)
                CHECK(set_dvd_minus_write_params(0, 0) == 0, "page 05 refused");
        CHECK(write10(0, 20) == 0 && close_function(1) == 0, "the first track failed");
        CHECK(track_info(0xff) == 0 && din[2] == 2 && din[3] == 1 && be32(&din[12]) == 32, "the second track: %d at %u", din[2],
              be32(&din[12]));
        CHECK(write10(32, 16) == 0, "the second track failed: %02x/%02x", sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x05 && din[4] == 1 && din[5] == 1 && din[6] == 2, "open: %02x, tracks %d to %d",
              din[2], din[5], din[6]);
        CHECK(close_function(1) == 0 && close_function(2) == 0, "closing failed");
        CHECK(track_info(1) == 0 && be32(&din[24]) == (plus ? 48 : 20), "track 1 has %u sectors", be32(&din[24]));
        CHECK(disc_info() == 0 && din[5] == (plus ? 2 : 3), "the next session starts with track %d", din[5]);
        CHECK(written_there(0) && written_there(32), "the tracks read back wrong");
        CHECK(read_toc(0, 100) == 0 && din_len == 20 && be32(&din[16]) == 48, "TOC: %d bytes, lead-out at %u", din_len,
              be32(&din[16]));
        recorder_close();
        remove_disc(DVD);
}

/* A session begun and left open: the disc comes back as it was, and it can be burnt on. */
static void test_dvd_open_second_session(void) {
        uint8_t reserve[12] = {0x53, 0, 0, 0, 0, 0, 0, 0, 32};

        load_blank_dvd(CD_MEDIA_DVDPR);
        burn_session(16, 2);
        CHECK(cmd(reserve, NULL, 0) == 0, "RESERVE TRACK failed");
        recorder_close();
        load(DVD); /* the image ends before the track starts */
        CHECK(track_info(2) == 0 && (din[6] & 0x80) && be32(&din[8]) == 16 + 2048 && be32(&din[12]) == 16 + 2048 &&
                      be32(&din[16]) == 32,
              "reserved track: at %u, nwa %u, free %u", be32(&din[8]), be32(&din[12]), be32(&din[16]));
        CHECK(write10(2064, 16) == 0, "writing the reserved track failed");
        recorder_close();
        load(DVD);
        CHECK(track_info(2) == 0 && be32(&din[12]) == 2080, "half burnt track: nwa %u", be32(&din[12]));
        CHECK(read_capacity() == 15, "READ CAPACITY counts an open session: %u", read_capacity());
        CHECK(write10(2080, 16) == 0 && close_function(1) == 0 && close_function(6) == 0, "the end of the track failed");
        CHECK(written_there(2064) && written_there(2080) && read_capacity() == 2095, "the second session reads back wrong");
        recorder_close();
        remove_disc(DVD);
}

/* A DVD-RW of two sessions: the last one erased, and the whole disc. */
static void test_dvd_rw_multisession(void) {
        uint8_t last[12] = {0xa1, 6}, all[12] = {0xa1, 1};
        uint32_t second;

        load_blank_dvd(CD_MEDIA_DVDRW);
        CHECK(set_dvd_minus_write_params(0, 0) == 0, "page 05 refused");
        burn_session(16, 2);
        second = burn_session(16, 2);
        CHECK(cmd(last, NULL, 0) == 0, "erasing the last session failed");
        CHECK(dvd_sectors(DVD) == 16 && file_size(DVD RECORDER_SHEET_SUFFIX) == -1, "the last session is still in the image");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01 && din[4] == 2, "one session left: %02x, %d", din[2], din[4]);
        CHECK(burn_session(16, 2) == second && written_there(0) && written_there(second), "burning the session again");
        CHECK(cmd(all, NULL, 0) == 0 && dvd_sectors(DVD) == 0 && file_size(DVD RECORDER_SHEET_SUFFIX) == -1,
              "blanking a disc of two sessions");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0, "blanked: %02x", din[2]);
        recorder_close();
        remove_disc(DVD);
}

/* A session that leaves no room for another finalizes the disc; and sessions past 2 GB, where minutes, seconds and
   frames end. */
static void test_dvd_multisession_far(int media) {
        uint8_t reserve[12] = {0x53, 0, 0, 0, 0, 0x00, 0x11, 0x00, 0x00}; /* 1114112 sectors */
        int plus = media == CD_MEDIA_DVDPR, n;
        uint32_t second;
        FILE *f;

        /* A state file as the recorder leaves it: no need to write 2 GB. */
        load_blank_dvd(media);
        recorder_close();
        f = fopen(DVD RECORDER_STATE_SUFFIX, "w");
        fprintf(f, "metapc-recordable-disc 1\nmedia %s\ncapacity %u\ndisc appendable\ntrack closed\nwritten 1200000\nreserved 0\n"
                   "sessions 1\nentry 1 1 mode1 4 0 0 1200000 image 0\n",
                recorder_media_name(media), recorder_capacity(media, 0));
        fclose(f);
        load(DVD);
        if (!plus)
                CHECK(set_dvd_minus_write_params(0, 0) == 0, "page 05 refused");
        /* PSN 154F80h is in the second band of a DVD-R: 2368 ECC blocks */
        second = 1200000 + (plus ? 2048 : 2368 * 16);
        CHECK(burn_session(16, 2) == second, "after 1200000 sectors the second session is not at %u", second);
        CHECK(written_there(second), "a session past 2 GB reads back wrong");
        CHECK(read_toc(1, 12) == 0 && be32(&din[8]) == second, "the last session at %u", be32(&din[8]));
        CHECK(read_toc(2, 200) == 0, "no raw TOC");
        for (n = 4; n + 11 <= din_len; n += 11)
                if (din[n] == 2 && din[n + 3] == 2)
                        CHECK(din[n + 8] == 255 && din[n + 9] == 59 && din[n + 10] == 74, "raw TOC past 255 minutes: %d:%d:%d",
                              din[n + 8], din[n + 9], din[n + 10]);
        recorder_close();
        CHECK(!image_open(DVD RECORDER_SHEET_SUFFIX), "can't open the sheet");
        settle();
        CHECK(read_toc(0, 100) == 0 && toc_at(2) == second && toc_at(0xaa) == second + 16, "sheet: second track at %u",
              toc_at(2));
        CHECK(written_there(second), "the sheet reads a session past 2 GB wrong");
        image_close();
        load(DVD);
        CHECK(cmd(reserve, NULL, 0) == 2, "a track larger than the rest of the disc was reserved");
        recorder_close();

        /* 1000 sectors left */
        f = fopen(DVD RECORDER_STATE_SUFFIX, "w");
        fprintf(f, "metapc-recordable-disc 1\nmedia %s\ncapacity %u\ndisc appendable\ntrack closed\nwritten %u\nreserved 0\n"
                   "sessions 0\nentry 1 1 mode1 4 0 0 %u image 0\n",
                recorder_media_name(media), recorder_capacity(media, 0), recorder_capacity(media, 0) - 1000,
                recorder_capacity(media, 0) - 1000);
        fclose(f);
        load(DVD);
        CHECK(close_function(2) == 0 && disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "no room for a session, status %02x", din[2]);
        recorder_close();
        remove_disc(DVD);
}

/* A state file as the recorder leaves it after a track of that many sectors, to be anywhere on a disc without writing
   gigabytes. */
static void load_written_dvd(int media, uint32_t written) {
        FILE *f;

        load_blank_dvd(media);
        recorder_close();
        f = fopen(DVD RECORDER_STATE_SUFFIX, "w");
        fprintf(f, "metapc-recordable-disc 1\nmedia %s\ncapacity %u\ndisc appendable\ntrack closed\nwritten %u\nreserved 0\n"
                   "sessions 0\nentry 1 1 mode1 4 0 0 %u image 0\n",
                recorder_media_name(media), recorder_capacity(media, 0), written, written);
        fclose(f);
        load(DVD);
}

static int read_dvd_structure_of(int format, int layer, uint32_t addr) {
        uint8_t cdb[12] = {0xad, 0, addr >> 24, addr >> 16, addr >> 8, addr, layer, format, 0x08, 0x04};
        return cmd(cdb, NULL, 0);
}

/* SEND DVD STRUCTURE of the formats of a dual layer disc: a number of sectors or an address. */
static int send_dvd_structure(int format, uint32_t value) {
        uint8_t cdb[12] = {0xbf, 0, 0, 0, 0, 0, 0, format, 0, 12};
        uint8_t b[12] = {0, 10, 0, 0, 0, 0, 0, 0, value >> 24, value >> 16, value >> 8, value};
        return cmd(cdb, b, sizeof(b));
}

static uint32_t be24(const uint8_t *b) { return ((uint32_t)b[0] << 16) | (b[1] << 8) | b[2]; }

static int has_profile(int code) {
        int pos = 12, i;

        if (get_config(0, 0))
                return 0;
        for (i = 0; i < din[11] / 4; i++)
                if (((din[pos + i * 4] << 8) | din[pos + i * 4 + 1]) == code)
                        return 1;
        return 0;
}

/* Sectors of a layer. */
#define PLUS_DL_LAYER 2086912
#define MINUS_DL_LAYER 2085856

/* A blank DVD+R DL: what it is, and the layer break set to half the data, as growisofs does. */
static void test_dvd_plus_r_dl(void) {
        CHECK(recorder_media_from_name("dvd+r-dl") == CD_MEDIA_DVDPR_DL && recorder_media_from_name("dvd-r-dl") == CD_MEDIA_DVDR_DL,
              "names of the dual layer media");
        CHECK(!strcmp(recorder_media_title(CD_MEDIA_DVDPR_DL), "DVD+R DL (8.5 GB)") &&
                      !strcmp(recorder_media_title(CD_MEDIA_DVDRW), "DVD-RW (4.7 GB)") &&
                      !strcmp(recorder_media_title(CD_MEDIA_CDR), "CD-R"),
              "titles: %s", recorder_media_title(CD_MEDIA_DVDPR_DL));
        load_blank_dvd(CD_MEDIA_DVDPR_DL);
        state_has(DVD, "media dvd+r-dl");
        state_has(DVD, "capacity 4173824");
        CHECK(profile() == 0x002b && has_profile(0x2b) && has_profile(0x15) && has_profile(0x16) && has_profile(0x1b),
              "DVD+R DL profile %04x", profile());
        CHECK(feature_current_now(0x003b) == 1 && feature_current_now(0x002b) == 0, "DVD+R DL features");
        CHECK(get_config(2, 0x003b) == 0 && din[11] == 4 && (din[12] & 1), "the DVD+R DL feature says it does not write");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0 && be32(&din[20]) == 2 * PLUS_DL_LAYER, "blank: %02x, %u", din[2],
              be32(&din[20]));
        CHECK(track_info(1) == 0 && be32(&din[16]) == 2 * PLUS_DL_LAYER, "free %u", be32(&din[16]));

        /* The physical format of both layers: two of them, opposite track path. */
        CHECK(read_dvd_structure(0) == 0 && din[4] == 0xe1 && din[6] == 0x32, "physical format %02x %02x", din[4], din[6]);
        CHECK(be24(&din[9]) == 0x30000 && be24(&din[13]) == 0xfcffff && be24(&din[17]) == 0x22d7ff,
              "data zone %06x to %06x, layer 0 to %06x", be24(&din[9]), be24(&din[13]), be24(&din[17]));
        CHECK(read_dvd_structure_of(0, 1, 0) == 0 && din[4] == 0xe1 && be24(&din[17]) == 0x22d7ff, "layer 1 is not there");
        CHECK(read_dvd_structure_of(0, 2, 0) == 2, "there is a layer 2");

        CHECK(read_dvd_structure(0x20) == 0 && din_len == 12 && din[1] == 10 && !(din[4] & 0x80) && be32(&din[8]) == PLUS_DL_LAYER,
              "layer boundary: %02x, %u", din[4], be32(&din[8]));
        CHECK(send_dvd_structure(0x20, PLUS_DL_LAYER + 1) == 2 && sense_asc == 0x26, "a break past the end of the layer");
        CHECK(send_dvd_structure(0x20, 0) == 2 && sense_asc == 0x26, "a break at 0");
        CHECK(send_dvd_structure(0x21, 1600000) == 2 && sense_asc == 0x24, "a DVD+R DL has no middle zone to shift");
        CHECK(send_dvd_structure(0x20, 1500001) == 0, "setting the layer break failed: %02x/%02x", sense_asc, sense_ascq);
        CHECK(read_dvd_structure(0x20) == 0 && (din[4] & 0x80) && be32(&din[8]) == 1500016, "layer break set: %02x, %u", din[4],
              be32(&din[8]));
        CHECK(send_dvd_structure(0x20, 1400000) == 2 && sense_asc == 0x26, "the layer break was set twice");
        CHECK(disc_info() == 0 && be32(&din[20]) == 3000032 && track_info(1) == 0 && be32(&din[16]) == 3000032,
              "with a smaller layer 0, the disc holds %u", be32(&din[16]));
        CHECK(read_dvd_structure(0) == 0 && be24(&din[17]) == 0x30000 + 1500016 - 1, "layer 0 ends at %06x", be24(&din[17]));
        recorder_close();
        load(DVD);
        CHECK(read_dvd_structure(0x20) == 0 && (din[4] & 0x80) && be32(&din[8]) == 1500016, "loaded again: %02x, %u", din[4],
              be32(&din[8]));
        CHECK(write10(0, 16) == 0 && send_dvd_structure(0x20, 1400000) == 2, "writing with the break set");
        recorder_close();

        /* Across the layers, finalized. */
        load_written_dvd(CD_MEDIA_DVDPR_DL, PLUS_DL_LAYER - 16);
        CHECK(write10(PLUS_DL_LAYER - 16, 32) == 0 && close_function(1) == 0 && close_function(5) == 0,
              "writing across the layers failed: %02x/%02x", sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "finalized: %02x", din[2]);
        CHECK(read_dvd_structure(0) == 0 && be24(&din[17]) == 0x22d7ff && be24(&din[13]) == 0xdd2800 + 15,
              "ends at %06x, layer 0 at %06x", be24(&din[13]), be24(&din[17]));
        CHECK(written_there(PLUS_DL_LAYER) && written_there(PLUS_DL_LAYER - 16) && read_capacity() == PLUS_DL_LAYER + 15,
              "the layers read back wrong");
        CHECK(profile() == 0x002b && feature_current_now(0x003b) == 1 && feature_current_now(0x0010) == 1, "finalized: features");
        CHECK(dvd_sectors(DVD) == PLUS_DL_LAYER + 16, "image of %ld sectors", dvd_sectors(DVD));
        recorder_close();

        /* Finalized in layer 0: the middle zone comes right after the data. */
        load_blank_dvd(CD_MEDIA_DVDPR_DL);
        CHECK(write10(0, 20) == 0 && close_function(1) == 0 && close_function(5) == 0, "a short DL burn failed");
        CHECK(read_dvd_structure(0) == 0 && be24(&din[17]) == 0x3001f && be24(&din[13]) == 0xfcffe0, "short: %06x, layer 0 %06x",
              be24(&din[13]), be24(&din[17]));
        recorder_close();
        remove_disc(DVD);
}

/* Sessions on a DVD+R DL, as on a DVD+R; with a break too near the centre, the first one finalizes it. */
static void test_dvd_plus_r_dl_sessions(void) {
        load_written_dvd(CD_MEDIA_DVDPR_DL, PLUS_DL_LAYER - 32);
        CHECK(close_function(2) == 0 && disc_info() == 0 && (din[2] & 0x0f) == 1, "a DVD+R DL is not left appendable: %02x", din[2]);
        CHECK(burn_session(16, 2) == PLUS_DL_LAYER - 32 + 2048, "the second session, on layer 1");
        CHECK(read_toc(1, 12) == 0 && din[3] == 2 && be32(&din[8]) == PLUS_DL_LAYER - 32 + 2048, "last session %d at %u", din[3],
              be32(&din[8]));
        CHECK(send_dvd_structure(0x20, 1600000) == 2 && sense_asc == 0x26, "the layer break moved after the first session");
        recorder_close();
        load_blank_dvd(CD_MEDIA_DVDPR_DL);
        CHECK(send_dvd_structure(0x20, 0x3fff0) == 0, "break at 3FFF0h refused");
        burn_session(16, 2);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "the layer break is before 30 mm: %02x", din[2]);
        recorder_close();
        remove_disc(DVD);
}

/* A DVD-R DL written sequentially: one session, whatever page 05 says. */
static void test_dvd_minus_r_dl(void) {
        load_blank_dvd(CD_MEDIA_DVDR_DL);
        state_has(DVD, "media dvd-r-dl");
        state_has(DVD, "capacity 4171712");
        CHECK(profile() == 0x0015, "DVD-R DL profile %04x", profile());
        CHECK(feature_current_now(0x0021) == 1 && feature_current_now(0x002f) == 1 && feature_current_now(0x0033) == 0 &&
                      feature_current_now(0x003b) == 0,
              "DVD-R DL features");
        CHECK(get_config(2, 0x002f) == 0 && (din[12] & 0x08), "the DVD-R feature says no dual layer: %02x", din[12]);
        CHECK(read_dvd_structure(0x10) == 0 && din[4] == 0x26 && din[6] == 0x32 && be24(&din[17]) == 0x30000 + MINUS_DL_LAYER - 1 &&
                      be24(&din[13]) == 0xfcffff,
              "lead-in: %02x %02x, %06x", din[4], din[6], be24(&din[17]));
        CHECK(read_dvd_structure(0x00) == 0 && din[4] == 0x2f && din[6] == 0x32, "physical format: %02x %02x", din[4], din[6]);
        CHECK(read_dvd_structure(0x20) == 0 && (din[4] & 0x80) && be32(&din[8]) == MINUS_DL_LAYER, "boundary: %02x, %u", din[4],
              be32(&din[8]));
        CHECK(send_dvd_structure(0x20, 1600000) == 2, "the boundary of a DVD-R DL was set");
        CHECK(read_dvd_structure(0x21) == 0 && !(din[4] & 0x80) && be32(&din[8]) == 0, "middle area: %02x, %u", din[4],
              be32(&din[8]));
        CHECK(send_dvd_structure(0x21, 1600008) == 2 && sense_asc == 0x26, "a middle area not at an ECC block");
        CHECK(send_dvd_structure(0x21, 1600000) == 0 && read_dvd_structure(0x21) == 0 && (din[4] & 0x80) && be32(&din[8]) == 1600000,
              "shifted middle area: %02x, %u", din[4], be32(&din[8]));
        CHECK(track_info(0xff) == 0 && be32(&din[16]) == 3200000, "with it, free %u", be32(&din[16]));
        CHECK(send_dvd_structure(0x21, 1500000) == 2 && sense_asc == 0x26, "the middle area was set twice");
        CHECK(set_dvd_minus_write_params(0, 0) == 0, "page 05 refused");
        CHECK(track_info(0xff) == 0 && !(din[5] & 0xc0), "layer jump on a sequential disc: %02x", din[5]);
        burn_session(32, 2);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "a sequential DVD-R DL was left appendable: %02x", din[2]);
        CHECK(profile() == 0x0015 && written_there(0) && written_there(16), "it reads back wrong");
        recorder_close();
        remove_disc(DVD);
}

/* Is track information that of a disc in layer jump recording, in that state? */
static void check_jump(int track, int ljrs, uint32_t nwa, uint32_t next, uint32_t last, int line) {
        CHECK(track_info_long(track) == 0 && din_len == 48 && (din[5] >> 6) == ljrs && (din[6] & 0x30) == 0x20,
              "line %d: %d bytes, layer jump state %d, %02x", line, din_len, din[5] >> 6, din[6]);
        CHECK(be32(&din[12]) == nwa && be32(&din[40]) == next && be32(&din[44]) == last,
              "line %d: nwa %u, next jump %u, last jump %u, want %u %u %u", line, be32(&din[12]), be32(&din[40]), be32(&din[44]),
              nwa, next, last);
}
#define JUMP(track, ljrs, nwa, next, last) check_jump(track, ljrs, nwa, next, last, __LINE__)

/* A DVD-R DL in layer jump recording: the next writable address goes from one layer to the other and back. */
static void test_dvd_layer_jump(void) {
        const uint32_t end = 2 * MINUS_DL_LAYER; /* the last sector of layer 1 is over sector 0 of layer 0 */
        uint8_t reserve[12] = {0x53, 0, 0, 0, 0, 0, 0, 0, 64};
        uint8_t remap[12] = {0, 10, 0, 0, 1};
        uint8_t send[12] = {0xbf, 0, 0, 0, 0, 0, 0, 0x24, 0, 12};
        uint8_t want[2048];
        uint32_t start, border;

        load_blank_dvd(CD_MEDIA_DVDR_DL);
        CHECK(send_dvd_structure(0x22, 32) == 2, "a jump interval without layer jump recording");
        CHECK(set_dvd_minus_write_params(4, 0) == 0, "write type 4 refused");
        CHECK(profile() == 0x0016 && feature_current_now(0x0033) == 1 && feature_current_now(0x0021) == 0 &&
                      feature_current_now(0x002f) == 0,
              "layer jump profile %04x", profile());
        CHECK(get_config(2, 0x0033) == 0 && din[11] == 8 && din[15] == 1 && din[16] == 16, "layer jump feature: %d, link size %d",
              din[15], din[16]);
        JUMP(0xff, 1, 0, MINUS_DL_LAYER - 1, 0);
        CHECK(be32(&din[16]) == end, "free %u", be32(&din[16]));

        /* Every 32 sectors. */
        CHECK(send_dvd_structure(0x22, 40) == 2 && sense_asc == 0x26, "a jump interval of 40");
        CHECK(send_dvd_structure(0x22, 32) == 0 && read_dvd_structure(0x22) == 0 && be32(&din[8]) == 32, "jump interval %u",
              be32(&din[8]));
        JUMP(0xff, 3, 0, 31, 0);
        CHECK(write10(0, 48) == 2 && sense_asc == 0x21 && sense_ascq == 3, "a write across the jump: %02x/%02x", sense_asc,
              sense_ascq);
        CHECK(write10(0, 32) == 0, "layer 0: %02x/%02x", sense_asc, sense_ascq);
        JUMP(1, 3, end - 32, end - 1, 31);
        CHECK(write10(32, 16) == 2 && sense_asc == 0x21, "a write that does not jump");
        CHECK(write10(end - 32, 16) == 0, "layer 1: %02x/%02x", sense_asc, sense_ascq);
        recorder_close();
        load(DVD);
        CHECK(profile() == 0x0016, "loaded again, profile %04x", profile());
        JUMP(1, 3, end - 16, end - 1, 31);
        CHECK(write10(end - 16, 16) == 0, "the end of the block on layer 1");
        JUMP(1, 3, 32, 63, 31);
        CHECK(write10(32, 16) == 0 && written_there(0) && written_there(32) && written_there(end - 32) && written_there(end - 16),
              "reading it back");
        CHECK(send_dvd_structure(0x22, 64) == 2, "the interval changed in the middle of a track");
        CHECK(set_dvd_minus_write_params(0, 0) == 0 && write10(48, 16) == 2 && sense_asc == 0x64,
              "an incremental write on a layer jump disc: %02x", sense_asc);
        CHECK(set_dvd_minus_write_params(4, 0) == 0 && close_function(1) == 0, "closing the track");
        JUMP(1, 1, 0, 0, 47);
        CHECK(be32(&din[24]) == end - 1, "the track ends at %u", be32(&din[24]));
        /* The next track, jumping where it is told. */
        CHECK(send_dvd_structure(0x23, 70) == 2 && sense_asc == 0x26, "a jump in the middle of an ECC block");
        CHECK(send_dvd_structure(0x23, 63) == 0 && read_dvd_structure(0x23) == 0 && be32(&din[8]) == 63, "manual jump");
        JUMP(0xff, 2, 48, 63, 0);
        CHECK(write10(48, 16) == 0, "track 2 on layer 0");
        JUMP(2, 2, end - 64, end - 49, 63);
        CHECK(read_dvd_structure(0x23) == 0 && be32(&din[8]) == 0, "the jump done is still told");
        CHECK(write10(end - 64, 16) == 0, "track 2 on layer 1");
        JUMP(2, 2, 64, MINUS_DL_LAYER - 1, 63);

        /* A border leaves the disc appendable; the first one ends past sector 3FF00h. */
        CHECK(close_function(1) == 0 && close_function(2) == 0, "closing the border: %02x/%02x", sense_asc, sense_ascq);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 1 && din[4] == 2, "after a border: %02x", din[2]);
        border = 0xff00 + 1844 * 16;
        JUMP(0xff, 1, border, MINUS_DL_LAYER - 1, 0);
        CHECK(cmd(reserve, NULL, 0) == 0, "RESERVE TRACK failed: %02x/%02x", sense_asc, sense_ascq);
        JUMP(3, 1, border, border + 31, 0);
        start = end - 32 - border;
        CHECK(write10(border, 32) == 0 && write10(start, 32) == 0 && write10(border + 32, 16) == 2, "the reserved track: %02x/%02x",
              sense_asc, sense_ascq);
        CHECK(set_dvd_minus_last_session() == 0 && close_function(1) == 0 && close_function(2) == 0, "closing the disc");
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && din[4] == 2, "closed: %02x", din[2]);
        CHECK(read_toc(1, 12) == 0 && be32(&din[8]) == border && read_capacity() == end - 1, "last session at %u", be32(&din[8]));
        CHECK(written_there(0) && written_there(32) && written_there(end - 64) && written_there(border) && written_there(start),
              "it reads back wrong at the end");
        CHECK(profile() == 0x0016 && file_size(DVD RECORDER_SHEET_SUFFIX) == -1, "closed: profile %04x", profile());
        recorder_close();

        /* An anchor point read from elsewhere: a file system for the last border. */
        load_blank_dvd(CD_MEDIA_DVDR_DL);
        CHECK(set_dvd_minus_write_params(4, 0) == 0 && write10(0, 48) == 0, "burning the anchor");
        remap[11] = 64;
        CHECK(cmd(send, remap, sizeof(remap)) == 2 && sense_asc == 0x26, "remapped to a block not written");
        remap[11] = 32;
        CHECK(cmd(send, remap, sizeof(remap)) == 0 && read_dvd_structure_of(0x24, 0, 1) == 0 && be32(&din[8]) == 32, "remapping");
        fill(want, 33, 1);
        CHECK(read10(17, 1) == 0 && !memcmp(din, want, 2048), "sector 17 is not read from 33");
        CHECK(written_there(0) && written_there(32), "other sectors were remapped");
        recorder_close();
        remove_disc(DVD);
}

/* A double-sided disc: two discs, one behind the other. */
static void test_dvd_double_sided(void) {
        char side_b[1100], side_a[1100], name[300];
        FILE *f;

        use_model(DVD_RECORDER);
        load_blank_dvd(CD_MEDIA_DVDPR);
        CHECK(!recorder_other_side(DVD, side_b, sizeof(side_b)), "a single-sided disc has another side");
        recorder_close();
        remove_disc(DVD);

        CHECK(recorder_create_blank_sides("./" DVD, CD_MEDIA_CDR, 80) != 0, "a double-sided CD-R");
        CHECK(!recorder_create_blank_sides("./" DVD, CD_MEDIA_DVDPR, 0), "can't create a double-sided DVD+R");
        CHECK(recorder_other_side("./" DVD, side_b, sizeof(side_b)) && !strcmp(side_b, "./cdrec-test-dvd.side-b.iso"),
              "side B is %s", side_b);
        CHECK(recorder_other_side(side_b, side_a, sizeof(side_a)) && !strcmp(side_a, "./" DVD), "behind side B is %s", side_a);

        /* Each side is a disc of its own. */
        load("./" DVD);
        CHECK(profile() == 0x001b && track_info(1) == 0 && be32(&din[16]) == 2295104, "side A: free %u", be32(&din[16]));
        burn_session(32, 6);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "side A: %02x", din[2]);
        load(side_b);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x00 && track_info(1) == 0 && be32(&din[16]) == 2295104,
              "side B is not blank: %02x", din[2]);
        burn_session(16, 2);
        load("./" DVD);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e && read_capacity() == 31 && written_there(16), "side A again: %02x",
              din[2]);
        recorder_close();
        CHECK(recorder_other_side("./" DVD, side_b, sizeof(side_b)) && recorder_other_side(side_b, side_a, sizeof(side_a)),
              "burning a disc lost its other side");
        load(side_b);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x01 && read_capacity() == 15, "side B again: %02x", din[2]);
        recorder_close();
        CHECK(file_size("./" DVD) == 32 * 2048 && file_size(side_b) == 16 * 2048, "the images are not plain");

        /* Made again with side B in the drive: what the old one was does not go to the new one. */
        load(side_b);
        CHECK(!recorder_create_blank_sides("./" DVD, CD_MEDIA_DVDPR, 0), "can't make the disc again");
        load(side_b);
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x00 && file_size(side_b) == 0, "the new side B is not blank: %02x", din[2]);
        load("./" DVD);
        burn_session(32, 6);
        recorder_close();

        /* The other side is not there any more: a disc like any other. */
        remove_disc(side_b);
        CHECK(!recorder_other_side("./" DVD, name, sizeof(name)), "a side that is not there");
        load("./" DVD);
        CHECK(written_there(0), "side A alone");
        recorder_close();
        remove_disc(DVD);

        /* A file called as side B would be, but no disc: somebody else's. */
        f = fopen("cdrec-test-dvd.side-b.iso", "wb");
        fputs("mine", f);
        fclose(f);
        CHECK(recorder_create_blank_sides(DVD, CD_MEDIA_DVDPR, 0) != 0 && file_size("cdrec-test-dvd.side-b.iso") == 4 &&
                      file_size(DVD) == -1,
              "side B went over another file");
        remove("cdrec-test-dvd.side-b.iso");

        /* A DVD-RW keeps its other side when it is blanked. */
        CHECK(!recorder_create_blank_sides(DVD, CD_MEDIA_DVDRW, 0), "can't create a double-sided DVD-RW");
        load(DVD);
        {
                uint8_t blank[12] = {0xa1, 1};
                CHECK(write10(0, 16) == 0 && close_function(2) == 0 && cmd(blank, NULL, 0) == 0, "blanking side A");
        }
        recorder_close();
        CHECK(recorder_other_side(DVD, side_b, sizeof(side_b)), "blanking a side lost the other");
        remove_disc(side_b);
        remove_disc(DVD);
}

/* A model of a real recorder: what programs know it by. What it writes, and at what speed, is in x10. */
typedef struct {
        const char *model, *vendor, *product, *revision, *identify;
        int read_kbps, buffer_kb, speeds[CD_MEDIA_LAST + 1][6];
} real_model_t;

static const real_model_t real_models[] = {
        {"Plextor PX-W1210A (12/10/32X recorder)", "PLEXTOR ", "CD-R   PX-W1210A", "1.07",
         "PLEXTOR CD-R   PX-W1210A", 32 * 176, 2048,
         {[CD_MEDIA_CDR] = {120, 80, 40, 10}, [CD_MEDIA_CDRW] = {100, 80, 40, 20}}},
        {"Plextor PX-W2410A (24/10/40X recorder)", "PLEXTOR ", "CD-R   PX-W2410A", "1.02",
         "PLEXTOR CD-R   PX-W2410A", 40 * 176, 4096,
         {[CD_MEDIA_CDR] = {240, 200, 160, 120, 40, 10}, [CD_MEDIA_CDRW] = {100}}},
        {"NEC ND-3520A (16X DVD recorder, +R DL)", "_NEC    ", "DVD_RW ND-3520A ", "1.04",
         "_NEC DVD_RW ND-3520A", 48 * 176, 2048,
         {[CD_MEDIA_CDR] = {480}, [CD_MEDIA_CDRW] = {240}, [CD_MEDIA_DVDR] = {160}, [CD_MEDIA_DVDRW] = {60},
          [CD_MEDIA_DVDPR] = {160}, [CD_MEDIA_DVDPRW] = {80}, [CD_MEDIA_DVDPR_DL] = {40, 24}}},
        {"Pioneer DVR-111D (16X DVD recorder, DL)", "PIONEER ", "DVD-RW  DVR-111D", "1.29",
         "PIONEER DVD-RW  DVR-111D", 40 * 176, 2000,
         {[CD_MEDIA_CDR] = {400, 320, 240, 160, 100, 40}, [CD_MEDIA_CDRW] = {320, 240, 200, 160, 100},
          [CD_MEDIA_DVDR] = {160, 120, 80, 60, 40}, [CD_MEDIA_DVDRW] = {60, 40, 20}, [CD_MEDIA_DVDPR] = {160, 120, 80, 60, 40},
          [CD_MEDIA_DVDPRW] = {80, 60, 33}, [CD_MEDIA_DVDPR_DL] = {80, 60, 40, 24}, [CD_MEDIA_DVDR_DL] = {80, 60, 40, 20}}},
};

static int real_kbps(int media, int x10) {
        return x10 * (CD_MEDIA_IS_DVD(media) ? 1385 : 1764) / (CD_MEDIA_IS_DVD(media) ? 10 : 100);
}

static void test_real_model(const real_model_t *m) {
        static const int profiles[CD_MEDIA_LAST + 1] = {0,    0x09, 0x0a, 0x11, 0x14, 0x1b, 0x1a, 0x2b, 0x15};
        uint8_t inq[12] = {0x12, 0, 0, 0, 36}, perf[12] = {0xac, 0, 0, 0, 0, 0, 0, 0, 0, 16, 3};
        uint8_t speed[12] = {0xbb, 0, 0xff, 0xff}, capacity[12] = {0x5c, 0, 0, 0, 0, 0, 0, 0, 12};
        uint16_t id[256];
        char text[41];
        int media, i, p, dvd = m->speeds[CD_MEDIA_DVDR][0] > 0;

        for (i = 0; i < MAX_CD_MODEL && strcmp(cd_get_model(i), m->model);)
                i++;
        CHECK(i < MAX_CD_MODEL && cd_get_model_speed(i) * 176 == m->read_kbps, "%s: no model that reads at that speed", m->model);
        if (i == MAX_CD_MODEL)
                return;
        use_model(m->model);
        cd_set_speed(cd_get_model_speed(i));
        CHECK(!strcmp(cd_model_from_config(cd_model_to_config((char *)m->model)), m->model), "%s is not in the list", m->model);
        cmd(inq, NULL, 0);
        CHECK(!memcmp(&din[8], m->vendor, 8) && !memcmp(&din[16], m->product, 16) && !memcmp(&din[32], m->revision, 4),
              "%s: INQUIRY \"%.28s\"", m->model, &din[8]);
        scsi_cd.atapi_identify(id, dev);
        for (i = 0; i < 20; i++)
                text[i * 2] = id[27 + i] >> 8, text[i * 2 + 1] = id[27 + i] & 0xff;
        text[40] = 0;
        CHECK(!strncmp(text, m->identify, strlen(m->identify)) && text[strlen(m->identify)] == ' ', "%s: IDENTIFY \"%s\"",
              m->model, text);

        for (media = CD_MEDIA_CDR; media <= CD_MEDIA_LAST; media++) {
                int writes = m->speeds[media][0] > 0, max = real_kbps(media, m->speeds[media][0]), n = 0;

                CHECK(cd_model_writes((char *)m->model, media) == writes, "%s writes %s", m->model, recorder_media_name(media));
                CHECK(has_profile(profiles[media]) == writes, "%s: profile %x", m->model, profiles[media]);
                CHECK(!recorder_create_blank(DVD, media, 80), "can't create a blank %d", media);
                load(DVD);
                CHECK((track_info(1) == 0) == writes, "%s: a blank %s", m->model, recorder_media_name(media));
                if (writes) {
                        while (n < 6 && m->speeds[media][n])
                                n++;
                        mode_sense10(0x2a, 0);
                        p = find_page(0x2a);
                        CHECK(p > 0 && be16(&din[p + 8]) == m->read_kbps && be16(&din[p + 12]) == m->buffer_kb &&
                                      be16(&din[p + 18]) == max && be16(&din[p + 20]) == max,
                              "%s, %s: reads %u, buffer %u, writes %u, now %u", m->model, recorder_media_name(media),
                              be16(&din[p + 8]), be16(&din[p + 12]), be16(&din[p + 18]), be16(&din[p + 20]));
                        CHECK((din[p + 2] & 0x18) == (dvd ? 0x18 : 0) && (din[p + 3] & 0x13) == (dvd ? 0x13 : 0x03),
                              "%s: page 2A %02x %02x", m->model, din[p + 2], din[p + 3]);
                        CHECK(cmd(perf, NULL, 0) == 0 && be32(din) == 4 + 16u * n, "%s, %s: %u bytes of speeds", m->model,
                              recorder_media_name(media), be32(din));
                        for (i = 0; i < n; i++)
                                CHECK(be32(&din[8 + 16 * i + 12]) == (uint32_t)real_kbps(media, m->speeds[media][i]),
                                      "%s, %s: speed %d is %u", m->model, recorder_media_name(media), i,
                                      be32(&din[8 + 16 * i + 12]));
                        /* A speed it lacks is the next one under it. */
                        if (n > 1) {
                                int kbps = real_kbps(media, m->speeds[media][0]) - 200;

                                speed[4] = kbps >> 8;
                                speed[5] = kbps;
                                CHECK(cmd(speed, NULL, 0) == 0, "SET CD SPEED");
                                mode_sense10(0x2a, 0);
                                p = find_page(0x2a);
                                CHECK(be16(&din[p + 20]) == real_kbps(media, m->speeds[media][1]), "%s, %s: asked %d, got %u",
                                      m->model, recorder_media_name(media), kbps, be16(&din[p + 20]));
                                speed[4] = speed[5] = 0xff;
                                cmd(speed, NULL, 0);
                        }
                        cmd(capacity, NULL, 0);
                        CHECK(be32(&din[4]) == m->buffer_kb * 1024u, "%s: buffer of %u", m->model, be32(&din[4]));
                }
                recorder_close();
                remove_disc(DVD);
        }
        /* Dual layer: only what it writes. */
        get_config(0, 0);
        CHECK((feature_current(0x3b) >= 0) == (m->speeds[CD_MEDIA_DVDPR_DL][0] > 0) &&
                      (feature_current(0x33) >= 0) == (m->speeds[CD_MEDIA_DVDR_DL][0] > 0) &&
                      (feature_current(0x2f) >= 0) == dvd &&
                      feature_current(0x2d) >= 0 && feature_current(0x2e) >= 0,
              "%s: features", m->model);
        /* And it burns. */
        CHECK(!recorder_create_blank(DVD, dvd ? CD_MEDIA_DVDPR : CD_MEDIA_CDR, 80), "can't create a blank");
        load(DVD);
        burn_session(32, dvd ? 6 : 2);
        CHECK(read_capacity() >= 31 && written_there(0), "%s: burning", m->model);
        recorder_close();
        remove_disc(DVD);
}

static void test_real_models(void) {
        int i;

        for (i = 0; i < (int)(sizeof(real_models) / sizeof(real_models[0])); i++)
                test_real_model(&real_models[i]);
}

/* A recorder of single layer discs takes no dual layer ones, and says it has no such profiles. */
static void test_dl_in_sl_recorder(void) {
        load_blank_dvd(CD_MEDIA_DVDPR_DL);
        use_model(DVD_RECORDER);
        CHECK(profile() == 0 && !has_profile(0x2b) && !has_profile(0x15), "profile %04x", profile());
        CHECK(feature_current_now(0x003b) == -1 && feature_current_now(0x0033) == -1, "dual layer features");
        CHECK(write10(0, 16) == 2 && sense_asc == 0x30, "a single layer recorder wrote it");
        CHECK(send_dvd_structure(0x20, 1600000) == 2, "and set its layer break");
        recorder_close();
        remove_disc(DVD);
}

/* A disc past 2 GB: where its sectors are in the image doesn't fit in 31 bits. */
static void test_dvd_past_2gb(void) {
        uint32_t lba = 1100000;
        FILE *f;

        load_blank_dvd(CD_MEDIA_DVDPRW);
        CHECK(format_unit(0x26, 2295104, 0) == 0, "FORMAT UNIT failed: %d/%02x/%02x", sense_key, sense_asc, sense_ascq);
        CHECK(write10(0, 16) == 0 && write10(lba, 16) == 0, "writing past 2 GB failed: %d/%02x/%02x", sense_key, sense_asc,
              sense_ascq);
        CHECK(written_there(lba), "the sectors past 2 GB read back wrong");
        CHECK(written_there(0), "the start of the disc was written over");
        recorder_close();

        /* The size of the image is what a disc written anywhere holds. */
        load(DVD);
        state_has(DVD, "written 1100016");
        CHECK(written_there(lba), "loaded again, the sectors past 2 GB read wrong");
        recorder_close();
        f = fopen(DVD, "wb"); /* give the room back */
        if (f)
                fclose(f);
}

int main(void) {
        static scsi_bus_t bus;

        cd_speed = 24;
        cd_model = (char *)RECORDER;
        dev = scsi_cd.init(&bus, 0);

        test_burn_cdr();
        test_test_write();
        test_xa_mode2();
        test_cdrw();
        test_eject_and_continue();
        test_reserve();
        test_pacing();
        test_read_only();
        test_tao_audio();
        test_dao_audio();
        test_dao_mixed();
        test_dao_data();
        test_raw(3);
        test_raw(1);
        test_multisession(CD_MEDIA_CDR);
        test_multisession(CD_MEDIA_CDRW);
        test_multisession_dao();
        test_old_discs();
        test_dvd_plus_r();
        test_dvd_plus_rw();
        test_dvd_past_2gb();
        test_dvd_minus_r();
        test_dvd_minus_r_dao();
        /* A DVD+R leaves 2048 sectors after a session; a DVD-R, 1792 ECC blocks after sector 3FF00h at the least. */
        test_dvd_multisession(CD_MEDIA_DVDPR, 64 + 2048);
        test_dvd_multisession(CD_MEDIA_DVDR, 0xff00 + 1792 * 16);
        test_dvd_multisession(CD_MEDIA_DVDRW, 0xff00 + 1792 * 16);
        test_dvd_tracks_in_session(CD_MEDIA_DVDPR);
        test_dvd_tracks_in_session(CD_MEDIA_DVDR);
        test_dvd_open_second_session();
        test_dvd_rw_multisession();
        test_dvd_multisession_far(CD_MEDIA_DVDPR);
        test_dvd_multisession_far(CD_MEDIA_DVDR);
        test_dvd_plus_r_dl();
        test_dvd_plus_r_dl_sessions();
        test_dvd_minus_r_dl();
        test_dvd_layer_jump();
        test_dl_in_sl_recorder();
        test_dvd_double_sided();
        test_real_models();
        test_dvd_rw();
        test_dvd_in_cd_recorder();
        test_cd_in_dvd_recorder();
        test_dvd_pacing();
        test_media_events();

        remove_disc(CDR);
        remove_disc(ACD);
        remove(ABIN);
        remove(CDRW);
        remove(CDRW RECORDER_STATE_SUFFIX);
        remove(DVD);
        remove(DVD RECORDER_STATE_SUFFIX);
        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "CD recorder: all tests passed\n");
        return 0;
}
