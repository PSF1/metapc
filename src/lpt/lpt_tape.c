/* A cassette interface on the parallel port: a cable that brings the
   recorder's earphone signal to one pin of the port, as home-made cables of
   the 1990s did to load ZX Spectrum tapes into Spectrum emulators running on
   a PC. The recorder is the virtual tape deck (tape_deck.c).

   Pedro Gimeno's Spectrum emulator (option LPT:) reads the signal on data
   line D4, pin 6: on the port of the original IBM printer adapter a read of
   the data register shows the levels on the connector, so a signal strong
   enough to pull the line shows through. That is the default; the line can
   also be another data line or a status line.

   What the tape plays is also heard through the machine's sound output (as
   the recorder's speaker would sound without the cable), unless that is
   turned off in the Tape panel. */

#include <stdlib.h>
#include "ibm.h"
#include "lpt.h"
#include "lpt_tape.h"
#include "tape_deck.h"
#include "timer.h"
#include "sound.h"

#include <pcem/config.h>

#define LPT_TAPE_NAME "Cassette interface"

/* Lines 0-7 are D0-D7; then the status lines. */
enum { LINE_ERROR = 8, LINE_SELECT, LINE_PAPER, LINE_ACK, LINE_BUSY };

typedef struct lpt_tape_t {
        int line;
        int invert;
        uint64_t last_tsc;
        pc_timer_t timer;

        /* The sound: the tape level at each output sample, through a high pass
           (the recorder's output is AC coupled) and a gentle low pass. */
        int level; /* tape level since the last sample */
        int16_t buffer[MAXSOUNDBUFLEN];
        int pos;
        double hp_in, hp_out, lp_out;
} lpt_tape_t;

/* Set from the Tape panel while the machine runs; kept in the machine's configuration. */
static volatile int tape_sound = 1, tape_volume = 40;

void lpt_tape_get_sound(int *on, int *volume) {
        *on = config_get_int(CFG_MACHINE, LPT_TAPE_NAME, "sound", 1) ? 1 : 0;
        *volume = config_get_int(CFG_MACHINE, LPT_TAPE_NAME, "volume", 40);
}

void lpt_tape_set_sound(int on, int volume) {
        volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        tape_sound = on ? 1 : 0;
        tape_volume = volume;
        config_set_int(CFG_MACHINE, LPT_TAPE_NAME, "sound", tape_sound);
        config_set_int(CFG_MACHINE, LPT_TAPE_NAME, "volume", volume);
}

static void lpt_tape_sound_update(lpt_tape_t *t) {
        int amplitude = tape_sound ? tape_volume * 80 : 0;
        for (; t->pos < sound_pos_global && t->pos < MAXSOUNDBUFLEN; t->pos++) {
                double x = t->level ? amplitude : -amplitude;
                t->hp_out = 0.995 * (t->hp_out + x - t->hp_in);
                t->hp_in = x;
                t->lp_out += 0.5 * (t->hp_out - t->lp_out);
                t->buffer[t->pos] = (int16_t)t->lp_out;
        }
}

/* Moves the deck to the present and returns the level on the pin. */
static int lpt_tape_level(lpt_tape_t *t) {
        uint64_t now = tsc;
        double ticks = 0;
        if (now > t->last_tsc && TIMER_USEC)
                ticks = (double)(now - t->last_tsc) * (TAPE_RATE / 1000000.0) * 4294967296.0 / (double)TIMER_USEC;
        t->last_tsc = now;
        int level = tape_deck_sample(ticks);
        if (level != t->level) {
                lpt_tape_sound_update(t);
                t->level = level;
        }
        return level ^ t->invert;
}

/* The data lines read what the port drives unless the tape is playing: a
   silent earphone output cannot pull the line. So a BIOS that looks for the
   port by writing patterns to it and reading them back finds it, and calls
   it LPT1, with the tape stopped (AMI BIOSes write patterns with D4 set,
   and found no port at 0x378 while the cable forced the stopped tape's low
   level onto D4). */
static uint8_t lpt_tape_read_data(uint8_t latched, void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        uint8_t mask = 1 << t->line;
        int level = lpt_tape_level(t);
        if (!tape_deck_signal())
                return latched;
        return (latched & ~mask) | (level ? mask : 0);
}

static uint8_t lpt_tape_read_status(void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        int level;
        if (t->line < LINE_ERROR)
                return 0;
        level = lpt_tape_level(t);
        if (t->line == LINE_BUSY) /* the BUSY bit reads the pin inverted */
                return level ? 0 : 0x80;
        return level ? (0x08 << (t->line - LINE_ERROR)) : 0;
}

static void lpt_tape_write_data(uint8_t val, void *p) {}

static void lpt_tape_write_ctrl(uint8_t val, void *p) {}

/* The deck keeps moving while the program does not read the port: at the
   sound's sample rate, so that what plays is heard. */
static uint64_t lpt_tape_period(lpt_tape_t *t) { return (uint64_t)(TIMER_USEC * (1000000.0 / 48000.0)); }

static void lpt_tape_callback(void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        lpt_tape_level(t);
        timer_advance_u64(&t->timer, lpt_tape_period(t));
}

static void lpt_tape_get_buffer(int32_t *buffer, int len, void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        int c;

        lpt_tape_sound_update(t);
        for (c = 0; c < len && c < MAXSOUNDBUFLEN; c++) {
                buffer[c * 2] += t->buffer[c];
                buffer[c * 2 + 1] += t->buffer[c];
        }
        t->pos = 0;
}

static void *lpt_tape_init() {
        lpt_tape_t *t = malloc(sizeof(lpt_tape_t));
        memset(t, 0, sizeof(lpt_tape_t));
        t->line = config_get_int(CFG_MACHINE, LPT_TAPE_NAME, "line", 4);
        if (t->line < 0 || t->line > LINE_BUSY)
                t->line = 4;
        t->invert = config_get_int(CFG_MACHINE, LPT_TAPE_NAME, "invert", 0) ? 1 : 0;
        int on, volume;
        lpt_tape_get_sound(&on, &volume);
        tape_sound = on;
        tape_volume = volume < 0 ? 0 : volume > 100 ? 100 : volume;
        t->last_tsc = tsc;
        if (t->line < LINE_ERROR)
                lpt1_set_data_input(lpt_tape_read_data, t);
        sound_add_handler(lpt_tape_get_buffer, t);
        timer_add(&t->timer, lpt_tape_callback, t, 0);
        timer_set_delay_u64(&t->timer, lpt_tape_period(t));
        return t;
}

static void lpt_tape_close(void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        lpt1_set_data_input(NULL, NULL);
        timer_disable(&t->timer);
        free(t);
}

static device_config_t lpt_tape_config[] = {
        {.name = "line",
         .description = "Signal on",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "D0 (pin 2)", .value = 0},
                       {.description = "D1 (pin 3)", .value = 1},
                       {.description = "D2 (pin 4)", .value = 2},
                       {.description = "D3 (pin 5)", .value = 3},
                       {.description = "D4 (pin 6) - Pedro Gimeno's Spectrum emulator", .value = 4},
                       {.description = "D5 (pin 7)", .value = 5},
                       {.description = "D6 (pin 8)", .value = 6},
                       {.description = "D7 (pin 9)", .value = 7},
                       {.description = "ERROR (pin 15)", .value = LINE_ERROR},
                       {.description = "SELECT (pin 13)", .value = LINE_SELECT},
                       {.description = "PAPER END (pin 12)", .value = LINE_PAPER},
                       {.description = "ACK (pin 10)", .value = LINE_ACK},
                       {.description = "BUSY (pin 11)", .value = LINE_BUSY},
                       {.description = ""}},
         .default_int = 4},
        {.name = "invert", .description = "Inverted signal", .type = CONFIG_BINARY, .default_int = 0},
        {.type = -1}};

lpt_device_t lpt_tape_device = {LPT_TAPE_NAME,        0,    lpt_tape_init, lpt_tape_close, NULL, NULL, NULL, NULL, lpt_tape_config,
                                lpt_tape_write_data, lpt_tape_write_ctrl, lpt_tape_read_status};
