/*
  Tests for chipsets written as Lua plugins (kind "chipset").

    test-chipset diff CHIPSET COUNT [--plugin FILE] [-v]
        Runs COUNT random programs of port accesses on a chipset, once on
        its C code and once on its Lua plugin, and compares everything the
        chipset does: the values read, the memory states it sets and the
        cache changes. Each program also resets the machine now and then,
        as the emulator does, which starts the chipset again. CHIPSET is
          opti495   plugins/lua/opti495.lua against src/models/opti495.c
          opti802g  plugins/lua/opti802g.lua against 86Box's code for it
                    (86box/opti895.c; see 86box/README.md)

    test-chipset port92 [--plugin FILE] [-v]
        The port 92h of the OPTi 82C802G plugin: the A20 gate and the CPU
        reset (86Box's code for it is not part of the test).

    test-chipset load FILE --expect refused|c|handler-fails [-v]
        Loads one plugin and checks what MetaPC does with it: refused (the
        plugin is not used), c (it loads, but the chipset ends up on its C
        code, as when start() fails) or handler-fails (a port handler raises
        an error: the ports then do nothing and the next start goes to the C
        code). The plugins implement opti495.

  The rest of the emulator is small stand-ins below; the I/O port tables are
  the real ones (src/io.c).
*/
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "opti495.h"
#include "lua-chipset.h"

/* ---- Stand-ins for the rest of the emulator ---- */

static int verbose;

uint8_t *ram;
uint32_t rammask = 0xffffffff;
uintptr_t *readlookup2, *writelookup2;
page_t *pages;
int mem_size = 4096;
PIC pic, pic2;
int pic_intpending;
int nmi, nmi_enable, nmi_mask;
uint64_t tsc;
uint32_t timer_target;
uint64_t xt_cpu_multi;
int ins, insc;
int amstrad_latch;
int cpu_cache_int_enabled, cpu_cache_ext_enabled;
int mem_a20_alt;

static int a20_recalcs, cpu_resets, edx_sets;

uint8_t readmembl(uint32_t addr) { return 0xff; }
void writemembl(uint32_t addr, uint8_t val) {}
uint16_t readmemwl(uint32_t addr) { return 0xffff; }
void writememwl(uint32_t addr, uint16_t val) {}
uint32_t readmemll(uint32_t addr) { return 0xffffffff; }
void writememll(uint32_t addr, uint32_t val) {}
uint8_t picinterrupt() { return 0xff; }
void timer_process() {}
void mem_flush_write_page(uint32_t addr, uint32_t virt) {}
void mem_a20_recalc() { a20_recalcs++; }
void softresetx86() { cpu_resets++; }
void cpu_set_edx() { edx_sets++; }

void pclog(const char *format, ...) {
        if (verbose) {
                va_list ap;
                va_start(ap, format);
                vprintf(format, ap);
                va_end(ap);
        }
}

/* ---- What the chipset does, as a list of events ---- */

enum { EV_READ, EV_MEM_STATE, EV_WAITSTATES, EV_FLUSH, EV_FLUSH_NOPC };
static const char *const event_names[] = {"read", "mem_set_mem_state", "cpu_update_waitstates", "flushmmucache",
                                          "flushmmucache_nopc"};

typedef struct event_t {
        int kind;
        uint32_t a, b, c;
} event_t;

#define MAX_EVENTS 65536
static event_t events[2][MAX_EVENTS];
static int event_count[2];
static int recording; /*which list the events go to*/

static void event(int kind, uint32_t a, uint32_t b, uint32_t c) {
        event_t *e;

        if (event_count[recording] >= MAX_EVENTS) {
                fprintf(stdout, "more than %d events in a program\n", MAX_EVENTS);
                exit(1);
        }
        e = &events[recording][event_count[recording]++];
        e->kind = kind;
        e->a = a;
        e->b = b;
        e->c = c;
}

void mem_set_mem_state(uint32_t base, uint32_t size, int state) { event(EV_MEM_STATE, base, size, state); }
void cpu_update_waitstates() { event(EV_WAITSTATES, cpu_cache_ext_enabled, cpu_cache_int_enabled, 0); }
void flushmmucache() { event(EV_FLUSH, 0, 0, 0); }
void flushmmucache_nopc() { event(EV_FLUSH_NOPC, 0, 0, 0); }

/* ---- The chipsets ---- */

extern void *port_priv[0x10000][2];

void ref86box_opti802g_start(void); /*86box/shim.c*/

static void opti495_c_start(void) {
        lua_chipset_enabled = 0;
        opti495_init();
}

/*Registers a program mostly writes to: the chipset's, and a few around them.*/
static const uint8_t opti495_indexes[] = {0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
                                          0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e};
static const uint8_t opti802g_indexes[] = {0x00, 0x01, 0x02, 0x1f, 0x20, 0x21, 0x22, 0x22, 0x23, 0x23, 0x24, 0x25, 0x26,
                                           0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2d, 0x2e, 0x2f, 0x30, 0xdf,
                                           0xe0, 0xe0, 0xe1, 0xe1, 0xe2, 0xe3, 0xe8, 0xeb, 0xef, 0xf0};
/*Its data ports; the first is the one used most.*/
static const uint16_t opti495_data[] = {0x24};
static const uint16_t opti802g_data[] = {0x24, 0x23, 0xe1, 0xe2};

typedef struct chipset_t {
        const char *name;
        void (*c_start)(void);
        const uint8_t *indexes;
        int index_count;
        const uint16_t *data;
        int data_count;
} chipset_t;

static const chipset_t chipsets[] = {
        {"opti495", opti495_c_start, opti495_indexes, sizeof(opti495_indexes), opti495_data, 1},
        {"opti802g", ref86box_opti802g_start, opti802g_indexes, sizeof(opti802g_indexes), opti802g_data, 4},
};

static const chipset_t *find_chipset(const char *name) {
        size_t c;

        for (c = 0; c < sizeof(chipsets) / sizeof(chipsets[0]); c++)
                if (!strcmp(chipsets[c].name, name))
                        return &chipsets[c];
        return NULL;
}

/* ---- Random programs ---- */

static uint32_t rng;

static uint32_t next_rand(void) {
        /*xorshift32*/
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}

/*Start the chipset as a machine start does: every port handler is taken
  out first.*/
static void start(const chipset_t *chip, int on_lua) {
        io_init();
        if (on_lua) {
                lua_chipset_enabled = 1;
                if (!lua_chipset_start(chip->name)) {
                        fprintf(stdout, "the Lua plugin did not set %s up (run with -v to see why)\n", chip->name);
                        exit(1);
                }
        } else
                chip->c_start();
}

static void run_program(const chipset_t *chip, int seed, int on_lua) {
        int c;

        recording = on_lua;
        event_count[recording] = 0;
        rng = 0x9e3779b9u ^ (uint32_t)(seed * 2654435761u);
        if (!rng)
                rng = 1;
        start(chip, on_lua);
        for (c = 0; c < 400; c++) {
                uint32_t r = next_rand() % 100, v = next_rand();
                uint16_t port = chip->data[(v >> 12) % 4 ? 0 : (v >> 14) % chip->data_count];

                if (r < 30) {
                        outb(0x22, (v & 0x300) ? chip->indexes[(v & 0xff) % chip->index_count] : (v & 0xff));
                } else if (r < 60) {
                        outb(port, v & 0xff);
                } else if (r < 80) {
                        event(EV_READ, port, inb(port), 0);
                } else if (r < 85) {
                        event(EV_READ, 0x22, inb(0x22), 0);
                } else if (r < 90) {
                        /*ports next to the chipset's*/
                        port = 0x20 + (v & 7);
                        event(EV_READ, port, inb(port), 0);
                        outb(port, (v >> 8) & 0xff);
                } else if (r < 95) {
                        /*word accesses go to the byte handlers*/
                        port = (v & 1) ? 0x22 : port;
                        if (v & 2)
                                event(EV_READ, port | 0x10000, inw(port), 0);
                        else
                                outw(port, (v >> 8) & 0xffff);
                } else if (r < 99 || (v & 3)) {
                        outl(0x22, v);
                        event(EV_READ, 0x22 | 0x20000, inl(0x22), 0);
                } else {
                        start(chip, on_lua); /*a reset (one in 400 accesses: it clears all 65536 ports)*/
                }
        }
        /*the state at the end: every register, through every data port*/
        for (c = 0; c < 0x100; c++) {
                int d;

                for (d = 0; d < chip->data_count; d++) {
                        outb(0x22, c);
                        event(EV_READ, chip->data[d] | (c << 16), inb(chip->data[d]), 0);
                }
        }
}

static void print_event(const char *who, event_t *e) {
        fprintf(stdout, "  %s: %s %X %X %X\n", who, event_names[e->kind], e->a, e->b, e->c);
}

static int diff(const chipset_t *chip, int count) {
        int seed, c, total = 0;

        for (seed = 0; seed < count; seed++) {
                run_program(chip, seed, 0);
                run_program(chip, seed, 1);
                for (c = 0; c < event_count[0] || c < event_count[1]; c++) {
                        if (c >= event_count[0] || c >= event_count[1] ||
                            memcmp(&events[0][c], &events[1][c], sizeof(event_t))) {
                                fprintf(stdout, "%s, program %d: event %d differs\n", chip->name, seed, c);
                                if (c < event_count[0])
                                        print_event("C  ", &events[0][c]);
                                if (c < event_count[1])
                                        print_event("Lua", &events[1][c]);
                                return 1;
                        }
                }
                total += event_count[0];
        }
        fprintf(stdout, "%s: %d programs, %d events: the Lua plugin does what the C code does\n", chip->name, count, total);
        return 0;
}

/* ---- Port 92h of the OPTi 82C802G ---- */

static int check(int ok, const char *what) {
        if (!ok)
                fprintf(stdout, "port 92h: %s\n", what);
        return !ok;
}

static int port92(void) {
        int fails = 0;

        mem_a20_alt = 2;
        start(find_chipset("opti802g"), 1);
        fails += check(mem_a20_alt == 0 && inb(0x92) == 0, "A20 not off after a reset");
        a20_recalcs = cpu_resets = edx_sets = 0;
        outb(0x92, 0x02);
        fails += check(mem_a20_alt == 2 && a20_recalcs == 1 && inb(0x92) == 0x02, "bit 1 does not turn A20 on");
        fails += check(cpu_resets == 0, "turning A20 on resets the CPU");
        outb(0x92, 0x02);
        fails += check(a20_recalcs == 1, "A20 recalculated with no change");
        outb(0x92, 0x03);
        fails += check(cpu_resets == 1 && edx_sets == 1 && inb(0x92) == 0x03, "bit 0 set does not reset the CPU");
        outb(0x92, 0x03);
        fails += check(cpu_resets == 1, "bit 0 left set resets the CPU again");
        outb(0x92, 0x02);
        outb(0x92, 0x03);
        fails += check(cpu_resets == 2, "bit 0 set again does not reset the CPU");
        outb(0x92, 0xfc);
        fails += check(mem_a20_alt == 0 && inb(0x92) == 0x00, "bits 7-2 are kept, or A20 is not turned off");
        if (!fails)
                fprintf(stdout, "port 92h: A20 and CPU reset as expected\n");
        return fails != 0;
}

/* ---- Plugins MetaPC does not use, or stops using ---- */

static int start_opti495(void) {
        io_init();
        opti495_init();
        return port_priv[0x22][0] != NULL; /*the C code gives its handlers no data*/
}

static int expect(const char *what) {
        if (!strcmp(what, "c")) {
                lua_chipset_enabled = 1;
                if (start_opti495()) {
                        fprintf(stdout, "the chipset runs on the plugin, expected the C code\n");
                        return 1;
                }
                fprintf(stdout, "the chipset runs on the C code, as expected\n");
                return 0;
        }
        if (!strcmp(what, "handler-fails")) {
                lua_chipset_enabled = 1;
                if (!start_opti495()) {
                        fprintf(stdout, "the chipset runs on the C code, expected the plugin\n");
                        return 1;
                }
                outb(0x22, 0x22); /*the plugin's handler fails*/
                if (inb(0x24) != 0xff) {
                        fprintf(stdout, "a port of the failed plugin did not read FFh\n");
                        return 1;
                }
                if (start_opti495()) {
                        fprintf(stdout, "the failed plugin was started again\n");
                        return 1;
                }
                outb(0x22, 0x22);
                if (inb(0x24) != 0x80) {
                        fprintf(stdout, "the C code did not take over\n");
                        return 1;
                }
                fprintf(stdout, "the failed plugin's ports did nothing and the C code took over, as expected\n");
                return 0;
        }
        fprintf(stdout, "unknown expectation '%s'\n", what);
        return 1;
}

static int load(const char *path) {
        if (lua_chipset_load_file(path)) {
                fprintf(stdout, "cannot load %s (run with -v to see why)\n", path);
                return 1;
        }
        return 0;
}

int main(int argc, char **argv) {
        const char *plugin = NULL, *expectation = NULL;
        char path[1024];
        int c;

        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "-v"))
                        verbose = 1;
                else if (!strcmp(argv[c], "--plugin") && c + 1 < argc)
                        plugin = argv[++c];
                else if (!strcmp(argv[c], "--expect") && c + 1 < argc)
                        expectation = argv[++c];
        }
        if (argc >= 4 && !strcmp(argv[1], "diff")) {
                const chipset_t *chip = find_chipset(argv[2]);

                if (!chip) {
                        fprintf(stdout, "no chipset '%s'\n", argv[2]);
                        return 1;
                }
                snprintf(path, sizeof(path), "%s/%s.lua", TEST_PLUGIN_DIR, chip->name);
                if (load(plugin ? plugin : path))
                        return 1;
                return diff(chip, atoi(argv[3]));
        }
        if (argc >= 2 && !strcmp(argv[1], "port92")) {
                snprintf(path, sizeof(path), "%s/opti802g.lua", TEST_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return port92();
        }
        if (argc >= 3 && !strcmp(argv[1], "load") && expectation) {
                int loaded = !lua_chipset_load_file(argv[2]);

                if (!strcmp(expectation, "refused")) {
                        fprintf(stdout, loaded ? "the plugin was loaded, expected it to be refused\n" : "refused, as expected\n");
                        return loaded;
                }
                if (!loaded) {
                        fprintf(stdout, "cannot load %s (run with -v to see why)\n", argv[2]);
                        return 1;
                }
                return expect(expectation);
        }
        fprintf(stdout, "usage: test-chipset diff opti495|opti802g COUNT [--plugin FILE] [-v]\n"
                        "       test-chipset port92 [--plugin FILE] [-v]\n"
                        "       test-chipset load FILE --expect refused|c|handler-fails [-v]\n");
        return 1;
}
