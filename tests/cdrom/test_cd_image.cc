/* CD images as the drive reads them (src/cdrom/cdrom-image.cc on the CUE sheet
   reader of src/dosbox/cdrom_image.cpp): ISO and single-session CUE sheets
   (where each track starts and what its sectors hold), what lies between two
   tracks, sheets of several sessions, READ TOC formats 0, 1 and 2, and where
   PLAY AUDIO plays from. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>

extern "C" {
#include "ibm.h"
#include "ide.h"
}
#include "cdrom-image.h"

extern "C" {
ATAPI *atapi;
int cdrom_drive = CDROM_IMAGE, old_cdrom_drive = CDROM_IMAGE;
void pclog(const char *format, ...) {}
extern ATAPI image_atapi;
}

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

static std::string dir;

static std::string path(const char *name) { return dir + "/" + name; }

/* A file of sectors; every byte of the user data of sector n of the file is n + tag. */
static void write_bin(const char *name, int sectors, int size, int tag) {
        FILE *f = fopen(path(name).c_str(), "wb");
        for (int s = 0; s < sectors; s++) {
                uint8_t b[2352];
                memset(b, (s + tag) & 0xff, sizeof(b));
                fwrite(b, size, 1, f);
        }
        fclose(f);
}

static void write_text(const char *name, const std::string &text) {
        FILE *f = fopen(path(name).c_str(), "wb");
        fwrite(text.data(), text.size(), 1, f);
        fclose(f);
}

static bool open_image(const char *name) {
        std::string p = path(name);
        bool ok = image_open((char *)p.c_str()) == 0;
        CHECK(ok, "can't open %s", name);
        return ok;
}

static uint32_t be32(const uint8_t *b) { return ((uint32_t)b[0] << 24) | (b[1] << 16) | (b[2] << 8) | b[3]; }

/* The first byte of a sector read raw, or -1 if it can't be read. */
static int raw_byte(int lba) {
        uint8_t b[2352];
        memset(b, 0xee, sizeof(b));
        image_atapi.readsector_raw(b, lba);
        return b[0] == 0xee && b[2351] == 0xee ? -1 : b[0];
}

static int data_byte(int lba) {
        uint8_t b[2048];
        return image_atapi.readsector(b, lba, 1) ? -1 : b[0];
}

/* Start of a track (0xaa: the lead-out) in the normal TOC, or -1. */
static int toc_start(int track) {
        uint8_t b[1024];
        int len = image_atapi.readtoc(b, 0, 0, sizeof(b), 0);
        for (int p = 4; p + 8 <= len; p += 8)
                if (b[p + 2] == track)
                        return (int)be32(&b[p + 4]);
        return -1;
}

/* Every track where it was and with what it held before sheets of several sessions were read. */
static void test_single_session() {
        /* One file, a pregap in it, one that isn't. */
        write_bin("one.bin", 700, 2352, 0);
        write_text("one.cue", "FILE \"one.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n"
                              "  TRACK 02 AUDIO\r\n    INDEX 00 00:02:00\r\n    INDEX 01 00:04:00\r\n"
                              "  TRACK 03 AUDIO\r\n    PREGAP 00:02:00\r\n    INDEX 01 00:06:00\r\n"
                              "    REM a remark\r\n  REM LEAD-OUT\r\n  REM SESSION\r\n");
        if (open_image("one.cue")) {
                CHECK(toc_start(1) == 0 && toc_start(2) == 300 && toc_start(3) == 600 && toc_start(0xaa) == 850,
                      "one file: tracks at %d %d %d, lead-out %d", toc_start(1), toc_start(2), toc_start(3), toc_start(0xaa));
                CHECK(data_byte(0) == 0 && data_byte(149) == 149, "one file: data track");
                CHECK(raw_byte(300) == (300 & 0xff) && raw_byte(449) == (449 & 0xff), "one file: track 2");
                CHECK(raw_byte(150) == 150 && raw_byte(299) == (299 & 0xff), "one file: INDEX 00 of track 2 holds %d", raw_byte(150));
                CHECK(raw_byte(600) == (450 & 0xff) && raw_byte(849) == (699 & 0xff), "one file: track 3");
                CHECK(raw_byte(850) == -1, "one file: read past the lead-out");
                /* The pregap that is not in the file is silent (it used to give the start of track 3). */
                CHECK(raw_byte(450) == 0 && raw_byte(599) == 0, "one file: PREGAP holds %d", raw_byte(450));
        }
        /* A file per track, the pregap of the second in its own. */
        write_bin("t1.bin", 200, 2048, 1);
        write_bin("t2.bin", 300, 2352, 2);
        write_text("two.cue", "FILE \"t1.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n"
                              "FILE \"t2.bin\" BINARY\n  TRACK 02 AUDIO\n    INDEX 00 00:00:00\n    INDEX 01 00:02:00\n");
        if (open_image("two.cue")) {
                CHECK(toc_start(2) == 350 && toc_start(0xaa) == 500, "two files: track 2 at %d, lead-out %d", toc_start(2),
                      toc_start(0xaa));
                CHECK(data_byte(199) == 200, "two files: data track");
                /* INDEX 01 is 150 sectors into the file, also when INDEX 00 is at its start. */
                CHECK(raw_byte(350) == 152 && raw_byte(499) == (301 & 0xff), "two files: track 2 starts with %d", raw_byte(350));
                CHECK(raw_byte(200) == 2 && raw_byte(349) == 151, "two files: INDEX 00 holds %d", raw_byte(200));
        }
        /* An ISO. */
        {
                FILE *f = fopen(path("plain.iso").c_str(), "wb");
                uint8_t b[2048];
                for (int s = 0; s < 40; s++) {
                        memset(b, s, sizeof(b));
                        if (s == 16)
                                memcpy(b, "\1CD001\1", 7);
                        fwrite(b, sizeof(b), 1, f);
                }
                fclose(f);
        }
        if (open_image("plain.iso")) {
                uint8_t b[256];
                CHECK(toc_start(1) == 0 && toc_start(0xaa) == 40 && data_byte(39) == 39, "ISO");
                CHECK(image_atapi.readtoc_session(b, 0, sizeof(b)) == 12 && b[2] == 1 && b[3] == 1 && b[6] == 1 &&
                              be32(&b[8]) == 0,
                      "ISO: sessions");
        }
        image_close();
        CHECK(!remove(path("plain.iso").c_str()), "the reader keeps the ISO open");
        write_text("bad.cue", "FILE \"t1.bin\" BINARY\n  TRACK 01 MODE1/2048\n    INDEX 01 00:00:00\n  TRACK 03 AUDIO\n"
                              "    INDEX 01 00:01:00\n  TRACK 07 AUDIO\n");
        std::string p = path("bad.cue");
        CHECK(image_open((char *)p.c_str()) != 0, "a sheet with tracks missing was taken");
        image_close();
        CHECK(!remove(path("t1.bin").c_str()), "a sheet that was refused keeps its files open");
}

/* One entry of the raw TOC (READ TOC format 2) of a session: its PMIN:PSEC:PFRAME as an LBA, or -1. */
static int raw_toc(int session, int point, int *control = NULL) {
        uint8_t b[2048];
        int len = image_atapi.readtoc_raw(b, sizeof(b));
        if (((b[0] << 8) | b[1]) != len - 2)
                return -2;
        for (int p = 4; p + 11 <= len; p += 11)
                if (b[p] == session && b[p + 3] == point) {
                        if (control)
                                *control = b[p + 1];
                        return (point == 0xa0 || point == 0xa1) ? b[p + 8] : (b[p + 8] * 60 + b[p + 9]) * 75 + b[p + 10] - 150;
                }
        return -1;
}

static void check_two_sessions(const char *what, int lba2) {
        uint8_t b[256];
        int ctl = 0;
        CHECK(toc_start(1) == 0 && toc_start(2) == 100 && toc_start(3) == lba2 && toc_start(0xaa) == lba2 + 50,
              "%s: tracks at %d %d %d, lead-out %d", what, toc_start(1), toc_start(2), toc_start(3), toc_start(0xaa));
        CHECK(image_atapi.size() == (uint32_t)lba2 + 50, "%s: size %u", what, image_atapi.size());
        CHECK(image_atapi.readtoc_session(b, 0, sizeof(b)) == 12 && b[2] == 1 && b[3] == 2 && b[5] == 0x14 && b[6] == 3 &&
                      (int)be32(&b[8]) == lba2,
              "%s: last session %d, its first track %d at %u", what, b[3], b[6], be32(&b[8]));
        CHECK(image_atapi.readtoc_raw(b, sizeof(b)) == 4 + 11 * 9 && b[2] == 1 && b[3] == 2, "%s: raw TOC, sessions %d-%d", what,
              b[2], b[3]);
        CHECK(raw_toc(1, 0xa0) == 1 && raw_toc(1, 0xa1) == 2 && raw_toc(1, 0xa2) == 200, "%s: raw TOC of session 1: %d-%d, %d",
              what, raw_toc(1, 0xa0), raw_toc(1, 0xa1), raw_toc(1, 0xa2));
        CHECK(raw_toc(2, 0xa0) == 3 && raw_toc(2, 0xa1) == 3 && raw_toc(2, 0xa2) == lba2 + 50,
              "%s: raw TOC of session 2: %d-%d, %d", what, raw_toc(2, 0xa0), raw_toc(2, 0xa1), raw_toc(2, 0xa2));
        CHECK(raw_toc(1, 1) == 0 && raw_toc(1, 2, &ctl) == 100 && ctl == 0x10 && raw_toc(2, 3, &ctl) == lba2 && ctl == 0x14,
              "%s: raw TOC tracks", what);
        CHECK(raw_byte(0) == 0 && raw_byte(199) == 199, "%s: session 1", what);
        CHECK(raw_byte(200) == -1 && raw_byte(lba2 - 151) == -1, "%s: read the lead-out", what);
}

static void test_multisession() {
        write_bin("s1.bin", 200, 2352, 0);
        write_bin("s2.bin", 50, 2352, 77);
        /* As redumper writes them. */
        write_text("redump.cue", "REM SESSION 01\nFILE \"s1.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n"
                                 "  TRACK 02 AUDIO\n    INDEX 01 00:01:25\n"
                                 "REM LEAD-OUT 01:30:00\nREM SESSION 02\nREM LEAD-IN 01:00:00\nREM PREGAP 00:02:00\n"
                                 "FILE \"s2.bin\" BINARY\n  TRACK 03 MODE1/2352\n    INDEX 01 00:00:00\n");
        if (open_image("redump.cue")) {
                check_two_sessions("lengths", 11600);
                CHECK(data_byte(11600) == 77 && data_byte(11649) == 126, "session 2 holds %d", data_byte(11600));
        }
        /* The sizes are the standard ones when the sheet only says where a session starts; one file for all. */
        write_bin("all.bin", 250, 2352, 0);
        write_text("short.cue", "FILE \"all.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n  TRACK 02 AUDIO\n"
                                "    INDEX 01 00:01:25\n  REM SESSION 2\n  TRACK 03 MODE1/2352\n    INDEX 01 00:02:50\n");
        if (open_image("short.cue")) {
                check_two_sessions("defaults", 11600);
                CHECK(data_byte(11600) == 200, "session 2 holds %d", data_byte(11600));
        }
        /* A pregap in the file is not counted twice; a third session has a shorter lead-out before it. */
        write_text("three.cue", "FILE \"all.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n  REM SESSION 02\n"
                                "  TRACK 02 AUDIO\n    INDEX 00 00:00:10\n    INDEX 01 00:02:10\n  REM SESSION 03\n"
                                "  TRACK 03 AUDIO\n    INDEX 01 00:02:60\n");
        if (open_image("three.cue")) {
                CHECK(toc_start(2) == 10 + 11400 && toc_start(3) == 11410 + 50 + 6900, "three sessions: tracks at %d %d",
                      toc_start(2), toc_start(3));
                CHECK(raw_byte(11260) == 10 && raw_byte(11410) == 160 && raw_byte(18360) == 210, "three sessions: %d %d %d",
                      raw_byte(11260), raw_byte(11410), raw_byte(18360));
        }
        /* As IsoBuster writes them: the lead-out and lead-in are in the file, and the sheet gives positions. */
        write_bin("iso.bin", 200 + 11400 + 50, 2352, 0);
        write_text("isobuster.cue", "FILE \"iso.bin\" BINARY\r\n\r\nREM ORIGINAL MEDIA-TYPE: CD\r\n\r\n  REM SESSION 01\r\n"
                                    "    TRACK 01 AUDIO\r\n      INDEX 01 00:00:00\r\n         REM LBA: 0\r\n"
                                    "    TRACK 02 AUDIO\r\n      INDEX 01 00:01:25\r\n         REM MSF: 00:03:25 = LBA: 100\r\n"
                                    "\r\n  REM LEAD-OUT 00:02:50\r\n  REM SESSION 02\r\n    TRACK 03 MODE1/2352\r\n"
                                    "      INDEX 01 02:34:50\r\n         REM LBA: 11600\r\n");
        if (open_image("isobuster.cue")) {
                check_two_sessions("positions", 11600);
                CHECK(data_byte(11600) == (11600 & 0xff), "session 2 holds %d", data_byte(11600));
        }
        image_close();
}

/* The first byte of the audio heard next, or -1 when the drive plays nothing. */
static int heard() {
        static int16_t out[588 * 2];
        memset(out, 0xee, sizeof(out));
        image_audio_callback(out, 588 * 2);
        return ((uint8_t *)out)[0] == 0xee && ((uint8_t *)out)[2351] == 0xee ? -1 : ((uint8_t *)out)[0];
}

static uint32_t msf(int lba) { return ((lba + 150) / 4500) << 16 | (((lba + 150) / 75) % 60) << 8 | ((lba + 150) % 75); }

/* PLAY AUDIO (10) takes a block address and a length, PLAY AUDIO MSF two times. */
static void test_play() {
        uint8_t b[16];
        write_bin("play.bin", 200, 2352, 0);
        write_text("play.cue", "FILE \"play.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
                               "  TRACK 02 AUDIO\n    INDEX 01 00:01:25\n");
        if (!open_image("play.cue"))
                return;
        CHECK(!image_atapi.is_track_audio(99, 0) && image_atapi.is_track_audio(100, 0) && image_atapi.is_track_audio(199, 0),
              "which blocks are audio");
        CHECK(!image_atapi.is_track_audio(msf(99), 1) && image_atapi.is_track_audio(msf(100), 1) &&
                      image_atapi.is_track_audio(msf(199), 1),
              "which times are audio");
        CHECK(!image_atapi.is_track_audio(500, 0), "past the end of the disc");
        image_atapi.playaudio(msf(110), msf(112), 1);
        CHECK(image_atapi.status() == CD_STATUS_PLAYING, "not playing");
        CHECK(heard() == 110 && heard() == 111 && heard() == 0 && heard() == -1, "PLAY AUDIO MSF");
        image_atapi.playaudio(120, 2, 0);
        CHECK(image_atapi.getcurrentsubchannel(b, 0) == 0x11 && b[1] == 2 && be32(&b[3]) == 120, "playing track %d at %u, want 120",
              b[1], be32(&b[3]));
        image_atapi.getcurrentsubchannel(b, 1);
        CHECK(b[4] == 0 && b[5] == 3 && b[6] == 45, "playing at %d:%d:%d", b[4], b[5], b[6]);
        int first = heard(), second = heard();
        CHECK(first == 120 && second == 121, "PLAY AUDIO (10) of block 120 plays %d and %d", first, second);
        image_close();
}

int main(int argc, char **argv) {
        if (argc < 2) {
                fprintf(stdout, "usage: test-cd-image <scratch directory>\n");
                return 2;
        }
        dir = argv[1];
        test_single_session();
        test_multisession();
        test_play();
        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "CD images: all tests passed\n");
        return 0;
}
