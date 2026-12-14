/* The virtual cassette recorder (see tape_deck.h).

   A tape image is decoded once into a list of pulses ("segments": a level
   and a length in 3.5 MHz ticks), so the deck can wind both ways and know
   where it is. Formats:
   - TAP: the ZX Spectrum ROM's blocks, played with the ROM's timings.
   - TZX: the data blocks (standard, turbo, pure tone, pulses, pure data,
     direct recording), pauses, loops, "stop the tape" and signal level.
   - PZX: PULS, DATA, PAUS, BRWS and STOP blocks.
   - WAV: 8 or 16 bit PCM, read as a square wave with hysteresis. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tape_deck.h"

#ifndef TAPE_DECK_TEST
#include "ibm.h"
#define TAPE_LOG(...) pclog(__VA_ARGS__)
#else
#define TAPE_LOG(...) fprintf(stderr, __VA_ARGS__)
#endif

#define SEG_LEVEL 0x80000000u
#define SEG_MAX 0x7fffffffu
#define MS (TAPE_RATE / 1000)

/* Winding speed of rewind and fast forward, in times the playing speed. */
#define WIND_SPEED 40.0

/* The turns counter follows the take-up reel: compact cassette speed
   4.76 cm/s, an 11 mm hub, 16 um thick tape (between C60 and C90) and a
   counter that moves one unit every two turns. */
#define TAPE_SPEED 0.0476
#define HUB_RADIUS 0.011
#define TAPE_THICKNESS 16e-6
#define COUNTER_GEAR 0.5

/* ---------------------------------------------------------------- decoding */

static int grow(void **p, size_t *alloc, size_t need, size_t size) {
        if (need <= *alloc)
                return 1;
        size_t n = *alloc ? *alloc * 2 : 1024;
        while (n < need)
                n *= 2;
        void *q = realloc(*p, n * size);
        if (!q)
                return 0;
        *p = q;
        *alloc = n;
        return 1;
}

/* Appends len ticks of a level, merged with the last segment if it has the same level. */
static void emit(tape_image_t *img, int level, uint64_t len) {
        while (len) {
                uint32_t chunk = len > SEG_MAX ? SEG_MAX : (uint32_t)len;
                if (img->nseg && ((img->seg[img->nseg - 1] & SEG_LEVEL) != 0) == (level != 0) &&
                    (img->seg[img->nseg - 1] & SEG_MAX) + (uint64_t)chunk <= SEG_MAX) {
                        img->seg[img->nseg - 1] += chunk;
                } else {
                        if (!grow((void **)&img->seg, &img->seg_alloc, img->nseg + 1, sizeof(uint32_t)))
                                return;
                        img->seg[img->nseg++] = chunk | (level ? SEG_LEVEL : 0);
                }
                img->length += chunk;
                len -= chunk;
        }
}

/* A pulse at the current level; the level changes at its end. */
static void pulse(tape_image_t *img, uint32_t len) {
        emit(img, img->level, len);
        img->level ^= 1;
}

/* A pause: the last pulse gets an edge at its end (1 ms of the other level
   if it was low), then the line stays low. */
static void pause_ms(tape_image_t *img, uint32_t ms) {
        uint64_t ticks = (uint64_t)ms * MS;
        if (!ticks)
                return;
        if (img->nseg && !(img->seg[img->nseg - 1] & SEG_LEVEL) && ticks > MS) {
                emit(img, 1, MS);
                ticks -= MS;
        }
        emit(img, 0, ticks);
        img->level = 1;
}

static void add_stop(tape_image_t *img) {
        if (img->nstops && img->stops[img->nstops - 1] == img->length)
                return;
        if (grow((void **)&img->stops, &img->stops_alloc, img->nstops + 1, sizeof(uint64_t)))
                img->stops[img->nstops++] = img->length;
}

static void add_block(tape_image_t *img, const char *name) {
        if (!grow((void **)&img->blocks, &img->blocks_alloc, img->nblocks + 1, sizeof(tape_block_t)))
                return;
        tape_block_t *b = &img->blocks[img->nblocks++];
        b->pos = img->length;
        snprintf(b->name, sizeof(b->name), "%s", name);
}

/* Names a block from its contents: a ZX Spectrum header gives the file name. */
static void name_data_block(tape_image_t *img, const uint8_t *data, uint32_t len) {
        static const char *types[] = {"Program", "Number array", "Character array", "Bytes"};
        char name[64];
        if (len == 19 && data[0] == 0 && data[1] <= 3) {
                char file[11];
                int i;
                for (i = 0; i < 10; i++)
                        file[i] = (data[2 + i] >= 32 && data[2 + i] < 127) ? data[2 + i] : '?';
                file[10] = 0;
                for (i = 9; i >= 0 && file[i] == ' '; i--)
                        file[i] = 0;
                snprintf(name, sizeof(name), "%s: %s", types[data[1]], file);
        } else if (len && data[0] == 0xff)
                snprintf(name, sizeof(name), "Data, %u bytes", len >= 2 ? len - 2 : 0);
        else
                snprintf(name, sizeof(name), "Block, %u bytes", len);
        add_block(img, name);
}

static void data_bits(tape_image_t *img, const uint8_t *data, uint32_t len, int used_bits, uint32_t zero, uint32_t one) {
        uint32_t i;
        for (i = 0; i < len; i++) {
                int bits = (i == len - 1) ? used_bits : 8;
                int b;
                for (b = 0; b < bits; b++) {
                        uint32_t p = (data[i] & (0x80 >> b)) ? one : zero;
                        pulse(img, p);
                        pulse(img, p);
                }
        }
}

/* A block as the ZX Spectrum ROM saves it (or with turbo timings). */
static void standard_block(tape_image_t *img, const uint8_t *data, uint32_t len, uint32_t pilot, uint32_t sync1,
                           uint32_t sync2, uint32_t zero, uint32_t one, uint32_t pilot_count, int used_bits, uint32_t pause) {
        uint32_t i;
        name_data_block(img, data, len);
        for (i = 0; i < pilot_count; i++)
                pulse(img, pilot);
        pulse(img, sync1);
        pulse(img, sync2);
        data_bits(img, data, len, used_bits, zero, one);
        pause_ms(img, pause);
}

static uint32_t rd16(const uint8_t *p) { return p[0] | (p[1] << 8); }
static uint32_t rd24(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16); }
static uint32_t rd32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }

static int is_tap(const uint8_t *data, size_t len) {
        size_t p = 0;
        if (len < 2)
                return 0;
        while (p + 2 <= len) {
                uint32_t n = rd16(data + p);
                if (!n || p + 2 + n > len)
                        return 0;
                p += 2 + n;
        }
        return p == len;
}

static const char *decode_tap(tape_image_t *img, const uint8_t *data, size_t len) {
        size_t p = 0;
        while (p + 2 <= len) {
                uint32_t n = rd16(data + p);
                const uint8_t *d = data + p + 2;
                standard_block(img, d, n, 2168, 667, 735, 855, 1710, d[0] < 128 ? 8063 : 3223, 8, 1000);
                p += 2 + n;
        }
        return NULL;
}

static const char *decode_tzx(tape_image_t *img, const uint8_t *data, size_t len) {
        size_t p = 10;
        size_t loop_p = 0;
        int loop_count = 0;
        char group[64] = "";

#define NEED(n)                                                                                                                  \
        do {                                                                                                                     \
                if (p + (n) > len)                                                                                               \
                        return "The TZX file is cut short";                                                                    \
        } while (0)

        if (data[8] != 1)
                return "Unsupported TZX version";
        img->level = 0;
        while (p < len) {
                int id = data[p++];
                switch (id) {
                case 0x10: { /* standard speed data */
                        NEED(4);
                        uint32_t pause = rd16(data + p), n = rd16(data + p + 2);
                        NEED(4 + n);
                        if (n)
                                standard_block(img, data + p + 4, n, 2168, 667, 735, 855, 1710,
                                               data[p + 4] < 128 ? 8063 : 3223, 8, pause);
                        else
                                pause_ms(img, pause);
                        if (!pause)
                                add_stop(img);
                        p += 4 + n;
                        break;
                }
                case 0x11: { /* turbo speed data */
                        NEED(18);
                        const uint8_t *h = data + p;
                        uint32_t n = rd24(h + 15);
                        NEED(18 + n);
                        if (n)
                                standard_block(img, h + 18, n, rd16(h), rd16(h + 2), rd16(h + 4), rd16(h + 6), rd16(h + 8),
                                               rd16(h + 10), h[12] ? h[12] : 8, rd16(h + 13));
                        if (!rd16(h + 13))
                                add_stop(img);
                        p += 18 + n;
                        break;
                }
                case 0x12: { /* pure tone */
                        NEED(4);
                        uint32_t l = rd16(data + p), c = rd16(data + p + 2), i;
                        for (i = 0; i < c; i++)
                                pulse(img, l);
                        p += 4;
                        break;
                }
                case 0x13: { /* pulse sequence */
                        NEED(1);
                        int n = data[p], i;
                        NEED(1 + 2 * n);
                        for (i = 0; i < n; i++)
                                pulse(img, rd16(data + p + 1 + 2 * i));
                        p += 1 + 2 * n;
                        break;
                }
                case 0x14: { /* pure data */
                        NEED(10);
                        const uint8_t *h = data + p;
                        uint32_t n = rd24(h + 7);
                        NEED(10 + n);
                        if (n) {
                                name_data_block(img, h + 10, n);
                                data_bits(img, h + 10, n, h[4] ? h[4] : 8, rd16(h), rd16(h + 2));
                        }
                        pause_ms(img, rd16(h + 5));
                        if (!rd16(h + 5))
                                add_stop(img);
                        p += 10 + n;
                        break;
                }
                case 0x15: { /* direct recording */
                        NEED(8);
                        const uint8_t *h = data + p;
                        uint32_t tps = rd16(h), n = rd24(h + 5), i;
                        int used = h[4] ? h[4] : 8, last = 0;
                        NEED(8 + n);
                        add_block(img, "Direct recording");
                        for (i = 0; i < n; i++) {
                                int bits = (i == n - 1) ? used : 8, b;
                                for (b = 0; b < bits; b++) {
                                        last = (h[8 + i] >> (7 - b)) & 1;
                                        emit(img, last, tps);
                                }
                        }
                        img->level = !last;
                        pause_ms(img, rd16(h + 2));
                        p += 8 + n;
                        break;
                }
                case 0x20: /* pause or stop the tape */
                        NEED(2);
                        if (rd16(data + p))
                                pause_ms(img, rd16(data + p));
                        else
                                add_stop(img);
                        p += 2;
                        break;
                case 0x21: /* group start */
                        NEED(1);
                        NEED(1 + data[p]);
                        snprintf(group, sizeof(group), "%.*s", data[p], (const char *)data + p + 1);
                        add_block(img, group);
                        p += 1 + data[p];
                        break;
                case 0x22: /* group end */
                case 0x27: /* return from sequence */
                        break;
                case 0x23: /* jump */
                        NEED(2);
                        TAPE_LOG("Tape: TZX jump blocks are not supported, ignored\n");
                        p += 2;
                        break;
                case 0x24: /* loop start */
                        NEED(2);
                        loop_count = rd16(data + p);
                        p += 2;
                        loop_p = p;
                        break;
                case 0x25: /* loop end */
                        if (loop_count > 1) {
                                loop_count--;
                                p = loop_p;
                        } else
                                loop_count = 0;
                        break;
                case 0x26: /* call sequence */
                        NEED(2);
                        TAPE_LOG("Tape: TZX call sequences are not supported, ignored\n");
                        p += 2 + 2 * rd16(data + p);
                        break;
                case 0x28: /* select block */
                case 0x32: /* archive info */
                        NEED(2);
                        p += 2 + rd16(data + p);
                        break;
                case 0x2a: /* stop the tape if in 48K mode */
                        NEED(4);
                        add_stop(img);
                        p += 4 + rd32(data + p);
                        break;
                case 0x2b: /* set signal level */
                        NEED(5);
                        /* The level the line has now: the next pulse starts with an edge. */
                        img->level = !data[p + 4];
                        p += 4 + rd32(data + p);
                        break;
                case 0x30: /* text description */
                        NEED(1);
                        p += 1 + data[p];
                        break;
                case 0x31: /* message */
                        NEED(2);
                        p += 2 + data[p + 1];
                        break;
                case 0x33: /* hardware type */
                        NEED(1);
                        p += 1 + 3 * data[p];
                        break;
                case 0x34: /* emulation info */
                        p += 8;
                        break;
                case 0x35: /* custom info */
                        NEED(20);
                        p += 20 + rd32(data + p + 16);
                        break;
                case 0x40: /* snapshot */
                        NEED(4);
                        p += 4 + rd24(data + p + 1);
                        break;
                case 0x5a: /* glue of two files */
                        p += 9;
                        break;
                default: /* 0x16, 0x17, 0x18 (CSW), 0x19 (generalized data) and later blocks: a 32-bit length */
                        NEED(4);
                        TAPE_LOG("Tape: TZX block %02X is not supported, skipped\n", id);
                        p += 4 + rd32(data + p);
                        break;
                }
        }
#undef NEED
        return NULL;
}

static const char *decode_pzx(tape_image_t *img, const uint8_t *data, size_t len) {
        size_t p = 0;
        char name[64] = "";
        int in_puls = 0, numbered = 0;
        while (p + 8 <= len) {
                const uint8_t *tag = data + p;
                uint32_t size = rd32(data + p + 4);
                const uint8_t *b = data + p + 8;
                if (p + 8 + size > len)
                        return "The PZX file is cut short";
                if (!memcmp(tag, "PZXT", 4)) {
                        if (size < 2 || b[0] != 1)
                                return "Unsupported PZX version";
                } else if (!memcmp(tag, "PULS", 4)) {
                        uint32_t q = 0;
                        if (!in_puls) {
                                if (!name[0])
                                        snprintf(name, sizeof(name), "Block %d", ++numbered);
                                add_block(img, name);
                                name[0] = 0;
                        }
                        img->level = 0;
                        while (q + 2 <= size) {
                                uint32_t count = 1, duration = rd16(b + q);
                                q += 2;
                                if (duration > 0x8000) {
                                        count = duration & 0x7fff;
                                        if (q + 2 > size)
                                                break;
                                        duration = rd16(b + q);
                                        q += 2;
                                }
                                if (duration >= 0x8000) {
                                        if (q + 2 > size)
                                                break;
                                        duration = ((duration & 0x7fff) << 16) | rd16(b + q);
                                        q += 2;
                                }
                                while (count--)
                                        pulse(img, duration);
                        }
                } else if (!memcmp(tag, "DATA", 4)) {
                        if (size < 8)
                                return "Bad PZX DATA block";
                        uint32_t bits = rd32(b) & 0x7fffffff, tail = rd16(b + 4), i;
                        int p0 = b[6], p1 = b[7];
                        const uint8_t *s0 = b + 8, *s1 = b + 8 + 2 * p0, *d = b + 8 + 2 * (p0 + p1);
                        if (8 + 2 * (p0 + p1) + (bits + 7) / 8 > size)
                                return "Bad PZX DATA block";
                        if (!in_puls) {
                                if (!name[0])
                                        snprintf(name, sizeof(name), "Block %d", ++numbered);
                                add_block(img, name);
                                name[0] = 0;
                        }
                        img->level = rd32(b) >> 31;
                        for (i = 0; i < bits; i++) {
                                int bit = (d[i >> 3] >> (7 - (i & 7))) & 1, k;
                                const uint8_t *s = bit ? s1 : s0;
                                for (k = 0; k < (bit ? p1 : p0); k++)
                                        pulse(img, rd16(s + 2 * k));
                        }
                        if (tail)
                                pulse(img, tail);
                } else if (!memcmp(tag, "PAUS", 4)) {
                        if (size >= 4) {
                                uint32_t v = rd32(b);
                                emit(img, v >> 31, v & 0x7fffffff);
                                img->level = !(v >> 31);
                        }
                } else if (!memcmp(tag, "BRWS", 4)) {
                        snprintf(name, sizeof(name), "%.*s", (int)size, (const char *)b);
                } else if (!memcmp(tag, "STOP", 4)) {
                        add_stop(img);
                }
                in_puls = !memcmp(tag, "PULS", 4) || !memcmp(tag, "DATA", 4);
                p += 8 + size;
        }
        return NULL;
}

static const char *decode_wav(tape_image_t *img, const uint8_t *data, size_t len) {
        size_t p = 12;
        int channels = 0, bits = 0, format = 0;
        uint32_t rate = 0;
        const uint8_t *samples = NULL;
        size_t nbytes = 0;
        while (p + 8 <= len) {
                uint32_t size = rd32(data + p + 4);
                const uint8_t *c = data + p + 8;
                if (size > len - p - 8)
                        size = len - p - 8;
                if (!memcmp(data + p, "fmt ", 4) && size >= 16) {
                        format = rd16(c);
                        channels = rd16(c + 2);
                        rate = rd32(c + 4);
                        bits = rd16(c + 14);
                } else if (!memcmp(data + p, "data", 4)) {
                        samples = c;
                        nbytes = size;
                }
                p += 8 + size + (size & 1);
        }
        if (!samples || !rate || !channels)
                return "Not a usable WAV file";
        if ((format != 1 && format != 0xfffe) || (bits != 8 && bits != 16))
                return "Only 8 and 16 bit PCM WAV files can be used";

        size_t frame = channels * (bits / 8), n = nbytes / frame, i;
        if (!n)
                return "The WAV file has no samples";
#define SAMPLE(i) (bits == 8 ? ((int)samples[(i) * frame] - 128) * 256 : (int16_t)rd16(samples + (i) * frame))
        /* Hysteresis around the mean, an eighth of the peak. */
        double mean = 0;
        int peak = 0;
        for (i = 0; i < n; i++)
                mean += SAMPLE(i);
        mean /= n;
        for (i = 0; i < n; i++) {
                int d = abs(SAMPLE(i) - (int)mean);
                if (d > peak)
                        peak = d;
        }
        int thr = peak / 8 > 64 ? peak / 8 : 64;
        int level = SAMPLE(0) > mean;
        size_t start = 0;
        add_block(img, "WAV recording");
        for (i = 1; i <= n; i++) {
                int nl = level;
                if (i < n) {
                        int s = SAMPLE(i) - (int)mean;
                        if (s > thr)
                                nl = 1;
                        else if (s < -thr)
                                nl = 0;
                }
                if (nl != level || i == n) {
                        uint64_t t0 = (uint64_t)((double)start * TAPE_RATE / rate + 0.5);
                        uint64_t t1 = (uint64_t)((double)i * TAPE_RATE / rate + 0.5);
                        emit(img, level, t1 - t0);
                        level = nl;
                        start = i;
                }
        }
#undef SAMPLE
        return NULL;
}

void tape_image_free(tape_image_t *img) {
        if (!img)
                return;
        free(img->seg);
        free(img->stops);
        free(img->blocks);
        free(img);
}

static int has_extension(const char *name, const char *ext) {
        size_t n = name ? strlen(name) : 0, e = strlen(ext);
        if (n < e)
                return 0;
        for (size_t i = 0; i < e; i++) {
                char c = name[n - e + i];
                if (c >= 'A' && c <= 'Z')
                        c += 32;
                if (c != ext[i])
                        return 0;
        }
        return 1;
}

tape_image_t *tape_image_decode(const uint8_t *data, size_t len, const char *name, const char **error) {
        tape_image_t *img = calloc(1, sizeof(tape_image_t));
        const char *err = NULL;
        if (!img) {
                *error = "Out of memory";
                return NULL;
        }
        if (len >= 10 && !memcmp(data, "ZXTape!\x1a", 8))
                err = decode_tzx(img, data, len);
        else if (len >= 8 && !memcmp(data, "PZXT", 4))
                err = decode_pzx(img, data, len);
        else if (len >= 12 && !memcmp(data, "RIFF", 4) && !memcmp(data + 8, "WAVE", 4))
                err = decode_wav(img, data, len);
        else if (is_tap(data, len) || (has_extension(name, ".tap") && len >= 2))
                err = is_tap(data, len) ? decode_tap(img, data, len) : "The TAP file is damaged";
        else
                err = "Unknown tape image format (TAP, TZX, PZX and WAV can be used)";
        if (!err && !img->length)
                err = "The tape image is empty";
        if (err) {
                tape_image_free(img);
                *error = err;
                return NULL;
        }
        *error = NULL;
        return img;
}

/* ---------------------------------------------------------------- the deck */

static struct {
        tape_image_t *img;
        char path[512];
        char missing[512]; /* tape_deck_set_missing */
        int mode, paused;
        size_t idx;   /* current segment */
        uint32_t off; /* ticks into it */
        uint64_t pos;
        double frac;
        double counter_ref;
} deck;

/* The UI thread and the emulation thread both use the deck; the emulation
   thread does so on every port read, so the lock is a spinlock. */
static char deck_lock_flag;

static void deck_lock(void) {
        while (__atomic_test_and_set(&deck_lock_flag, __ATOMIC_ACQUIRE))
                ;
}

static void deck_unlock(void) { __atomic_clear(&deck_lock_flag, __ATOMIC_RELEASE); }

static uint32_t seg_len(size_t i) { return deck.img->seg[i] & SEG_MAX; }

static void forward(uint64_t n) {
        while (n && deck.idx < deck.img->nseg) {
                uint64_t rem = seg_len(deck.idx) - deck.off;
                if (n < rem) {
                        deck.off += (uint32_t)n;
                        deck.pos += n;
                        return;
                }
                deck.pos += rem;
                n -= rem;
                deck.idx++;
                deck.off = 0;
        }
}

static void backward(uint64_t n) {
        while (n && deck.pos) {
                if (deck.off == 0) {
                        deck.idx--;
                        deck.off = seg_len(deck.idx);
                }
                uint64_t back = n < deck.off ? n : deck.off;
                deck.off -= (uint32_t)back;
                deck.pos -= back;
                n -= back;
        }
}

/* The first stop mark after the position, or the end of the tape. */
static uint64_t next_stop(void) {
        size_t lo = 0, hi = deck.img->nstops;
        while (lo < hi) {
                size_t mid = (lo + hi) / 2;
                if (deck.img->stops[mid] <= deck.pos)
                        lo = mid + 1;
                else
                        hi = mid;
        }
        return lo < deck.img->nstops ? deck.img->stops[lo] : deck.img->length;
}

static double reel_turns(uint64_t pos) {
        double length = (double)pos / TAPE_RATE * TAPE_SPEED;
        double r = sqrt(HUB_RADIUS * HUB_RADIUS + length * TAPE_THICKNESS / M_PI);
        return (r - HUB_RADIUS) / TAPE_THICKNESS;
}

static void set_mode(int mode) {
        deck.mode = deck.img ? mode : TAPE_MODE_STOP;
        deck.frac = 0;
}

int tape_deck_sample(double ticks) {
        int level = 0;
        deck_lock();
        if (deck.img && deck.mode != TAPE_MODE_STOP && ticks > 0 && !(deck.mode == TAPE_MODE_PLAY && deck.paused)) {
                deck.frac += deck.mode == TAPE_MODE_PLAY ? ticks : ticks * WIND_SPEED;
                uint64_t n = (uint64_t)deck.frac;
                deck.frac -= (double)n;
                if (deck.mode == TAPE_MODE_PLAY) {
                        uint64_t stop = next_stop();
                        if (n >= stop - deck.pos) {
                                forward(stop - deck.pos);
                                set_mode(TAPE_MODE_STOP);
                        } else
                                forward(n);
                } else if (deck.mode == TAPE_MODE_FFWD) {
                        if (n >= deck.img->length - deck.pos) {
                                forward(deck.img->length - deck.pos);
                                set_mode(TAPE_MODE_STOP);
                        } else
                                forward(n);
                } else {
                        if (n >= deck.pos) {
                                backward(deck.pos);
                                set_mode(TAPE_MODE_STOP);
                        } else
                                backward(n);
                }
        }
        if (deck.img && deck.mode == TAPE_MODE_PLAY && !deck.paused && deck.idx < deck.img->nseg)
                level = (deck.img->seg[deck.idx] & SEG_LEVEL) ? 1 : 0;
        deck_unlock();
        return level;
}

int tape_deck_signal(void) {
        int on;
        deck_lock();
        on = deck.img && deck.mode == TAPE_MODE_PLAY && !deck.paused && deck.idx < deck.img->nseg;
        deck_unlock();
        return on;
}

void tape_deck_insert(tape_image_t *img, const char *path) {
        tape_image_t *old;
        deck_lock();
        old = deck.img;
        deck.img = img;
        snprintf(deck.path, sizeof(deck.path), "%s", img ? path : "");
        deck.missing[0] = 0;
        deck.mode = TAPE_MODE_STOP;
        deck.paused = 0;
        deck.idx = 0;
        deck.off = 0;
        deck.pos = 0;
        deck.frac = 0;
        deck.counter_ref = 0;
        deck_unlock();
        tape_image_free(old);
}

const char *tape_deck_load(const char *path) {
        FILE *f = fopen(path, "rb");
        uint8_t *data;
        long len;
        const char *err;
        tape_image_t *img;

        if (!f)
                return "Cannot open the tape image";
        fseek(f, 0, SEEK_END);
        len = ftell(f);
        fseek(f, 0, SEEK_SET);
        if (len <= 0 || len > 512L * 1024 * 1024) {
                fclose(f);
                return "The tape image is empty or too big";
        }
        data = malloc(len);
        if (!data || fread(data, 1, len, f) != (size_t)len) {
                free(data);
                fclose(f);
                return "Cannot read the tape image";
        }
        fclose(f);
        img = tape_image_decode(data, len, path, &err);
        free(data);
        if (!img) {
                TAPE_LOG("Tape: cannot load %s: %s\n", path, err);
                return err;
        }
        TAPE_LOG("Tape: %s, %u segments, %.1f s, %u blocks, %u stops\n", path, (unsigned)img->nseg,
                 (double)img->length / TAPE_RATE, (unsigned)img->nblocks, (unsigned)img->nstops);
        tape_deck_insert(img, path);
        return NULL;
}

void tape_deck_eject(void) { tape_deck_insert(NULL, ""); }

void tape_deck_reset(void) { tape_deck_eject(); }

void tape_deck_play(void) {
        deck_lock();
        set_mode(TAPE_MODE_PLAY);
        deck_unlock();
}

void tape_deck_stop(void) {
        deck_lock();
        set_mode(TAPE_MODE_STOP);
        deck.paused = 0;
        deck_unlock();
}

void tape_deck_pause(void) {
        deck_lock();
        deck.paused = !deck.paused;
        deck_unlock();
}

void tape_deck_rewind(void) {
        deck_lock();
        set_mode(TAPE_MODE_REWIND);
        deck_unlock();
}

void tape_deck_ffwd(void) {
        deck_lock();
        set_mode(TAPE_MODE_FFWD);
        deck_unlock();
}

void tape_deck_reset_counter(void) {
        deck_lock();
        deck.counter_ref = reel_turns(deck.pos) * COUNTER_GEAR;
        deck_unlock();
}

void tape_deck_get_status(tape_status_t *st) {
        memset(st, 0, sizeof(*st));
        deck_lock();
        st->loaded = deck.img != NULL;
        st->mode = deck.mode;
        st->paused = deck.paused;
        st->pos = deck.pos;
        st->reel_turns = reel_turns(deck.pos);
        double units = floor(st->reel_turns * COUNTER_GEAR - deck.counter_ref + 1e-9);
        long c = (long)fmod(units, 1000.0);
        st->counter = (int)(c < 0 ? c + 1000 : c);
        snprintf(st->path, sizeof(st->path), "%s", deck.path);
        if (deck.img) {
                size_t i;
                st->length = deck.img->length;
                st->blocks = (int)deck.img->nblocks;
                for (i = 0; i < deck.img->nblocks && deck.img->blocks[i].pos <= deck.pos; i++)
                        ;
                st->block = (int)i;
                if (i)
                        snprintf(st->block_name, sizeof(st->block_name), "%s", deck.img->blocks[i - 1].name);
                if (deck.mode == TAPE_MODE_PLAY && !deck.paused && deck.idx < deck.img->nseg)
                        st->level = (deck.img->seg[deck.idx] & SEG_LEVEL) ? 1 : 0;
        }
        deck_unlock();
}

const char *tape_deck_path(void) { return deck.path; }

void tape_deck_set_missing(const char *path) {
        deck_lock();
        snprintf(deck.missing, sizeof(deck.missing), "%s", path);
        deck_unlock();
}

const char *tape_deck_configured_path(void) { return deck.path[0] ? deck.path : deck.missing; }
