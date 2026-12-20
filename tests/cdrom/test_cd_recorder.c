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
   overwrite; write speeds (GET PERFORMANCE, SET STREAMING). */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "ide.h"
#include "ide_atapi.h"
#include "scsi.h"
#include "scsi_cd.h"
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

static int disc_info(void) {
        uint8_t cdb[12] = {0x51, 0, 0, 0, 0, 0, 0, 0, 34};
        return cmd(cdb, NULL, 0);
}

/* READ TRACK INFORMATION by track number (0xff: the invisible track). */
static int track_info(int track) {
        uint8_t cdb[12] = {0x52, 1, 0, 0, 0, track, 0, 0, 36};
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
        CHECK(set_write_params(2, 0, 8) == 2 && sense_asc == 0x26, "session at once accepted");
        CHECK(set_write_params(1, 0, 0) == 2 && sense_asc == 0x26, "raw audio blocks accepted");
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

/* ---------------------------------------------------------------- DVD recorder */

static const char *DVD_RECORDER = "PCemDVDRW (DVD-RW recorder)";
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

static int sync_cache(void) {
        uint8_t cdb[12] = {0x35, 0x02};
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
        CHECK(disc_info() == 0 && (din[2] & 0x0f) == 0x0e, "closed DVD-R: %02x", din[2]);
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
        test_dvd_plus_r();
        test_dvd_plus_rw();
        test_dvd_minus_r();
        test_dvd_minus_r_dao();
        test_dvd_rw();
        test_dvd_in_cd_recorder();
        test_cd_in_dvd_recorder();
        test_dvd_pacing();
        test_media_events();

        remove(CDR);
        remove(CDR RECORDER_STATE_SUFFIX);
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
