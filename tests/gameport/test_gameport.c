/* Game ports (src/joystick/gameport.c): a machine can have several (the
   motherboard's, the sound card's); the joystick is plugged into one of them,
   the one the configuration names (joystick_port), or the first there is
   when that one is not in the machine. A port with nothing plugged in reads
   as a real empty one: FFh, its one-shots never time out. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "io.h"
#include "timer.h"
#include "device.h"
#include "gameport.h"
#include "x86.h"

#include <pcem/devices.h>
#include <pcem/defines.h>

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

/* ---------------------------------------------------------------- what gameport.c and io.c take from the emulator */

int amstrad_latch;
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX]; /* the CPU's variables (cpu_ctx.h): cycles is cpu_state._cycles, tsc */
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
int isa_cycles;
uint64_t TIMER_USEC;

void pclog(const char *format, ...) {}
void timer_sync_tsc(void) {} /* io.c: no CPU runs here */

/* Timers never fire here: a one-shot started stays high. */
void timer_add(pc_timer_t *timer, void (*callback)(void *p), void *p, int start_timer) {
        memset(timer, 0, sizeof(*timer));
}
void timer_enable(pc_timer_t *timer) { timer->enabled = 1; }
void timer_disable(pc_timer_t *timer) { timer->enabled = 0; }

joystick_if_t *joystick_list[JOYSTICK_MAX];

void pcem_add_joystick(joystick_if_t *joystick) {
        int c = 0;
        while (joystick_list[c])
                c++;
        joystick_list[c] = joystick;
}

/* ---------------------------------------------------------------- joysticks the test can tell apart */

static int opened, closed;

static void *probe_init() {
        opened++;
        return NULL;
}
static void probe_close(void *p) { closed++; }
static uint8_t probe_read_a(void *p) { return 0xe0; } /* button 1 held */
static uint8_t probe_read_b(void *p) { return 0xd0; } /* button 2 held */
static void probe_write(void *p) {}
static int probe_axis(void *p, int axis) { return axis < 2 ? 0 : AXIS_NOT_PRESENT; }
static void probe_a0_over(void *p) {}

/* The built-in joysticks gameport.c lists; the test's own come first. */
joystick_if_t joystick_standard = {"A", probe_init, probe_close, probe_read_a, probe_write, probe_axis, probe_a0_over};
joystick_if_t joystick_standard_4button = {"B", probe_init, probe_close, probe_read_b, probe_write, probe_axis, probe_a0_over};
joystick_if_t joystick_standard_6button = {"6"};
joystick_if_t joystick_standard_8button = {"8"};
joystick_if_t joystick_ch_flightstick_pro = {"ch"};
joystick_if_t joystick_sw_pad = {"sw"};
joystick_if_t joystick_tm_fcs = {"tm"};

/* ---------------------------------------------------------------- tests */

static void *ports[4];
static int nports;

static void fresh(const char *joystick_place) {
        while (nports)
                gameport_remove(ports[--nports]);
        io_init();
        snprintf(joystick_port, sizeof(joystick_port), "%s", joystick_place);
        joystick_type = 0;
        opened = closed = 0;
}

static void add(const char *place, uint16_t base, int len) { ports[nports++] = gameport_add(place, base, len); }

/* Read after a write, as a driver reads the one-shots it just fired. */
static uint8_t poll(uint16_t port) {
        outb(port, 0);
        return inb(port);
}

/* The motherboard's port with the joystick: the axes it has fire, its buttons show. */
static void test_board_port(void) {
        fresh("board");
        add("board", 0x200, 8);
        gameport_attach_joystick();
        CHECK(!strcmp(gameport_joystick_place(), "board"), "joystick on '%s'", gameport_joystick_place());
        CHECK(poll(0x201) == 0xef, "201h reads %02X", poll(0x201));
        CHECK(poll(0x207) == 0xef, "207h reads %02X: the port answers at 200h-207h", poll(0x207));
        CHECK(opened == 1, "the joystick was opened %d times", opened);
}

/* A port with nothing plugged in reads FFh. */
static void test_empty_port(void) {
        fresh("sound");
        add("board", 0x201, 1);
        add("sound", 0x200, 8);
        gameport_remove(ports[--nports]); /* the card is taken out before the joystick is plugged in */
        snprintf(joystick_port, sizeof(joystick_port), "%s", "nowhere");
        CHECK(poll(0x201) == 0xff, "201h with nothing plugged in reads %02X", poll(0x201));
        CHECK(inb(0x200) == 0xff, "200h answers on a port that has only 201h: %02X", inb(0x200));
}

/* The joystick on the sound card's port: the board's port, empty, at the same address, does not hide it. */
static void test_sound_port(void) {
        fresh("sound");
        add("board", 0x200, 8);
        add("sound", 0x200, 8);
        gameport_attach_joystick();
        CHECK(!strcmp(gameport_joystick_place(), "sound"), "joystick on '%s'", gameport_joystick_place());
        CHECK(poll(0x201) == 0xef, "201h reads %02X", poll(0x201));
        CHECK(opened == 1, "the joystick was opened %d times", opened);
        /* The card goes: the joystick goes with its port. */
        gameport_remove(ports[--nports]);
        CHECK(closed == 1, "the joystick was closed %d times", closed);
        CHECK(!strcmp(gameport_joystick_place(), ""), "joystick on '%s'", gameport_joystick_place());
        CHECK(poll(0x201) == 0xff, "201h reads %02X with the joystick gone", poll(0x201));
}

/* The port the configuration names is not in the machine: the joystick goes to the first one there is. */
static void test_missing_place(void) {
        fresh("sound");
        add("board", 0x200, 8);
        gameport_attach_joystick();
        CHECK(!strcmp(gameport_joystick_place(), "board"), "joystick on '%s'", gameport_joystick_place());
        CHECK(poll(0x201) == 0xef, "201h reads %02X", poll(0x201));
}

/* A new joystick type replaces the one plugged in, on the same port. */
static void test_new_type(void) {
        fresh("sound");
        add("board", 0x200, 8);
        add("sound", 0x200, 8);
        gameport_attach_joystick();
        joystick_type = 1;
        gameport_update_joystick_type();
        CHECK(!strcmp(gameport_joystick_place(), "sound"), "joystick on '%s'", gameport_joystick_place());
        CHECK(poll(0x201) == 0xdf, "201h reads %02X", poll(0x201));
        CHECK(opened == 2 && closed == 1, "opened %d, closed %d", opened, closed);
}

/* What the machine has, for people and agents (the MCP server's status). */
static void test_description(void) {
        fresh("sound");
        CHECK(!strcmp(gameport_description(), "none"), "no ports described as '%s'", gameport_description());
        add("board", 0x201, 1);
        add("sound", 0x200, 8);
        gameport_attach_joystick();
        CHECK(!strcmp(gameport_description(), "board at 201h, sound at 200h (joystick)"), "described as '%s'",
              gameport_description());
        gameport_remove(ports[--nports]);
        CHECK(!strcmp(gameport_description(), "board at 201h"), "described as '%s'", gameport_description());
}

/* The ports one by one, for the machine information window. */
static void test_listing(void) {
        const char *place;
        uint16_t base;
        int joystick;

        fresh("gus");
        add("board", 0x200, 8);
        add("gus", 0x201, 1);
        gameport_attach_joystick();
        CHECK(gameport_get(0, &place, &base, &joystick) && !strcmp(place, "board") && base == 0x200 && !joystick,
              "port 0: %s %03X %d", place, base, joystick);
        CHECK(gameport_get(1, &place, &base, &joystick) && !strcmp(place, "gus") && base == 0x201 && joystick,
              "port 1: %s %03X %d", place, base, joystick);
        CHECK(!gameport_get(2, &place, &base, &joystick), "a third port");
}

/* The board's game port, as a device of the board: only when the board has one (gameport_board). */
static void test_board_device(void) {
        void *p;

        fresh("board");
        gameport_board = 0;
        p = gameport_device.init();
        CHECK(p != NULL, "device_add takes NULL for a device that failed");
        CHECK(!strcmp(gameport_description(), "none"), "a board without a game port added one: '%s'",
              gameport_description());
        gameport_device.close(p);

        gameport_board = 1;
        p = gameport_device.init();
        CHECK(!strcmp(gameport_description(), "board at 200h"), "described as '%s'", gameport_description());
        gameport_device.close(p);
        CHECK(!strcmp(gameport_description(), "none"), "after close: '%s'", gameport_description());
}

/* No game port at all: nothing answers and the joystick is nowhere. */
static void test_no_port(void) {
        fresh("board");
        gameport_attach_joystick();
        CHECK(!strcmp(gameport_joystick_place(), ""), "joystick on '%s'", gameport_joystick_place());
        CHECK(opened == 0, "the joystick was opened");
}

int main(void) {
        joystick_init_builtin();

        test_board_port();
        test_empty_port();
        test_sound_port();
        test_missing_place();
        test_new_type();
        test_no_port();
        test_description();
        test_listing();
        test_board_device();
        fresh("board");

        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "game ports: all passed\n");
        return 0;
}
