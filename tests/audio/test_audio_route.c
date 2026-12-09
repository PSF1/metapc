/* Audio sources and inputs (src/sound/audio_route.c): a source goes to the
   input the configuration names, one input at a time; an empty jack reads
   silence; every consumer of a sound frame reads the same samples, rendered
   once. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio_route.h"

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
static char conf_key[8][64], conf_val[8][64];
static int nconf;

char *config_get_string(int is_global, char *head, char *name, char *def) {
        int i;
        for (i = 0; i < nconf; i++)
                if (!strcmp(conf_key[i], name))
                        return conf_val[i];
        return def;
}

void config_set_string(int is_global, char *head, char *name, char *val) {
        int i;
        for (i = 0; i < nconf && strcmp(conf_key[i], name); i++)
                ;
        if (i == nconf)
                nconf++;
        snprintf(conf_key[i], sizeof(conf_key[i]), "%s", name);
        snprintf(conf_val[i], sizeof(conf_val[i]), "%s", val);
}

/* A source that counts: sample n of the stream is n, and it remembers how much it rendered. */
typedef struct counter_t {
        int next;
        int rendered;
        int level;
} counter_t;

static void counter_render(int16_t *buf, int from, int to, void *priv) {
        counter_t *c = (counter_t *)priv;
        int i;
        for (i = from; i < to; i++) {
                buf[i * 2] = (int16_t)c->next;
                buf[i * 2 + 1] = (int16_t)-c->next;
                c->next++;
        }
        c->rendered += to - from;
}

static int counter_level(void *priv) { return ((counter_t *)priv)->level; }

static audio_source_t tape_src, other_src;
static counter_t tape_c, other_c;

static void setup_source(audio_source_t *s, counter_t *c, const char *id) {
        memset(s, 0, sizeof(*s));
        memset(c, 0, sizeof(*c));
        s->id = id;
        s->name = id;
        s->render = counter_render;
        s->level = counter_level;
        s->priv = c;
}

static void test_default_and_silence(void) {
        nconf = 0;
        audio_route_reset();
        setup_source(&tape_src, &tape_c, "tape");
        CHECK(!strcmp(audio_connection_get("tape"), "lpt1.cassette"), "tape defaults to %s", audio_connection_get("tape"));
        CHECK(!strcmp(audio_connection_get("other"), ""), "other source defaults to '%s'", audio_connection_get("other"));

        /* Source first, then the inputs. */
        audio_source_add(&tape_src);
        audio_input_t *mic = audio_input_add("sound.mic", "Microphone", 1);
        audio_input_t *cable = audio_input_add("lpt1.cassette", "Cable", 0);
        CHECK(cable->source == &tape_src && tape_src.input == cable, "tape not on the cable");
        CHECK(mic->source == NULL, "microphone got a source");

        /* An empty jack is silent and has no level. */
        sound_pos_global = 100;
        const int16_t *b = audio_input_frame(mic, 100);
        int i, quiet = 1;
        for (i = 0; i < 200; i++)
                quiet &= b[i] == 0;
        CHECK(quiet, "empty jack is not silent");
        CHECK(audio_input_level(mic) == -1, "empty jack has a level");
        CHECK(audio_input_level(NULL) == -1, "no input has a level");

        tape_c.level = 1;
        CHECK(audio_input_level(cable) == 1, "cable level %d", audio_input_level(cable));
        audio_route_frame_end();
        sound_pos_global = 0;
}

static void test_one_render_per_frame(void) {
        nconf = 0;
        audio_route_reset();
        audio_connection_set("tape", "sound.line");
        setup_source(&tape_src, &tape_c, "tape");
        audio_input_t *line = audio_input_add("sound.line", "Line in", 1);
        audio_source_add(&tape_src);
        CHECK(line->source == &tape_src, "tape not on line in");

        /* Two consumers of a frame read the same samples; the source renders the frame once. */
        int frame;
        for (frame = 0; frame < 3; frame++) {
                sound_pos_global = 50;
                audio_source_update(&tape_src); /* a change of level in the middle of the frame */
                sound_pos_global = 120;
                const int16_t *a = audio_input_frame(line, 120);
                int16_t first = a[0], last = a[119 * 2];
                const int16_t *b = audio_input_frame(line, 120);
                CHECK(b[0] == first && b[119 * 2] == last, "second reader got other samples");
                CHECK(last - first == 119, "frame %d: samples %d..%d", frame, first, last);
                CHECK(b[119 * 2 + 1] == -last, "right channel");
                audio_route_frame_end();
                sound_pos_global = 0;
        }
        CHECK(tape_c.rendered == 360, "rendered %d samples for 3 frames of 120", tape_c.rendered);

        /* A frame nobody reads is still rendered, so the stream goes on without a gap. */
        sound_pos_global = 120;
        audio_route_frame_end();
        sound_pos_global = 0;
        CHECK(tape_c.rendered == 480 && tape_c.next == 480, "unread frame: rendered %d", tape_c.rendered);
}

static void test_one_place(void) {
        nconf = 0;
        audio_route_reset();
        audio_connection_set("tape", "sound.mic");
        audio_connection_set("other", "sound.mic");
        setup_source(&tape_src, &tape_c, "tape");
        setup_source(&other_src, &other_c, "other");
        audio_source_add(&tape_src);
        audio_source_add(&other_src);
        audio_input_t *line = audio_input_add("sound.line", "Line in", 1);
        audio_input_t *mic = audio_input_add("sound.mic", "Microphone", 1);
        /* The jack takes one plug: the first source asking for it gets it. */
        CHECK(mic->source == &tape_src && tape_src.input == mic, "tape not on the microphone");
        CHECK(other_src.input == NULL, "two sources in one jack");
        CHECK(line->source == NULL, "line in got a source");

        /* Moving the tape: the configuration names the new place at the next reset. */
        audio_connection_set("tape", "sound.line");
        audio_route_reset();
        setup_source(&tape_src, &tape_c, "tape");
        setup_source(&other_src, &other_c, "other");
        line = audio_input_add("sound.line", "Line in", 1);
        mic = audio_input_add("sound.mic", "Microphone", 1);
        audio_source_add(&tape_src);
        audio_source_add(&other_src);
        CHECK(line->source == &tape_src && mic->source == &other_src, "after the move: line %p mic %p", (void *)line->source,
              (void *)mic->source);

        /* An input the machine does not have leaves the source unplugged. */
        audio_connection_set("tape", "sound.line");
        audio_route_reset();
        setup_source(&tape_src, &tape_c, "tape");
        audio_source_add(&tape_src);
        audio_input_add("lpt1.cassette", "Cable", 0);
        CHECK(tape_src.input == NULL, "tape plugged into a jack the machine lacks");
}

/* Two parts of one card that register the same jack share it. */
static void test_shared_jack(void) {
        nconf = 0;
        audio_route_reset();
        audio_input_t *a = audio_input_add("sound.line", "Line in", 1);
        audio_input_t *b = audio_input_add("sound.line", "Line in", 1);
        CHECK(a == b, "one jack registered twice is two jacks");
}

/* The capture resamples 48 kHz frames to the device's rate, and the reader,
   at that rate, reads every sample in order, about a frame late (never later
   than two), over a long time, at every rate. */
static void test_capture(void) {
        static audio_capture_t cap;
        static int16_t frame[AUDIO_FRAME_MAX * 2];
        const int rates[] = {5512, 11025, 22050, 44100, 45454, 48000};
        const int lens[] = {1200, 2400, 4800};
        int r, k;
        for (k = 0; k < 3; k++)
                for (r = 0; r < (int)(sizeof(rates) / sizeof(rates[0])); r++) {
                        int rate = rates[r], len = lens[k], f, i, n = 0, read = 0, bad = 0, max_lag = 0;
                        int64_t written = 0;
                        audio_capture_reset(&cap);
                        /* A ramp, a value per 48 kHz sample, 300 s. */
                        for (f = 0; f < 300 * 48000 / len; f++) {
                                for (i = 0; i < len; i++) {
                                        frame[i * 2] = (int16_t)(n & 0x7fff);
                                        frame[i * 2 + 1] = (int16_t)-(n & 0x7fff);
                                        n++;
                                }
                                audio_capture_write(&cap, frame, len, rate);
                                written += len;
                                /* What the device reads until the next frame. */
                                for (; read < (int)(((written + len) * rate) / 48000); read++) {
                                        int16_t l, rr;
                                        int now, lag;
                                        audio_capture_read(&cap, &l, &rr);
                                        if (f < 2)
                                                continue;
                                        /* The 48 kHz sample the device's sample stands for, and how long ago it came. */
                                        now = (int)(((int64_t)read * 48000) / rate);
                                        lag = (now - l) & 0x7fff;
                                        if (l != -rr || lag > 2 * len + 48000 / rate + 96)
                                                bad++;
                                        if (lag > max_lag)
                                                max_lag = lag;
                                }
                        }
                        CHECK(!bad, "rate %d, frames of %d: %d samples read from the wrong time (most late %d)", rate, len, bad,
                              max_lag);
                }
}

/* The CD drive goes to the sound card's CD connector unless the configuration
   says otherwise; a source whose input is not in the machine is "unplaced"
   (the machine mixes it itself, if it is set to), one disconnected on purpose
   is not. */
static void test_cd_default_and_unplaced(void) {
        counter_t cnt = {0};
        audio_source_t cd = {"cdrom", "CD-ROM drive", counter_render, NULL, &cnt};
        audio_input_t *in;

        audio_route_reset();
        nconf = 0;
        CHECK(!strcmp(audio_connection_get("cdrom"), "sound.cd"), "the CD drive defaults to %s",
              audio_connection_get("cdrom"));
        audio_source_add(&cd);
        CHECK(audio_source_unplaced(&cd), "no CD connector in the machine: unplaced");
        in = audio_input_add("sound.cd", "CD audio", 1);
        CHECK(cd.input == in, "plugged into the card's CD connector once it appears");
        CHECK(!audio_source_unplaced(&cd), "plugged in: not unplaced");

        audio_route_reset();
        audio_connection_set("cdrom", "");
        audio_source_add(&cd);
        CHECK(!audio_source_unplaced(&cd), "disconnected on purpose: not unplaced");
        audio_input_add("sound.cd", "CD audio", 1);
        CHECK(cd.input == NULL, "disconnected on purpose: not plugged in");
        nconf = 0;
}

int main(void) {
        test_cd_default_and_unplaced();
        test_default_and_silence();
        test_one_render_per_frame();
        test_one_place();
        test_shared_jack();
        test_capture();
        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "audio-route: all tests passed\n");
        return 0;
}
