/* PC speaker (src/sound/sound_speaker.c): a speaker that is off is silent
   in the mix, not held at a level. A held level is not heard by itself, but
   each time the host's audio stream stops and restarts (the emulator falling
   behind for a moment) the output drops to zero and back, and that is heard
   as a knock that seems to come from nowhere. */

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "pit.h"
#include "sound.h"
#include "sound_speaker.h"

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

/* The rest of the emulator, as sound_speaker.c sees it: the mixer asks for
   a frame when sound_pos_global reaches the frame's length */
#define FRAME 480
int sound_pos_global = FRAME;
int sound_buf_len_al = FRAME;
uint64_t PITCONST = 1;
void pclog(const char *format, ...) { (void)format; }
int64_t get_sound_poll_timer_remaining() { return 0; }

static void (*render_cb)(int32_t *buffer, int len, void *p);
void sound_add_handler(void (*get_buffer)(int32_t *buffer, int len, void *p), void *p) {
        (void)p;
        render_cb = get_buffer;
}

/* Renders n frames; returns the mean of the last one and the peak-to-peak
   of all of them */
static void frames(int n, double *mean, int *swing) {
        static int32_t buf[FRAME * 2];
        int f, c, lo = 0, hi = 0;
        double sum = 0;

        for (f = 0; f < n; f++) {
                memset(buf, 0, sizeof(buf));
                render_cb(buf, FRAME, NULL);
                for (c = 0; c < FRAME; c++) {
                        int v = buf[c * 2];
                        if ((!f && !c) || v < lo)
                                lo = v;
                        if ((!f && !c) || v > hi)
                                hi = v;
                }
        }
        for (c = 0; c < FRAME; c++)
                sum += buf[c * 2];
        *mean = sum / FRAME;
        *swing = hi - lo;
}

int main(void) {
        double mean;
        int swing, f;

        speaker_init();

        /* Off from power-on: gate closed, whatever the PIT output is */
        speaker_enable = 0;
        speakon = 1;
        frames(10, &mean, &swing);
        CHECK(fabs(mean) < 16 && swing < 16, "speaker off at power-on: level %.0f, swing %d", mean, swing);
        speakon = 0;
        frames(10, &mean, &swing);
        CHECK(fabs(mean) < 16 && swing < 16, "speaker off, PIT output low: level %.0f, swing %d", mean, swing);

        /* A beep is still a beep ... */
        {
                int lo = 0, hi = 0;
                speaker_enable = 1;
                for (f = 0; f < 20; f++) {
                        speakon = f & 1;
                        frames(1, &mean, &swing);
                        if (!f || mean < lo)
                                lo = (int)mean;
                        if (!f || mean > hi)
                                hi = (int)mean;
                }
                CHECK(hi - lo > 2000, "a beep swings only %d", hi - lo);
        }

        /* ... and when it ends the output settles back to nothing */
        speaker_enable = 0;
        speakon = 1;
        frames(3, &mean, &swing);
        frames(10, &mean, &swing);
        CHECK(fabs(mean) < 16 && swing < 16, "speaker off after a beep: level %.0f, swing %d", mean, swing);

        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "pc-speaker: all passed\n");
        return 0;
}
