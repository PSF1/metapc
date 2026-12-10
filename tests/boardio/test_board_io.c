/* The ports a real motherboard has (src/models/board_io.c): read from The
   Retro Web's "I/O ports" table and kept in the machine's configuration;
   they limit the ports the emulated board gives; ports a board lacks come
   from a multi-I/O card, which goes after the board's own; old machines
   whose board loses its game port keep their joystick. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "board_io.h"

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

void pclog(const char *format, ...) {}

/* The configuration: [head] name = value. */
#define CONF_MAX 16
static char conf_head[CONF_MAX][64], conf_key[CONF_MAX][64], conf_val[CONF_MAX][64];
static int conf_n;

static void conf_set(const char *head, const char *name, const char *val) {
        snprintf(conf_head[conf_n], 64, "%s", head);
        snprintf(conf_key[conf_n], 64, "%s", name);
        snprintf(conf_val[conf_n], 64, "%s", val);
        conf_n++;
}

int config_get_int(int is_global, char *head, char *name, int def) {
        int i;
        for (i = 0; i < conf_n; i++)
                if (!strcmp(conf_head[i], head ? head : "") && !strcmp(conf_key[i], name))
                        return atoi(conf_val[i]);
        return def;
}

static void parse(const char *const *items, int n, int serial, int parallel, int gameport) {
        board_io_t io;
        board_io_from_trw(items, n, &io);
        CHECK(io.serial == serial && io.parallel == parallel && io.gameport == gameport,
              "%s...: serial %d parallel %d game %d, not %d %d %d", n ? items[0] : "(none)", io.serial, io.parallel,
              io.gameport, serial, parallel, gameport);
}

/* The table as The Retro Web writes it: "Nx name", or the name alone when it does not give a count. */
static void test_from_trw(void) {
        static const char *const pentium[] = {"1x Floppy interface", "2x IDE interface", "1x PS/2 keyboard", "1x PS/2 mouse",
                                              "1x Parallel",         "2x Serial",        "2x USB 1.x"};
        static const char *const one_serial[] = {"1x Serial", "1x Parallel", "1x Game port"};
        static const char *const names_only[] = {"Serial", "Parallel", "Gameport"};
        static const char *const joystick[] = {"2x Serial", "1x MIDI/Joystick"};
        static const char *const at286[] = {"1x AT Keyboard"};

        parse(pentium, 7, 2, 1, 0);
        parse(one_serial, 3, 1, 1, 1);
        parse(names_only, 3, 1, 1, 1);
        parse(joystick, 2, 2, 0, 1);
        /* A board with none listed has none: they were on a card. */
        parse(at286, 1, 0, 0, 0);
        parse(NULL, 0, 0, 0, 0);
}

/* The machine's configuration: only machines made from a board of The Retro Web say what it has. */
static void test_load(void) {
        board_io_t io;

        conf_n = 0;
        board_io_load(&io);
        CHECK(io.serial == BOARD_IO_UNKNOWN && io.parallel == BOARD_IO_UNKNOWN && io.gameport == BOARD_IO_UNKNOWN,
              "a machine of an emulated board: %d %d %d", io.serial, io.parallel, io.gameport);

        conf_set(BOARD_IO_SECTION, "serial_ports", "2");
        conf_set(BOARD_IO_SECTION, "parallel_ports", "0");
        conf_set(BOARD_IO_SECTION, "game_port", "1");
        board_io_load(&io);
        CHECK(io.serial == 2 && io.parallel == 0 && io.gameport == 1, "from The Retro Web: %d %d %d", io.serial,
              io.parallel, io.gameport);
}

/* The emulated board gives at most the ports the real one has: it cannot add any. */
static void test_count(void) {
        CHECK(board_io_count(2, BOARD_IO_UNKNOWN) == 2, "unknown");
        CHECK(board_io_count(2, 0) == 0, "none");
        CHECK(board_io_count(2, 1) == 1, "one of two");
        CHECK(board_io_count(1, 2) == 1, "two on a board that has one");
}

/* The card's ports go after the board's, while there is room. */
static void test_card_ports(void) {
        CHECK(board_io_card_port(0, 0, 2) == 0, "first port, board without ports");
        CHECK(board_io_card_port(0, 1, 2) == 1, "second port, board without ports");
        CHECK(board_io_card_port(1, 0, 2) == 1, "first port after the board's one");
        CHECK(board_io_card_port(1, 1, 2) == -1, "no room for the second");
        CHECK(board_io_card_port(2, 0, 2) == -1, "no room at all");
}

/* Machines from before: their joystick was on the board's game port, which most boards now lack.
   Arguments: the configuration says where the joystick is; the machine had a game port before (the
   emulated board's); the board has its own now; a card has one. */
static void test_migration(void) {
        CHECK(board_io_joystick_migration(1, 1, 0, 0) == BOARD_IO_KEEP, "a machine that says where its joystick is");
        CHECK(board_io_joystick_migration(0, 0, 0, 0) == BOARD_IO_KEEP, "a machine that never had a game port (PS/2)");
        CHECK(board_io_joystick_migration(0, 1, 1, 0) == BOARD_IO_KEEP, "a board with its own game port");
        CHECK(board_io_joystick_migration(0, 1, 0, 1) == BOARD_IO_TO_SOUND_CARD, "a card with a game port");
        CHECK(board_io_joystick_migration(0, 1, 0, 0) == BOARD_IO_ADD_CARD, "nothing else: the multi-I/O card's game port");
}

int main(void) {
        test_from_trw();
        test_load();
        test_count();
        test_card_ports();
        test_migration();

        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "board ports: all passed\n");
        return 0;
}
