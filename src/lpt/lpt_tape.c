/* A cassette interface on the parallel port: a cable that brings the
   recorder's earphone signal to one pin of the port, as home-made cables of
   the 1990s did to load ZX Spectrum tapes into Spectrum emulators running on
   a PC. The cable is an audio input ("lpt1.cassette" on parallel port 1,
   "lpt2.cassette" on port 2..., see audio_route.h);
   the recorder (tape_source.c) is plugged into it unless the machine's
   configuration plugs it into a sound card instead.

   Pedro Gimeno's Spectrum emulator (option LPT:) reads the signal on data
   line D4, pin 6: on the port of the original IBM printer adapter a read of
   the data register shows the levels on the connector, so a signal strong
   enough to pull the line shows through. That is the default; the line can
   also be another data line or a status line. */

#include <stdlib.h>
#include "ibm.h"
#include "audio_route.h"
#include "lpt.h"
#include "lpt_tape.h"

#include <pcem/config.h>

#define LPT_TAPE_NAME "Cassette interface"

/* Lines 0-7 are D0-D7; then the status lines. */
enum { LINE_ERROR = 8, LINE_SELECT, LINE_PAPER, LINE_ACK, LINE_BUSY };

typedef struct lpt_tape_t {
        int port;
        int line;
        int invert;
        audio_input_t *input;
} lpt_tape_t;

/* The level on the pin, or -1 while nothing plays into the cable. */
static int lpt_tape_level(lpt_tape_t *t) {
        int level = audio_input_level(t->input);
        return level < 0 ? -1 : level ^ t->invert;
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
        if (level < 0)
                return latched;
        return (latched & ~mask) | (level ? mask : 0);
}

static uint8_t lpt_tape_read_status(void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        int level;
        if (t->line < LINE_ERROR)
                return 0;
        level = lpt_tape_level(t) > 0;
        if (t->line == LINE_BUSY) /* the BUSY bit reads the pin inverted */
                return level ? 0 : 0x80;
        return level ? (0x08 << (t->line - LINE_ERROR)) : 0;
}

static void lpt_tape_write_data(uint8_t val, void *p) {}

static void lpt_tape_write_ctrl(uint8_t val, void *p) {}

static void *lpt_tape_init() {
        lpt_tape_t *t = malloc(sizeof(lpt_tape_t));
        char id[32], name[64];
        memset(t, 0, sizeof(lpt_tape_t));
        t->line = config_get_int(CFG_MACHINE, LPT_TAPE_NAME, "line", 4);
        if (t->line < 0 || t->line > LINE_BUSY)
                t->line = 4;
        t->invert = config_get_int(CFG_MACHINE, LPT_TAPE_NAME, "invert", 0) ? 1 : 0;
        t->port = lpt_device_port() < 0 ? 0 : lpt_device_port();
        lpt_cassette_input_id(t->port, id, sizeof(id));
        snprintf(name, sizeof(name), "Cassette interface on parallel port %d", t->port + 1);
        t->input = audio_input_add(id, name, 0);
        if (t->line < LINE_ERROR)
                lpt_set_data_input(t->port, lpt_tape_read_data, t);
        return t;
}

static void lpt_tape_close(void *p) {
        lpt_tape_t *t = (lpt_tape_t *)p;
        lpt_set_data_input(t->port, NULL, NULL);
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
