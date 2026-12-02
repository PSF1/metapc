/*
  Plugin API, board part: what a motherboard's chipset controls (see
  lua-board.h).

    mem_set_mem_state(base, size, state)  where reads and writes of a range
                                          go: the RAM (INTERNAL), the bus
                                          (EXTERNAL: ROMs, cards) or nowhere
                                          (WRITE_DISABLED); base and size in
                                          multiples of 16 KB
    flushmmucache(), flushmmucache_nopc() forget the CPU's cached address
                                          translations after a change of the
                                          memory map
    cpu_cache_int_enabled, cpu_cache_ext_enabled
                                          the CPU's internal and external
                                          (board) caches on or off; call
                                          cpu_update_waitstates() after a
                                          change
    mem_a20_alt, mem_a20_recalc()         the A20 gate the chipset controls
                                          (bit 1 of port 92h); call
                                          mem_a20_recalc() after a change
    softresetx86(), cpu_set_edx()         reset the CPU (bit 0 of port 92h),
                                          as the keyboard controller does
    mem_window(index, base, size, ram_offset, ram_size)
                                          show the RAM from ram_offset at
                                          [base, base + size), repeated every
                                          ram_size bytes, or nothing there if
                                          ram_size is 0 (DRAM bank decoding;
                                          above 1 MB only, see lua-memwin.h);
                                          size 0 takes window index out
    mem_size                              the machine's RAM, in KB
*/
#include <stddef.h>
#include <stdint.h>

#include <lua.h>

#include "ibm.h"
#include "cpu.h"
#include "mem.h"
#include "x86.h"
#include "lua-bridge.h"
#include "lua-board.h"
#include "lua-memwin.h"

typedef struct pcem_board_t {
        void (*mem_set_mem_state)(uint32_t base, uint32_t size, int state);
        void (*flushmmucache)(void);
        void (*flushmmucache_nopc)(void);
        int *cpu_cache_int_enabled, *cpu_cache_ext_enabled;
        void (*cpu_update_waitstates)(void);
        int *mem_a20_alt;
        void (*mem_a20_recalc)(void);
        void (*softresetx86)(void);
        void (*cpu_set_edx)(void);
        int (*mem_window)(int index, uint32_t base, uint32_t size, uint32_t ram_offset, uint32_t ram_size);
        int *mem_size;
} pcem_board_t;

static const char board_cdef[] = "typedef struct pcem_board_t {\n"
                                 "        void (*mem_set_mem_state)(uint32_t base, uint32_t size, int state);\n"
                                 "        void (*flushmmucache)(void);\n"
                                 "        void (*flushmmucache_nopc)(void);\n"
                                 "        int *cpu_cache_int_enabled, *cpu_cache_ext_enabled;\n"
                                 "        void (*cpu_update_waitstates)(void);\n"
                                 "        int *mem_a20_alt;\n"
                                 "        void (*mem_a20_recalc)(void);\n"
                                 "        void (*softresetx86)(void);\n"
                                 "        void (*cpu_set_edx)(void);\n"
                                 "        int (*mem_window)(int index, uint32_t base, uint32_t size, uint32_t ram_offset,\n"
                                 "                          uint32_t ram_size);\n"
                                 "        int *mem_size;\n"
                                 "} pcem_board_t;\n";

static pcem_board_t board;

static void board_init(void) {
        board.mem_set_mem_state = mem_set_mem_state;
        board.flushmmucache = flushmmucache;
        board.flushmmucache_nopc = flushmmucache_nopc;
        board.cpu_cache_int_enabled = &cpu_cache_int_enabled;
        board.cpu_cache_ext_enabled = &cpu_cache_ext_enabled;
        board.cpu_update_waitstates = cpu_update_waitstates;
        board.mem_a20_alt = &mem_a20_alt;
        board.mem_a20_recalc = mem_a20_recalc;
        board.softresetx86 = softresetx86;
        board.cpu_set_edx = cpu_set_edx;
        board.mem_window = lua_mem_window;
        board.mem_size = &mem_size;
}

static void push_layout(lua_State *L) {
        lua_newtable(L);
        LUA_LAYOUT_SIZE(L, pcem_board_t);
        LUA_LAYOUT_FIELD(L, pcem_board_t, flushmmucache_nopc);
        LUA_LAYOUT_FIELD(L, pcem_board_t, cpu_cache_ext_enabled);
        LUA_LAYOUT_FIELD(L, pcem_board_t, cpu_update_waitstates);
        LUA_LAYOUT_FIELD(L, pcem_board_t, mem_a20_alt);
        LUA_LAYOUT_FIELD(L, pcem_board_t, cpu_set_edx);
        LUA_LAYOUT_FIELD(L, pcem_board_t, mem_window);
        LUA_LAYOUT_FIELD(L, pcem_board_t, mem_size);
}

void lua_board_push(lua_State *L) {
        board_init();
        lua_bridge_push_part(L, "pcem_board_t *", &board, board_cdef, push_layout);
}

void lua_board_push_mem_states(lua_State *L) {
        static const struct {
                const char *name;
                int value;
        } states[] = {
                {"READ_ANY", MEM_READ_ANY},
                {"READ_INTERNAL", MEM_READ_INTERNAL},
                {"READ_EXTERNAL", MEM_READ_EXTERNAL},
                {"WRITE_ANY", MEM_WRITE_ANY},
                {"WRITE_INTERNAL", MEM_WRITE_INTERNAL},
                {"WRITE_EXTERNAL", MEM_WRITE_EXTERNAL},
                {"WRITE_DISABLED", MEM_WRITE_DISABLED},
        };
        size_t c;

        lua_newtable(L);
        for (c = 0; c < sizeof(states) / sizeof(states[0]); c++) {
                lua_pushinteger(L, states[c].value);
                lua_setfield(L, -2, states[c].name);
        }
}
