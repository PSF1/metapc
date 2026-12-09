/* A CD drive as an audio source (src/sound/cd_source.c): what the drive
   plays at 44.1 kHz comes out in the sound frames at 48 kHz, at the right
   pitch and size, with the drive's own volume and channel select; it never
   runs ahead of the drive nor drifts from it, and reads silence while the
   drive has given nothing. */

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_route.h"
#include "cd_source.h"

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

/* What audio_route.c takes from the emulator. */
int sound_pos_global;
char *config_get_string(int is_global, char *head, char *name, char *def) { return def; }
void config_set_string(int is_global, char *head, char *name, char *val) {}

#define PI 3.14159265358979

/* The drive: a sine of freq Hz, amplitude amp, at 44.1 kHz; the right
   channel at half the left's size, so the channels can be told apart. */
typedef struct drive_t {
        double freq, amp;
        long n; /* samples given so far */
} drive_t;

static void drive_give(cd_source_t *cd, drive_t *d, int frames) {
        int16_t buf[4096 * 2];
        int i;
        while (frames > 0) {
                int k = frames > 4096 ? 4096 : frames;
                for (i = 0; i < k; i++, d->n++) {
                        double v = d->amp * sin(2 * PI * d->freq * d->n / 44100.0);
                        buf[i * 2] = (int16_t)v;
                        buf[i * 2 + 1] = (int16_t)(v / 2);
                }
                cd_source_push(cd, buf, k);
                frames -= k;
        }
}

/* Keeps the drive a little ahead of the source, as the CD thread does. */
static drive_t *refill_drive;
static void refill(cd_source_t *cd) {
        if (cd_source_buffered(cd) < 4096)
                drive_give(cd, refill_drive, 4096);
}

/* Renders one sound frame of len samples through the CD input; returns it. */
static const int16_t *frame(audio_input_t *in, int len) {
        const int16_t *f;
        sound_pos_global = len;
        f = audio_input_frame(in, len);
        audio_route_frame_end();
        sound_pos_global = 0;
        return f;
}

/* Frequency (zero crossings upwards) and peak of a channel over many frames. */
typedef struct meter_t {
        long n, ups;
        long first_up, last_up;
        int peak;
        int16_t prev;
} meter_t;

static void meter(meter_t *m, const int16_t *f, int len, int ch) {
        int i;
        for (i = 0; i < len; i++, m->n++) {
                int16_t v = f[i * 2 + ch];
                if (abs(v) > m->peak)
                        m->peak = abs(v);
                if (m->n && m->prev < 0 && v >= 0) {
                        if (!m->ups)
                                m->first_up = m->n;
                        m->last_up = m->n;
                        m->ups++;
                }
                m->prev = v;
        }
}

static double meter_freq(meter_t *m) {
        return m->ups > 1 ? (m->ups - 1) * 48000.0 / (m->last_up - m->first_up) : 0;
}

static cd_source_t cd;

static audio_input_t *setup(drive_t *d) {
        audio_input_t *in;
        audio_route_reset();
        cd_source_init(&cd, "cdrom", "CD-ROM drive");
        cd.refill = d ? refill : NULL;
        refill_drive = d;
        audio_source_add(&cd.src);
        in = audio_input_add("sound.cd", "CD audio", 1);
        if (cd.src.input != in)
                CHECK(0, "the CD source is plugged into sound.cd");
        return in;
}

/* 1 kHz from the drive comes out at 1 kHz and the same size, frame after
   frame, whatever the frame's length; and the source takes from the drive
   exactly 44100 samples for 48000 it gives, no more, no less. */
static void test_pitch_and_rate(void) {
        static const int lens[] = {1200, 2400, 4800, 1103};
        int l;
        for (l = 0; l < 4; l++) {
                drive_t d = {1000, 20000, 0};
                meter_t ml = {0}, mr = {0};
                audio_input_t *in = setup(&d);
                long out = 0;
                int i;
                for (i = 0; i < 48000 * 10 / lens[l]; i++) {
                        const int16_t *f = frame(in, lens[l]);
                        if (i >= 2) { /* the first frames may wait for the drive */
                                meter(&ml, f, lens[l], 0);
                                meter(&mr, f, lens[l], 1);
                        }
                        out += lens[l];
                }
                CHECK(fabs(meter_freq(&ml) - 1000) < 2, "frames of %d: %.2f Hz from a 1 kHz drive", lens[l], meter_freq(&ml));
                CHECK(abs(ml.peak - 20000) < 400, "frames of %d: left peak %d, the drive's is 20000", lens[l], ml.peak);
                CHECK(abs(mr.peak - 10000) < 200, "frames of %d: right peak %d, the drive's is 10000", lens[l], mr.peak);
                {
                        long taken = d.n - cd_source_buffered(&cd);
                        long want = (long)((double)out * 44100 / 48000);
                        CHECK(labs(taken - want) <= 2, "frames of %d: took %ld drive samples for %ld out, expected %ld", lens[l],
                              taken, out, want);
                }
        }
}

/* Nothing from the drive: silence, and the source does not move on; once the
   drive gives, its sound starts from its first sample. */
static void test_underrun(void) {
        drive_t d = {1000, 20000, 0};
        audio_input_t *in = setup(NULL);
        const int16_t *f = frame(in, 1200);
        int i, loud = 0;
        for (i = 0; i < 1200 * 2; i++)
                loud |= f[i] != 0;
        CHECK(!loud, "an empty drive reads silence");
        CHECK(cd.underruns > 0, "the source counts the frames the drive was late for");
        drive_give(&cd, &d, 1000);
        f = frame(in, 1200);
        CHECK(cd_source_buffered(&cd) < 4, "it plays what the drive gave (%d left)", cd_source_buffered(&cd));
        CHECK(f[0] == 0 && f[2] != 0, "from the drive's first sample (%d %d)", f[0], f[2]);
}

/* The drive's volume (0-255 a channel) and channel select (ATAPI mode page
   0Eh: which outputs each of the CD's channels goes to), read as it renders. */
static void test_drive_volume_and_channels(void) {
        drive_t d = {1000, 20000, 0};
        audio_input_t *in = setup(&d);
        meter_t ml = {0}, mr = {0};
        int i;

        cd.vol[0] = 128;
        cd.vol[1] = 255;
        for (i = 0; i < 20; i++) {
                const int16_t *f = frame(in, 1200);
                if (i >= 2) {
                        meter(&ml, f, 1200, 0);
                        meter(&mr, f, 1200, 1);
                }
        }
        CHECK(abs(ml.peak - 10039) < 300, "left at volume 128: peak %d", ml.peak);
        CHECK(abs(mr.peak - 10000) < 300, "right at volume 255: peak %d", mr.peak);

        /* both CD channels to the left output, none to the right */
        cd.vol[0] = cd.vol[1] = 255;
        cd.chan[0] = 1;
        cd.chan[1] = 1;
        memset(&ml, 0, sizeof(ml));
        memset(&mr, 0, sizeof(mr));
        for (i = 0; i < 20; i++) {
                const int16_t *f = frame(in, 1200);
                if (i >= 2) {
                        meter(&ml, f, 1200, 0);
                        meter(&mr, f, 1200, 1);
                }
        }
        CHECK(abs(ml.peak - 30000) < 600, "both channels on the left: peak %d", ml.peak);
        CHECK(mr.peak == 0, "nothing on the right: peak %d", mr.peak);

        /* swapped */
        cd.chan[0] = 2;
        cd.chan[1] = 1;
        memset(&ml, 0, sizeof(ml));
        memset(&mr, 0, sizeof(mr));
        for (i = 0; i < 20; i++) {
                const int16_t *f = frame(in, 1200);
                if (i >= 2) {
                        meter(&ml, f, 1200, 0);
                        meter(&mr, f, 1200, 1);
                }
        }
        CHECK(abs(ml.peak - 10000) < 300 && abs(mr.peak - 20000) < 400, "swapped: left %d, right %d", ml.peak, mr.peak);
}

/* A flush (the drive stopped or moved) drops what the drive had given. */
static void test_flush(void) {
        drive_t d = {1000, 20000, 0};
        audio_input_t *in = setup(NULL);
        const int16_t *f;
        int i, loud = 0;
        drive_give(&cd, &d, 8000);
        cd_source_flush(&cd);
        CHECK(cd_source_buffered(&cd) == 0, "nothing left after a flush");
        f = frame(in, 1200);
        for (i = 0; i < 1200 * 2; i++)
                loud |= f[i] != 0;
        CHECK(!loud, "silence after a flush");
}

int main(void) {
        test_pitch_and_rate();
        test_underrun();
        test_drive_volume_and_channels();
        test_flush();
        if (failures) {
                printf("cd-source: %d failures\n", failures);
                return 1;
        }
        printf("cd-source: all tests passed\n");
        return 0;
}
