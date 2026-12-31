/*
  Tests for expansion cards written as C plugins (kind "card", src/cplugin).

    test-card diff CARD COUNT [--plugin DIR] [-v]
        Runs COUNT random programs on a card, once on its built-in C code and
        once on its C plugin, and compares everything the card does: each
        value read from its ports and each sample it plays. A program writes
        and reads the card's ports while the samples go by, and now and then
        the machine starts again, which closes the card and adds it anew, as
        resetpchard() does. CARD is
          cms   plugins/card/cms against src/sound/sound_cms.c

    test-card heard CARD [--plugin DIR]
        That the programs of diff reach the card: they read more than one
        value, and play sound on both channels.

    test-card load DIR --expect refused|c [-v]
        Loads one plugin and checks what MetaPC does with it: refused (the
        plugin is not taken), or c (it is taken, but the card ends up on its C
        code: it does not compile, gives no device, or its init fails; the
        port handlers a failed init set are gone). The plugins implement cms.

    test-card hooks DIR [-v]
        A plugin's own init, close, speed_changed, force_redraw and
        add_status_info run in place of the C code's, with what its init
        returned, each time the machine starts; the card's name, flags,
        settings and available() stay MetaPC's.

  The cards are added with the real device_add() (src/plugin-api/device.c), and
  the I/O port tables are the real ones (src/io.c); the rest of the emulator is
  small stand-ins below.
*/
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "device.h"
#include "io.h"
#include "mem.h"
#include "mem_window.h"
#include "smp.h"
#include "sound.h"
#include "sound_cms.h"
#include "x86.h"
#include "codegen.h"
#include "cpu_plugins.h"
#include "c-plugins.h"

/* ---- Stand-ins for the rest of the emulator ---- */

static int verbose;

void timer_sync_tsc(void) {} /*io.c: no CPU runs here*/
int amstrad_latch;
volatile int smp_concurrent;
void smp_io_lock(void) {}
void smp_io_unlock(void) {}
void pclog(const char *format, ...) {
        if (verbose) {
                va_list ap;
                va_start(ap, format);
                vprintf(format, ap);
                va_end(ap);
        }
}
void error(const char *format, ...) {}
void fatal(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vprintf(format, ap);
        va_end(ap);
        exit(1);
}

/*What the plugin loader (c-plugins.c) needs for CPU and chipset plugins,
  which this test does not load.*/
CPU *cpu_s;
void (*codegen_reset_hook)(void);
int cpu_type_from_name(const char *name) { return -1; }
const char *cpu_type_name(int type) { return "?"; }
int cpu_type_base(int type) { return type; }
int cpu_type_add(const char *name, int like, const char **error) { return -1; }
CPU *cpu_table_get(const char *table) { return NULL; }
int cpu_table_add(const char *table, const CPU *model, const char **error) { return -1; }
void mem_windows_clear(void) {}

/*The settings (device.c): the defaults.*/
int config_get_int(int is_global, char *head, char *name, int def) { return def; }
char *config_get_string(int is_global, char *head, char *name, char *def) { return def; }
static int speed_changes;
static void speed_changed(void) { speed_changes++; }
extern void (*_sound_speed_changed)();

/*The sound (sound.c): the cards' handlers, and the sample being played.*/
int sound_pos_global;
#define MAX_HANDLERS 16
static struct {
        void (*get_buffer)(int32_t *buffer, int len, void *p);
        void *p;
} handlers[MAX_HANDLERS];
static int handler_count;
void sound_add_handler(void (*get_buffer)(int32_t *buffer, int len, void *p), void *p) {
        if (handler_count >= MAX_HANDLERS)
                fatal("too many sound handlers\n");
        handlers[handler_count].get_buffer = get_buffer;
        handlers[handler_count++].p = p;
}

/* ---- What the card does: values read, and samples ---- */

#define MAX_READS 4096
#define MAX_SAMPLES (1 << 18)
static struct {
        uint32_t reads[MAX_READS];
        int read_count;
        int32_t samples[MAX_SAMPLES * 2];
        int sample_count;
} seen[2];
static int recording;

#define FRAME 1200 /*the samples of each buffer the machine plays: 25 ms*/

/*Time goes by: a sample at a time, as sound_poll() does.*/
static void play(int samples) {
        while (samples--) {
                if (++sound_pos_global == FRAME) {
                        int32_t *out = &seen[recording].samples[seen[recording].sample_count * 2];
                        int c;

                        if (seen[recording].sample_count + FRAME > MAX_SAMPLES)
                                fatal("too many samples in a program\n");
                        memset(out, 0, FRAME * 2 * sizeof(int32_t));
                        for (c = 0; c < handler_count; c++)
                                handlers[c].get_buffer(out, FRAME, handlers[c].p);
                        seen[recording].sample_count += FRAME;
                        sound_pos_global = 0;
                }
        }
}

static void read_port(uint16_t port) {
        if (seen[recording].read_count >= MAX_READS)
                fatal("too many reads in a program\n");
        seen[recording].reads[seen[recording].read_count++] = (port << 8) | inb(port);
}

static uint32_t rng;
static uint32_t next_rand(void) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}

/* ---- The cards ---- */

typedef struct card_t {
        const char *name;
        device_t *device;
        void (*step)(uint32_t v, uint32_t w);
} card_t;

/*The Game Blaster: two SAA1099s, each with an index port and a data port, and
  the ports its detection uses.*/
static void cms_step(uint32_t v, uint32_t w) {
        /*the registers that make sound are written more often than the ones that do nothing*/
        static const uint8_t regs[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x10, 0x11,
                                       0x12, 0x14, 0x14, 0x14, 0x15, 0x15, 0x15, 0x16, 0x16, 0x16, 0x1c, 0x1c, 0x18, 0x1f};
        uint16_t chip = 0x220 + (v & 2);

        switch ((v >> 8) & 15) {
        case 0:
                read_port(0x220 + (w & 15));
                break;
        case 1:
                outb(0x220 + (w & 15), w >> 8);
                break;
        case 2:
                outb(0x226 + (w & 1), w >> 8);
                read_port(0x22a + ((w >> 1) & 1));
                break;
        case 3:
                play(1 + (w % 400));
                break;
        default:
                outb(chip + 1, ((w >> 16) & 15) ? regs[(w >> 8) % sizeof(regs)] : w >> 8);
                if (((v >> 12) & 7) == 0)
                        read_port(chip + 1);
                /*mostly on: a chip that is off plays nothing*/
                outb(chip, (inb(chip + 1) == 0x1c && ((w >> 20) & 7)) ? w | 1 : w);
                play((v >> 16) & 63);
        }
}

static const card_t cards[] = {{"cms", &cms_device, cms_step}, {NULL}};

static const card_t *find_card(const char *name) {
        const card_t *card;

        for (card = cards; card->name; card++)
                if (!strcmp(card->name, name))
                        return card;
        return NULL;
}

/*The machine starts, as resetpchard() does; not zero if the card is on the plugin.*/
static int start(const card_t *card, int on_plugin) {
        extern device_t *devices[DEV_MAX];

        device_card_plugin = on_plugin ? c_card_add : NULL;
        device_close_all();
        device_init();
        handler_count = 0;
        io_init();
        device_add(card->device);
        return devices[0] != card->device;
}

static void run_program(const card_t *card, int seed, int on_plugin) {
        int c;

        recording = on_plugin;
        seen[recording].read_count = seen[recording].sample_count = 0;
        sound_pos_global = 0;
        rng = seed * 2654435761u + 1;
        if (start(card, on_plugin) != on_plugin)
                fatal("%s: the card is not on the %s\n", card->name, on_plugin ? "plugin (run with -v to see why)" : "C code");
        for (c = 0; c < 2000; c++) {
                uint32_t v = next_rand(), w = next_rand();

                if (!(v >> 22))
                        start(card, on_plugin);
                else
                        card->step(v, w);
        }
        play(FRAME);
}

static int diff(const card_t *card, int count) {
        int seed, c;

        for (seed = 0; seed < count; seed++) {
                run_program(card, seed, 0);
                run_program(card, seed, 1);
                if (seen[0].read_count != seen[1].read_count || seen[0].sample_count != seen[1].sample_count)
                        fatal("%s: program %d ran differently\n", card->name, seed);
                for (c = 0; c < seen[0].read_count; c++) {
                        if (seen[0].reads[c] != seen[1].reads[c]) {
                                fprintf(stdout, "%s: program %d, read %d (port %03Xh): C code %02X, plugin %02X\n", card->name, seed,
                                        c, seen[0].reads[c] >> 8, seen[0].reads[c] & 0xff, seen[1].reads[c] & 0xff);
                                return 1;
                        }
                }
                for (c = 0; c < seen[0].sample_count * 2; c++) {
                        if (seen[0].samples[c] != seen[1].samples[c]) {
                                fprintf(stdout, "%s: program %d, sample %d, %s: C code %d, plugin %d\n", card->name, seed, c / 2,
                                        (c & 1) ? "right" : "left", seen[0].samples[c], seen[1].samples[c]);
                                return 1;
                        }
                }
        }
        fprintf(stdout, "%s: %d programs, the plugin does what the C code does\n", card->name, count);
        return 0;
}

static int heard(const card_t *card) {
        int seed, c, on = 0, apart = 0, values = 0;

        for (seed = 0; seed < 20; seed++) {
                run_program(card, seed, 1);
                for (c = 0; c < seen[1].sample_count; c++) {
                        on += seen[1].samples[c * 2] && seen[1].samples[c * 2 + 1];
                        apart += seen[1].samples[c * 2] != seen[1].samples[c * 2 + 1];
                }
                for (c = 1; c < seen[1].read_count; c++)
                        values += (seen[1].reads[c] & 0xff) != (seen[1].reads[c - 1] & 0xff);
        }
        fprintf(stdout, "%s: %d samples with sound on both channels, %d with the channels apart, %d changes of the value read\n",
                card->name, on, apart, values);
        return on < 10000 || apart < 10000 || values < 100;
}

/*The Game Blaster: a voice's volume has a half for each side, for its noise as
  for its tone.*/
static int cms_sides(void) {
        static const char *const cores[] = {"C code", "plugin"};
        int on_plugin, noise, side, c, failed = 0;

        for (on_plugin = 0; on_plugin < 2; on_plugin++)
                for (noise = 0; noise < 2; noise++)
                        for (side = 0; side < 2; side++) {
                                const uint8_t regs[][2] = {{0x1c, 1},    {0x00, side ? 0xf0 : 0x0f}, {0x08, 0x80}, {0x10, 4},
                                                           {0x14, !noise}, {0x15, noise}, {0x16, 0}};
                                int heard_at[2] = {0, 0};

                                recording = on_plugin;
                                seen[recording].read_count = seen[recording].sample_count = 0;
                                sound_pos_global = 0;
                                if (start(&cards[0], on_plugin) != on_plugin)
                                        fatal("the card is not on the %s\n", cores[on_plugin]);
                                for (c = 0; c < (int)(sizeof(regs) / sizeof(regs[0])); c++) {
                                        outb(0x221, regs[c][0]);
                                        outb(0x220, regs[c][1]);
                                }
                                play(FRAME * 8);
                                for (c = 0; c < seen[recording].sample_count * 2; c++)
                                        heard_at[c & 1] += seen[recording].samples[c] != 0;
                                if (!heard_at[side] || heard_at[!side]) {
                                        fprintf(stdout, "%s: %s on the %s: %d samples on the left, %d on the right\n",
                                                cores[on_plugin], noise ? "noise" : "a tone", side ? "right" : "left",
                                                heard_at[0], heard_at[1]);
                                        failed = 1;
                                }
                        }
        return failed;
}

/* ---- Plugins MetaPC does not use, or stops using ---- */

static int expect_c(void) {
        extern uint8_t (*port_inb[0x10000][2])(uint16_t addr, void *priv);
        int c;

        /*again after the plugin is dropped: the machine starts as often as the user likes*/
        for (c = 0; c < 2; c++) {
                if (start(&cards[0], 1)) {
                        fprintf(stdout, "the card runs on the plugin, expected the C code\n");
                        return 1;
                }
                if (port_inb[0x224][1] || port_inb[0x230][0]) {
                        fprintf(stdout, "the port handlers of the failed init were left in\n");
                        return 1;
                }
                outb(0x226, 0x5a);
                if (inb(0x224) != 0x7f || inb(0x22a) != 0x5a || handler_count != 1) {
                        fprintf(stdout, "the C code did not take over\n");
                        return 1;
                }
        }
        device_close_all();
        fprintf(stdout, "the card runs on the C code, as expected\n");
        return 0;
}

static int hooks(void) {
        extern device_t *devices[DEV_MAX];
        char status[64] = "";
        int round, fails = 0;

#define CHECK(ok, what)                                                                                                          \
        if (!(ok)) {                                                                                                             \
                fprintf(stdout, "start %d: %s\n", round, what);                                                                  \
                fails++;                                                                                                         \
        }
        for (round = 1; round <= 2; round++) {
                /*the plugin counts in what it reads at port 220h: init 1, speed_changed 10h, force_redraw 40h*/
                CHECK(start(&cards[0], 1), "the card is not on the plugin");
                CHECK(inb(0x220) == 0x01, "the plugin's init did not run once, with a card of its own");
                CHECK(!strcmp(devices[0]->name, cms_device.name) && devices[0]->flags == cms_device.flags &&
                              devices[0]->available == cms_device.available && devices[0]->config == cms_device.config,
                      "the card's name, flags, available or config are not MetaPC's");
                speed_changes = 0;
                device_speed_changed();
                CHECK(inb(0x220) == 0x11 && speed_changes == 1, "the plugin's speed_changed did not run");
                device_force_redraw();
                CHECK(inb(0x220) == 0x51, "the plugin's force_redraw did not run");
                status[0] = 0;
                device_add_status_info(status, sizeof(status));
                CHECK(!strcmp(status, "hooks"), "the plugin's add_status_info did not run");
                sound_pos_global = 0;
                device_close_all();
                CHECK(sound_pos_global == 0x51, "the plugin's close did not run, with what its init returned");
        }
        CHECK(cms_device.close != NULL && !start(&cards[0], 0) && inb(0x224) == 0x7f, "the C code's own device was changed");
#undef CHECK
        if (!fails)
                fprintf(stdout, "the plugin's functions run in place of the C code's\n");
        return fails != 0;
}

static int load(const char *dir) {
        c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
        c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
        if (c_plugins_load_dir(dir)) {
                fprintf(stdout, "cannot load %s (run with -v to see why)\n", dir);
                return 1;
        }
        return 0;
}

int main(int argc, char **argv) {
        const char *plugin = NULL, *expectation = NULL;
        char path[1024];
        int c;

        _sound_speed_changed = speed_changed;
        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "-v"))
                        verbose = 1;
                else if (!strcmp(argv[c], "--plugin") && c + 1 < argc)
                        plugin = argv[++c];
                else if (!strcmp(argv[c], "--expect") && c + 1 < argc)
                        expectation = argv[++c];
        }
        if ((argc >= 4 && !strcmp(argv[1], "diff")) || (argc >= 3 && !strcmp(argv[1], "heard"))) {
                const card_t *card = find_card(argv[2]);

                if (!card) {
                        fprintf(stdout, "no card '%s'\n", argv[2]);
                        return 1;
                }
                snprintf(path, sizeof(path), "%s/%s", TEST_C_PLUGIN_DIR, card->name);
                if (load(plugin ? plugin : path))
                        return 1;
                return !strcmp(argv[1], "diff") ? diff(card, atoi(argv[3])) : heard(card) || (card == cards && cms_sides());
        }
        if (argc >= 3 && !strcmp(argv[1], "hooks"))
                return load(argv[2]) || hooks();
        if (argc >= 3 && !strcmp(argv[1], "load") && expectation) {
                int refused = load(argv[2]);

                if (!strcmp(expectation, "refused")) {
                        fprintf(stdout, refused ? "refused, as expected\n" : "the plugin was taken, expected it to be refused\n");
                        return !refused;
                }
                return refused || expect_c();
        }
        fprintf(stdout, "usage: test-card diff cms COUNT [--plugin DIR] [-v]\n"
                        "       test-card heard cms [--plugin DIR]\n"
                        "       test-card load DIR --expect refused|c [-v]\n"
                        "       test-card hooks DIR [-v]\n");
        return 1;
}

/*The CPU's own variables (cpu_state, ...) are fields of its context (cpu_ctx.h).*/
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX];
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
