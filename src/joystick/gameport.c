#include <string.h>
#include <stdlib.h>
#include "ibm.h"
#include "device.h"
#include "io.h"
#include "plat-joystick.h"
#include "timer.h"
#include "x86.h"

#include "gameport.h"
#include "joystick_ch_flightstick_pro.h"
#include "joystick_standard.h"
#include "joystick_sw_pad.h"
#include "joystick_tm_fcs.h"

int joystick_type;
/* The game port the joystick is plugged into: "board", "sound" (see gameport.h). */
char joystick_port[16] = "board";

PCEM_API extern joystick_if_t *joystick_list[JOYSTICK_MAX];

void joystick_init_builtin() {
        pcem_add_joystick(&joystick_standard);
        pcem_add_joystick(&joystick_standard_4button);
        pcem_add_joystick(&joystick_standard_6button);
        pcem_add_joystick(&joystick_standard_8button);
        pcem_add_joystick(&joystick_ch_flightstick_pro);
        pcem_add_joystick(&joystick_sw_pad);
        pcem_add_joystick(&joystick_tm_fcs);
}

static joystick_if_t *joystick_get(int joystick) {
        if (joystick < 0 || joystick >= JOYSTICK_MAX || !joystick_list[joystick])
                return joystick_list[0];
        return joystick_list[joystick];
}

char *joystick_get_name(int joystick) {
        if (joystick < 0 || joystick >= JOYSTICK_MAX || !joystick_list[joystick])
                return NULL;
        return joystick_list[joystick]->name;
}

int joystick_get_from_name(char *s) {
        int c;

        for (c = 0; c < JOYSTICK_MAX && joystick_list[c]; c++) {
                if (!strcmp(joystick_list[c]->name, s))
                        return c;
        }
        return -1;
}

int joystick_get_max_joysticks(int joystick) { return joystick_get(joystick)->max_joysticks; }

int joystick_get_axis_count(int joystick) { return joystick_get(joystick)->axis_count; }

int joystick_get_button_count(int joystick) { return joystick_get(joystick)->button_count; }

int joystick_get_pov_count(int joystick) { return joystick_get(joystick)->pov_count; }

char *joystick_get_axis_name(int joystick, int id) { return joystick_get(joystick)->axis_names[id]; }

char *joystick_get_button_name(int joystick, int id) { return joystick_get(joystick)->button_names[id]; }

char *joystick_get_pov_name(int joystick, int id) { return joystick_get(joystick)->pov_names[id]; }

typedef struct gameport_axis_t {
        pc_timer_t timer;
        int axis_nr;
        struct gameport_t *gameport;
} gameport_axis_t;

typedef struct gameport_t {
        char place[16];
        uint16_t base;
        int len;
        uint8_t state;

        gameport_axis_t axis[4];

        joystick_if_t *joystick; /* NULL: nothing plugged in */
        void *joystick_dat;

        struct gameport_t *next;
} gameport_t;

/* The machine's game ports, in the order they were added. */
static gameport_t *gameports = NULL;

static void gameport_time(gameport_t *gameport, int nr, int axis) {
        if (axis == AXIS_NOT_PRESENT) {
                timer_disable(&gameport->axis[nr].timer);
        } else {
                axis += 32768;
                axis = (axis * 100) / 65; /*Axis now in ohms*/
                axis = (axis * 11) / 1000;
                timer_set_delay_u64(&gameport->axis[nr].timer, TIMER_USEC * (axis + 24)); /*max = 11.115 ms*/
        }
}

void gameport_write(uint16_t addr, uint8_t val, void *p) {
        gameport_t *gameport = (gameport_t *)p;
        int c;

        gameport->state |= 0x0f;
        //        pclog("gameport_write : joysticks_present=%i\n", joysticks_present);

        /* An axis with nothing plugged in never times out: its bit stays high. */
        for (c = 0; c < 4; c++)
                gameport_time(gameport, c,
                              gameport->joystick ? gameport->joystick->read_axis(gameport->joystick_dat, c) : AXIS_NOT_PRESENT);

        if (gameport->joystick)
                gameport->joystick->write(gameport->joystick_dat);

        cycles -= ISA_CYCLES(8);
}

uint8_t gameport_read(uint16_t addr, void *p) {
        gameport_t *gameport = (gameport_t *)p;
        uint8_t ret;

        /* The buttons of an empty port read released. */
        ret = gameport->state | (gameport->joystick ? gameport->joystick->read(gameport->joystick_dat) : 0xf0);

        //        pclog("gameport_read: ret=%02x %08x:%08x isa_cycles=%i  %i\n", ret, cs, cpu_state.pc, isa_cycles,
        //        gameport->axis[0].count);

        cycles -= ISA_CYCLES(8);

        return ret;
}

void gameport_timer_over(void *p) {
        gameport_axis_t *axis = (gameport_axis_t *)p;
        gameport_t *gameport = axis->gameport;

        gameport->state &= ~(1 << axis->axis_nr);

        if (axis == &gameport->axis[0] && gameport->joystick)
                gameport->joystick->a0_over(gameport->joystick_dat);
}

static void gameport_plug(gameport_t *gameport) {
        gameport->joystick = joystick_get(joystick_type);
        gameport->joystick_dat = gameport->joystick->init();
}

static void gameport_unplug(gameport_t *gameport) {
        if (gameport->joystick)
                gameport->joystick->close(gameport->joystick_dat);
        gameport->joystick = NULL;
        gameport->joystick_dat = NULL;
}

void *gameport_add(const char *place, uint16_t base, int len) {
        gameport_t *gameport = malloc(sizeof(gameport_t));
        gameport_t **last = &gameports;
        int c;

        memset(gameport, 0, sizeof(gameport_t));
        snprintf(gameport->place, sizeof(gameport->place), "%s", place);
        gameport->base = base;
        gameport->len = len;

        for (c = 0; c < 4; c++) {
                gameport->axis[c].gameport = gameport;
                gameport->axis[c].axis_nr = c;
                timer_add(&gameport->axis[c].timer, gameport_timer_over, &gameport->axis[c], 0);
        }

        io_sethandler(base, len, gameport_read, NULL, NULL, gameport_write, NULL, NULL, gameport);

        while (*last)
                last = &(*last)->next;
        *last = gameport;

        return gameport;
}

void gameport_remove(void *p) {
        gameport_t *gameport = (gameport_t *)p;
        gameport_t **link = &gameports;

        if (!gameport)
                return;
        while (*link && *link != gameport)
                link = &(*link)->next;
        if (*link)
                *link = gameport->next;
        io_removehandler(gameport->base, gameport->len, gameport_read, NULL, NULL, gameport_write, NULL, NULL, gameport);
        gameport_unplug(gameport);
        free(gameport);
}

void gameport_attach_joystick() {
        gameport_t *gameport, *target = NULL;

        for (gameport = gameports; gameport; gameport = gameport->next)
                gameport_unplug(gameport);
        for (gameport = gameports; gameport && !target; gameport = gameport->next)
                if (!strcmp(gameport->place, joystick_port))
                        target = gameport;
        if (!target)
                target = gameports;
        if (target)
                gameport_plug(target);
}

const char *gameport_joystick_place() {
        gameport_t *gameport;

        for (gameport = gameports; gameport; gameport = gameport->next)
                if (gameport->joystick)
                        return gameport->place;
        return "";
}

int gameport_get(int n, const char **place, uint16_t *base, int *joystick) {
        gameport_t *gameport = gameports;

        while (gameport && n--)
                gameport = gameport->next;
        if (!gameport)
                return 0;
        *place = gameport->place;
        *base = gameport->base;
        *joystick = gameport->joystick != NULL;
        return 1;
}

const char *gameport_description() {
        static char text[256];
        gameport_t *gameport;
        int len = 0;

        text[0] = 0;
        for (gameport = gameports; gameport; gameport = gameport->next)
                len += snprintf(text + len, sizeof(text) - len, "%s%s at %Xh%s", len ? ", " : "", gameport->place,
                                gameport->base, gameport->joystick ? " (joystick)" : "");
        if (!len)
                snprintf(text, sizeof(text), "none");
        return text;
}

void gameport_update_joystick_type() {
        gameport_t *gameport;

        for (gameport = gameports; gameport; gameport = gameport->next)
                if (gameport->joystick) {
                        gameport_unplug(gameport);
                        gameport_plug(gameport);
                }
}

/* The motherboard's game port, as a device of the board: the board's init
   adds it, and it is there when the board has one (most had it on a card). */
int gameport_board = 1;

/* What the device holds when the board has no game port: device_add takes NULL for a failure. */
static int no_gameport;

static void *gameport_init() { return gameport_board ? gameport_add(GAMEPORT_BOARD, 0x0200, 0x0008) : &no_gameport; }

static void *gameport_201_init() { return gameport_board ? gameport_add(GAMEPORT_BOARD, 0x0201, 0x0001) : &no_gameport; }

static void gameport_close(void *p) {
        if (p != &no_gameport)
                gameport_remove(p);
}

device_t gameport_device = {"Game port", 0, gameport_init, gameport_close, NULL, NULL, NULL, NULL};

device_t gameport_201_device = {"Game port (port 201h only)", 0, gameport_201_init, gameport_close, NULL, NULL, NULL, NULL};
