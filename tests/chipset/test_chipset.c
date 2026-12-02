/*
  Tests for chipsets written as Lua plugins (kind "chipset").

    test-chipset diff COUNT [--plugin FILE] [-v]
        Runs COUNT random programs of port accesses on the OPTi 82C495, once
        on its C code (src/models/opti495.c) and once on the Lua plugin
        (plugins/lua/opti495.lua), and compares everything the chipset does:
        the values read, the memory states it sets and the cache changes.
        Each program also resets the machine now and then, as the emulator
        does, which starts the chipset again.

    test-chipset load FILE --expect refused|c|handler-fails [-v]
        Loads one plugin and checks what MetaPC does with it: refused (the
        plugin is not used), c (it loads, but the chipset ends up on its C
        code, as when start() fails) or handler-fails (a port handler raises
        an error: the ports then do nothing and the next start goes to the C
        code).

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

uint8_t readmembl(uint32_t addr) { return 0xff; }
void writemembl(uint32_t addr, uint8_t val) {}
uint16_t readmemwl(uint32_t addr) { return 0xffff; }
void writememwl(uint32_t addr, uint16_t val) {}
uint32_t readmemll(uint32_t addr) { return 0xffffffff; }
void writememll(uint32_t addr, uint32_t val) {}
uint8_t picinterrupt() { return 0xff; }
void timer_process() {}
void mem_flush_write_page(uint32_t addr, uint32_t virt) {}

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

#define MAX_EVENTS 4096
static event_t events[2][MAX_EVENTS];
static int event_count[2];
static int recording; /*which list the events go to*/

static void event(int kind, uint32_t a, uint32_t b, uint32_t c) {
        if (event_count[recording] < MAX_EVENTS) {
                event_t *e = &events[recording][event_count[recording]++];
                e->kind = kind;
                e->a = a;
                e->b = b;
                e->c = c;
        }
}

void mem_set_mem_state(uint32_t base, uint32_t size, int state) { event(EV_MEM_STATE, base, size, state); }
void cpu_update_waitstates() { event(EV_WAITSTATES, cpu_cache_ext_enabled, cpu_cache_int_enabled, 0); }
void flushmmucache() { event(EV_FLUSH, 0, 0, 0); }
void flushmmucache_nopc() { event(EV_FLUSH_NOPC, 0, 0, 0); }

/* ---- Random programs ---- */

extern void *port_priv[0x10000][2];

static uint32_t rng;

static uint32_t next_rand(void) {
        /*xorshift32*/
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}

/*Start the chipset as a machine start does. Returns 1 when the Lua plugin
  set it up (its handlers are given a record), 0 for the C code.*/
static int start_chipset(void) {
        io_init();
        opti495_init();
        return port_priv[0x22][0] != NULL;
}

static void run_program(int seed, int on_lua) {
        int c;

        recording = on_lua;
        event_count[recording] = 0;
        lua_chipset_enabled = on_lua;
        rng = 0x9e3779b9u ^ (uint32_t)(seed * 2654435761u);
        if (!rng)
                rng = 1;
        if (start_chipset() != on_lua) {
                fprintf(stdout, "program %d: the chipset was set up by the %s code, not the %s one\n", seed, on_lua ? "C" : "Lua",
                       on_lua ? "Lua" : "C");
                exit(1);
        }
        for (c = 0; c < 400; c++) {
                uint32_t r = next_rand() % 100, v = next_rand();
                uint16_t port;

                if (r < 30) {
                        /*mostly the registers the chipset has, and a few around them*/
                        outb(0x22, (v & 0x300) ? 0x1e + (v & 0xf) + ((v >> 4) & 1) : (v & 0xff));
                } else if (r < 60) {
                        outb(0x24, v & 0xff);
                } else if (r < 80) {
                        event(EV_READ, 0x24, inb(0x24), 0);
                } else if (r < 85) {
                        event(EV_READ, 0x22, inb(0x22), 0);
                } else if (r < 90) {
                        /*ports next to the chipset's: no handler*/
                        port = 0x20 + (v & 7);
                        event(EV_READ, port, inb(port), 0);
                        outb(port, (v >> 8) & 0xff);
                } else if (r < 95) {
                        /*word accesses go to the byte handlers*/
                        port = (v & 1) ? 0x22 : 0x24;
                        if (v & 2)
                                event(EV_READ, port | 0x10000, inw(port), 0);
                        else
                                outw(port, (v >> 8) & 0xffff);
                } else if (r < 99 || (v & 3)) {
                        outl(0x22, v);
                        event(EV_READ, 0x22 | 0x20000, inl(0x22), 0);
                } else {
                        start_chipset(); /*a reset (one in 400 accesses: it clears all 65536 ports)*/
                }
        }
        /*the state at the end: every register*/
        for (c = 0; c < 0x100; c++) {
                outb(0x22, c);
                event(EV_READ, 0x24 | (c << 16), inb(0x24), 0);
        }
}

static void print_event(const char *who, event_t *e) {
        fprintf(stdout, "  %s: %s %X %X %X\n", who, event_names[e->kind], e->a, e->b, e->c);
}

static int diff(int count) {
        int seed, c, total = 0;

        for (seed = 0; seed < count; seed++) {
                run_program(seed, 0);
                run_program(seed, 1);
                for (c = 0; c < event_count[0] || c < event_count[1]; c++) {
                        if (c >= event_count[0] || c >= event_count[1] ||
                            memcmp(&events[0][c], &events[1][c], sizeof(event_t))) {
                                fprintf(stdout, "program %d: event %d differs\n", seed, c);
                                if (c < event_count[0])
                                        print_event("C  ", &events[0][c]);
                                if (c < event_count[1])
                                        print_event("Lua", &events[1][c]);
                                return 1;
                        }
                }
                total += event_count[0];
        }
        fprintf(stdout, "%d programs, %d events: the Lua plugin does what the C code does\n", count, total);
        return 0;
}

static int expect(const char *what) {
        if (!strcmp(what, "c")) {
                lua_chipset_enabled = 1;
                if (start_chipset()) {
                        fprintf(stdout, "the chipset runs on the plugin, expected the C code\n");
                        return 1;
                }
                fprintf(stdout, "the chipset runs on the C code, as expected\n");
                return 0;
        }
        if (!strcmp(what, "handler-fails")) {
                lua_chipset_enabled = 1;
                if (!start_chipset()) {
                        fprintf(stdout, "the chipset runs on the C code, expected the plugin\n");
                        return 1;
                }
                outb(0x22, 0x22); /*the plugin's handler fails*/
                if (inb(0x24) != 0xff) {
                        fprintf(stdout, "a port of the failed plugin did not read FFh\n");
                        return 1;
                }
                if (start_chipset()) {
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

int main(int argc, char **argv) {
        const char *plugin = TEST_CHIPSET_PLUGIN, *expectation = NULL;
        int c, count = 100;

        if (getenv("TEST_CHIPSET_PLUGIN"))
                plugin = getenv("TEST_CHIPSET_PLUGIN");
        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "-v"))
                        verbose = 1;
                else if (!strcmp(argv[c], "--plugin") && c + 1 < argc)
                        plugin = argv[++c];
                else if (!strcmp(argv[c], "--expect") && c + 1 < argc)
                        expectation = argv[++c];
        }
        if (argc >= 3 && !strcmp(argv[1], "diff")) {
                count = atoi(argv[2]);
                if (lua_chipset_load_file(plugin)) {
                        fprintf(stdout, "cannot load %s (run with -v to see why)\n", plugin);
                        return 1;
                }
                return diff(count);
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
        fprintf(stdout, "usage: test-chipset diff COUNT [--plugin FILE] [-v]\n"
               "       test-chipset load FILE --expect refused|c|handler-fails [-v]\n");
        return 1;
}
