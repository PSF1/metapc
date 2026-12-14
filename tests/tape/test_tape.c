/* The cassette recorder (src/devices/tape_deck.c): tape images decode to the
   pulses the ZX Spectrum ROM expects, and the deck plays, stops, winds and
   counts as a recorder does. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tape_deck.h"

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

#define SEG_LEN(img, i) ((img)->seg[i] & 0x7fffffffu)

static int near(uint32_t v, uint32_t want) { return v + want / 8 >= want && v <= want + want / 8; }

/* Reads the blocks back as the ROM's LD-BYTES does: pilot, two sync pulses,
   then two pulses per bit. Returns the number of blocks found. */
static int read_blocks(const tape_image_t *img, uint8_t out[][300], int out_len[], int max) {
        size_t i = 0;
        int n = 0;
        while (i < img->nseg && n < max) {
                int pilot = 0;
                while (i < img->nseg && near(SEG_LEN(img, i), 2168)) {
                        pilot++;
                        i++;
                }
                if (pilot < 256) {
                        i++;
                        continue;
                }
                if (i + 1 >= img->nseg || !near(SEG_LEN(img, i), 667) || !near(SEG_LEN(img, i + 1), 735))
                        return -1;
                i += 2;
                int len = 0, bits = 0;
                uint8_t byte = 0;
                while (i + 1 < img->nseg) {
                        uint32_t a = SEG_LEN(img, i), b = SEG_LEN(img, i + 1);
                        int bit;
                        if (near(a, 855) && near(b, 855))
                                bit = 0;
                        else if (near(a, 1710) && near(b, 1710))
                                bit = 1;
                        else
                                break;
                        i += 2;
                        byte = (byte << 1) | bit;
                        if (++bits == 8) {
                                if (len < 300)
                                        out[n][len++] = byte;
                                bits = 0;
                                byte = 0;
                        }
                }
                out_len[n++] = len;
        }
        return n;
}

/* A header and a data block, with their flag and checksum bytes. */
static size_t make_blocks(uint8_t *hdr, uint8_t *dat) {
        int i;
        uint8_t sum = 0;
        memset(hdr, 0, 19);
        hdr[1] = 3; /* Bytes */
        memcpy(hdr + 2, "SCREEN    ", 10);
        hdr[12] = 100;
        for (i = 0; i < 18; i++)
                sum ^= hdr[i];
        hdr[18] = sum;
        dat[0] = 0xff;
        sum = 0xff;
        for (i = 1; i <= 100; i++) {
                dat[i] = (uint8_t)(i * 37 + 5);
                sum ^= dat[i];
        }
        dat[101] = sum;
        return 102;
}

static size_t make_tap(uint8_t *tap) {
        uint8_t hdr[19], dat[102];
        size_t n = make_blocks(hdr, dat), p = 0;
        tap[p++] = 19;
        tap[p++] = 0;
        memcpy(tap + p, hdr, 19);
        p += 19;
        tap[p++] = n & 0xff;
        tap[p++] = n >> 8;
        memcpy(tap + p, dat, n);
        return p + n;
}

/* The same blocks as TZX standard speed blocks; pause 0 after the first = stop the tape. */
static size_t make_tzx(uint8_t *tzx, int stop_after_header) {
        uint8_t hdr[19], dat[102];
        size_t n = make_blocks(hdr, dat), p = 0;
        memcpy(tzx, "ZXTape!\x1a\x01\x14", 10);
        p = 10;
        tzx[p++] = 0x10;
        tzx[p++] = stop_after_header ? 0 : 0xe8; /* 1000 ms */
        tzx[p++] = stop_after_header ? 0 : 0x03;
        tzx[p++] = 19;
        tzx[p++] = 0;
        memcpy(tzx + p, hdr, 19);
        p += 19;
        tzx[p++] = 0x10;
        tzx[p++] = 0xe8;
        tzx[p++] = 0x03;
        tzx[p++] = n & 0xff;
        tzx[p++] = n >> 8;
        memcpy(tzx + p, dat, n);
        return p + n;
}

static void test_tap(void) {
        uint8_t tap[256], blocks[4][300];
        int lens[4];
        const char *err;
        size_t len = make_tap(tap);
        tape_image_t *img = tape_image_decode(tap, len, "game.tap", &err);
        CHECK(img, "TAP decode: %s", err);
        if (!img)
                return;
        int n = read_blocks(img, blocks, lens, 4);
        CHECK(n == 2, "TAP: %d blocks read back", n);
        CHECK(n >= 1 && lens[0] == 19 && !memcmp(blocks[0], tap + 2, 19), "TAP: header differs");
        CHECK(n >= 2 && lens[1] == 102 && !memcmp(blocks[1], tap + 23, 102), "TAP: data differs");
        CHECK(img->nblocks == 2 && !strcmp(img->blocks[0].name, "Bytes: SCREEN"), "TAP: block name '%s'",
              img->nblocks ? img->blocks[0].name : "");
        /* Header pilot 8063 pulses (5 s), data pilot 3223 (2 s), pauses of 1 s. */
        double seconds = (double)img->length / TAPE_RATE;
        CHECK(seconds > 9.0 && seconds < 10.5, "TAP: length %.2f s", seconds);
        tape_image_free(img);
}

static void test_tzx(void) {
        uint8_t tap[256], tzx[300];
        const char *err;
        size_t tap_len = make_tap(tap), tzx_len = make_tzx(tzx, 0);
        tape_image_t *a = tape_image_decode(tap, tap_len, "a.tap", &err);
        tape_image_t *b = tape_image_decode(tzx, tzx_len, "a.tzx", &err);
        CHECK(a && b, "TZX decode: %s", err);
        if (a && b) {
                CHECK(a->nseg == b->nseg && a->length == b->length && !memcmp(a->seg, b->seg, a->nseg * 4),
                      "TZX and TAP of the same blocks differ (%u/%u segments)", (unsigned)a->nseg, (unsigned)b->nseg);
                CHECK(b->nstops == 0, "TZX: %u stops", (unsigned)b->nstops);
        }
        tape_image_free(a);
        tape_image_free(b);

        tzx_len = make_tzx(tzx, 1);
        b = tape_image_decode(tzx, tzx_len, "b.tzx", &err);
        CHECK(b && b->nstops == 1, "TZX with pause 0: stop mark expected");
        tape_image_free(b);

        tzx[8] = 2;
        b = tape_image_decode(tzx, tzx_len, "c.tzx", &err);
        CHECK(!b, "TZX version 2 accepted");
        tape_image_free(b);
        b = tape_image_decode(tzx, 40, "d.tzx", &err);
        CHECK(!b, "cut TZX accepted");
        tape_image_free(b);
}

static void put16(uint8_t *p, uint32_t v) {
        p[0] = v;
        p[1] = v >> 8;
}

static void put32(uint8_t *p, uint32_t v) {
        put16(p, v);
        put16(p + 2, v >> 16);
}

static void test_wav(void) {
        /* 44100 Hz, 16 bit mono: a 1 kHz square wave, 0.1 s. */
        int rate = 44100, n = 4410, i;
        size_t len = 44 + n * 2;
        uint8_t *w = calloc(1, len);
        memcpy(w, "RIFF", 4);
        put32(w + 4, len - 8);
        memcpy(w + 8, "WAVEfmt ", 8);
        put32(w + 16, 16);
        put16(w + 20, 1);
        put16(w + 22, 1);
        put32(w + 24, rate);
        put32(w + 28, rate * 2);
        put16(w + 32, 2);
        put16(w + 34, 16);
        memcpy(w + 36, "data", 4);
        put32(w + 40, n * 2);
        for (i = 0; i < n; i++)
                put16(w + 44 + 2 * i, (uint16_t)(((i * 2000 / rate) & 1) ? -12000 : 12000));
        const char *err;
        tape_image_t *img = tape_image_decode(w, len, "x.wav", &err);
        CHECK(img, "WAV decode: %s", err);
        if (img) {
                /* 200 half periods of 1750 ticks (0.5 ms at 3.5 MHz). */
                CHECK(img->nseg >= 199 && img->nseg <= 201, "WAV: %u segments", (unsigned)img->nseg);
                int bad = 0;
                for (i = 1; i + 1 < (int)img->nseg; i++)
                        if (SEG_LEN(img, i) < 1650 || SEG_LEN(img, i) > 1850)
                                bad++;
                CHECK(!bad, "WAV: %d half periods off", bad);
                CHECK(llabs((long long)img->length - TAPE_RATE / 10) < 100, "WAV: length %llu", (unsigned long long)img->length);
        }
        tape_image_free(img);
        free(w);
}

static void test_deck(void) {
        uint8_t tzx[300];
        const char *err;
        tape_status_t st;
        size_t len = make_tzx(tzx, 1);
        tape_image_t *img = tape_image_decode(tzx, len, "deck.tzx", &err);
        if (!img) {
                CHECK(0, "deck image: %s", err);
                return;
        }
        uint64_t stop = img->stops[0], length = img->length;
        tape_deck_insert(img, "deck.tzx");

        /* Stopped: nothing moves and the line is low. */
        CHECK(tape_deck_sample(TAPE_RATE) == 0, "stopped deck gives a signal");
        CHECK(!tape_deck_signal(), "stopped deck says it gives a signal");
        tape_deck_get_status(&st);
        CHECK(st.loaded && st.pos == 0 && st.counter == 0 && st.block == 1, "fresh deck: pos %llu counter %d block %d",
              (unsigned long long)st.pos, st.counter, st.block);

        /* Play: the signal changes, and the deck stops by itself at the stop mark. */
        tape_deck_play();
        CHECK(tape_deck_signal(), "playing deck gives no signal");
        int edges = 0, last = tape_deck_sample(0), k;
        for (k = 0; k < 20000; k++) {
                int l = tape_deck_sample(1000);
                edges += l != last;
                last = l;
        }
        tape_deck_get_status(&st);
        CHECK(edges > 1000, "playing: %d edges", edges);
        CHECK(st.mode == TAPE_MODE_STOP && st.pos == stop, "stop mark: mode %d pos %llu want %llu", st.mode,
              (unsigned long long)st.pos, (unsigned long long)stop);
        CHECK(!tape_deck_signal(), "deck stopped at the mark gives a signal");

        /* Pause holds the tape; play goes on past the mark. */
        tape_deck_play();
        tape_deck_pause();
        tape_deck_sample(TAPE_RATE);
        tape_deck_get_status(&st);
        CHECK(st.pos == stop && st.paused, "paused deck moved");
        CHECK(!tape_deck_signal(), "paused deck gives a signal");
        tape_deck_pause();
        tape_deck_sample(TAPE_RATE / 2);
        tape_deck_get_status(&st);
        CHECK(st.pos == stop + TAPE_RATE / 2, "play after pause: pos %llu", (unsigned long long)st.pos);
        CHECK(st.block == 2 && !strncmp(st.block_name, "Data", 4), "block %d '%s'", st.block, st.block_name);

        /* The counter goes up as the tape plays; reset it and wind forward to the end. */
        int before = st.counter;
        tape_deck_reset_counter();
        tape_deck_get_status(&st);
        CHECK(before > 0 && st.counter == 0, "counter %d then %d after reset", before, st.counter);
        tape_deck_ffwd();
        tape_deck_sample(TAPE_RATE * 10);
        tape_deck_get_status(&st);
        CHECK(st.mode == TAPE_MODE_STOP && st.pos == length, "fast forward to the end: pos %llu of %llu",
              (unsigned long long)st.pos, (unsigned long long)length);
        CHECK(st.counter > 0 && st.counter < 100, "counter at the end %d", st.counter);

        /* Rewinding past the reset point counts down through 999. */
        tape_deck_rewind();
        tape_deck_sample(TAPE_RATE);
        tape_deck_get_status(&st);
        CHECK(st.mode == TAPE_MODE_STOP && st.pos == 0, "rewind to the start: pos %llu", (unsigned long long)st.pos);
        CHECK(st.counter > 900, "counter after rewinding past 000: %d", st.counter);

        tape_deck_reset_counter();
        tape_deck_eject();
        tape_deck_get_status(&st);
        CHECK(!st.loaded && st.path[0] == 0, "eject");
        tape_deck_play();
        CHECK(tape_deck_sample(TAPE_RATE) == 0, "empty deck gives a signal");
        CHECK(!tape_deck_signal(), "empty deck says it gives a signal");
}

/* A tape the configuration names that is not there: the deck is empty, but the configuration keeps
   naming it until another tape goes in or the deck is emptied. */
static void test_missing(void) {
        uint8_t tzx[300];
        const char *err;
        tape_status_t st;
        tape_image_t *img;

        CHECK(tape_deck_load("no such tape.tzx") != NULL, "a missing tape loads");
        tape_deck_set_missing("no such tape.tzx");
        tape_deck_get_status(&st);
        CHECK(!st.loaded && !strcmp(tape_deck_path(), ""), "missing tape: the deck is not empty");
        CHECK(!strcmp(tape_deck_configured_path(), "no such tape.tzx"), "missing tape forgotten: '%s'",
              tape_deck_configured_path());

        img = tape_image_decode(tzx, make_tzx(tzx, 1), "other.tzx", &err);
        tape_deck_insert(img, "other.tzx");
        CHECK(!strcmp(tape_deck_configured_path(), "other.tzx"), "another tape in: '%s'", tape_deck_configured_path());

        tape_deck_set_missing("no such tape.tzx");
        CHECK(!strcmp(tape_deck_configured_path(), "other.tzx"), "a tape in the deck is what the configuration names");
        tape_deck_eject();
        CHECK(!strcmp(tape_deck_configured_path(), ""), "ejected: '%s'", tape_deck_configured_path());

        tape_deck_set_missing("no such tape.tzx");
        tape_deck_eject();
        CHECK(!strcmp(tape_deck_configured_path(), ""), "emptied deck still names the missing tape");
}

int main(void) {
        test_tap();
        test_tzx();
        test_wav();
        test_deck();
        test_missing();
        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "tape: all tests passed\n");
        return 0;
}
