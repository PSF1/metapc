/* The cassette recorder's earphone output as an audio source (see
   tape_source.h). */

#include <string.h>

#include "ibm.h"
#include "audio_route.h"
#include "sound.h"
#include "tape_deck.h"
#include "tape_source.h"
#include "timer.h"

#include <pcem/config.h>

#define SECTION "Cassette recorder"
/* Where the settings were before the recorder was a source of its own. */
#define OLD_SECTION "Cassette interface"

static struct {
        audio_source_t src;
        pc_timer_t timer;
        uint64_t last_tsc;
        int level; /* since the last render */
        double hp_in, hp_out, lp_out;
} tape;

/* Set from the Tape panel while the machine runs. */
static volatile int tape_sound = 1, tape_volume = 40;

static int config_int(const char *name, int def) {
        int old = config_get_int(CFG_MACHINE, OLD_SECTION, (char *)name, def);
        return config_get_int(CFG_MACHINE, SECTION, (char *)name, old);
}

void tape_source_get_sound(int *on, int *volume) {
        *on = config_int("sound", 1) ? 1 : 0;
        *volume = config_int("volume", 40);
}

void tape_source_set_sound(int on, int volume) {
        volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        tape_sound = on ? 1 : 0;
        tape_volume = volume;
        config_set_int(CFG_MACHINE, SECTION, "sound", tape_sound);
        config_set_int(CFG_MACHINE, SECTION, "volume", volume);
}

/* The earphone signal: the level through a high pass (the output is AC
   coupled) and a gentle low pass, at a line level the volume knob sets. */
static void tape_render(int16_t *buf, int from, int to, void *priv) {
        double amplitude = tape_volume * 320.0;
        int c;
        for (c = from; c < to; c++) {
                double x = tape.level ? amplitude : -amplitude;
                tape.hp_out = 0.995 * (tape.hp_out + x - tape.hp_in);
                tape.hp_in = x;
                tape.lp_out += 0.5 * (tape.hp_out - tape.lp_out);
                buf[c * 2] = buf[c * 2 + 1] = (int16_t)tape.lp_out;
        }
}

/* Moves the deck to the present. A change of level is rendered at its time. */
static void tape_sync(void) {
        uint64_t now = tsc;
        double ticks = 0;
        int level;
        if (now > tape.last_tsc && TIMER_USEC)
                ticks = (double)(now - tape.last_tsc) * (TAPE_RATE / 1000000.0) * 4294967296.0 / (double)TIMER_USEC;
        tape.last_tsc = now;
        level = tape_deck_sample(ticks);
        if (level != tape.level) {
                audio_source_update(&tape.src);
                tape.level = level;
        }
}

int tape_source_level(void) {
        tape_sync();
        return tape_deck_signal() ? tape.level : -1;
}

static int tape_level(void *priv) { return tape_source_level(); }

/* The tape moves on while nothing reads it, at the sound's sample rate, so what plays is heard. */
static uint64_t tape_period(void) { return (uint64_t)(TIMER_USEC * (1000000.0 / 48000.0)); }

static void tape_callback(void *p) {
        tape_sync();
        timer_advance_u64(&tape.timer, tape_period());
}

/* The recorder's speaker, when no sound card mixes the tape in. */
static void tape_monitor(int32_t *buffer, int len, void *p) {
        int c;
        if (!tape_sound || (tape.src.input && tape.src.input->heard))
                return;
        tape_sync();
        audio_source_update(&tape.src);
        for (c = 0; c < len && c < tape.src.pos; c++) {
                buffer[c * 2] += tape.src.buffer[c * 2] / 4;
                buffer[c * 2 + 1] += tape.src.buffer[c * 2 + 1] / 4;
        }
}

void tape_source_init(void) {
        int on, volume;
        memset(&tape, 0, sizeof(tape));
        tape.src.id = "tape";
        tape.src.name = "Cassette recorder";
        tape.src.render = tape_render;
        tape.src.level = tape_level;
        tape_source_get_sound(&on, &volume);
        tape_sound = on;
        tape_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        tape.last_tsc = tsc;
        audio_source_add(&tape.src);
        sound_add_handler(tape_monitor, NULL);
        timer_add(&tape.timer, tape_callback, NULL, 0);
        timer_set_delay_u64(&tape.timer, tape_period());
}
