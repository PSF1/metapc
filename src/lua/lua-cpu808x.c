/*
  Bridge between the emulator and a Lua 8088/8086 core ("cpu808x" plugins).

  The Lua core works directly on the emulator's own state through the LuaJIT
  FFI: the bridge below holds pointers to the CPU registers, the internal
  state of the core (cpu808x_t, shared with the C core in 808x.c), the PIC,
  the timer and the memory lookup tables, and the C functions the core calls
  (memory and port access, segment loads, the 8087). Nothing is copied, so the
  C core and the Lua core can take over from each other at any point.
*/
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "cpu808x.h"
#include "lua-engine.h"
#include "lua-cpu808x.h"

#include <pcem/logging.h>

extern int is8086, nmi, ins, tempc;
extern uint32_t oldss, easeg, rmdat;
extern uint64_t xt_cpu_multi;
void execx86(int cycs);

typedef struct cpu808x_bridge_t {
        cpu808x_t *x;
        x86reg *regs;
        uint32_t *pc, *oldpc, *eaaddr;
        uint16_t *flags;
        int8_t *ssegs;
        int *cyc; /*cpu_state._cycles*/
        int8_t *rm_mod_reg;
        x86seg *seg_cs, *seg_ds, *seg_es, *seg_ss;
        uint32_t *easeg, *rmdat, *oldss;
        int *tempc, *is8086, *hasfpu, *nmi, *nmi_enable, *nmi_mask, *ins, *insc;
        PIC *pic;
        uint64_t *tsc, *xt_cpu_multi;
        uint32_t *timer_target;
        uintptr_t **readlookup2, **writelookup2;
        uint8_t (*readmembl)(uint32_t addr);
        void (*writemembl)(uint32_t addr, uint8_t val);
        uint16_t (*readmemwl)(uint32_t addr);
        void (*writememwl)(uint32_t addr, uint16_t val);
        uint8_t (*inb)(uint16_t port);
        void (*outb)(uint16_t port, uint8_t val);
        int (*loadseg)(uint16_t seg, x86seg *s);
        void (*loadcs)(uint16_t seg);
        uint8_t (*picinterrupt)(void);
        void (*timer_process)(void);
        void (*fpu_op)(uint8_t opcode);
} cpu808x_bridge_t;

/*The same declarations for ffi.cdef. Pointers the Lua side only compares or
  indexes are given the type that suits it (the lookup tables are seen as
  arrays of byte pointers). The layout table built below lets the plugin check
  that its view matches the C one.*/
static const char bridge_cdef[] =
        "typedef union { uint32_t l; uint16_t w; struct { uint8_t l, h; } b; } x86reg;\n"
        "typedef struct { uint32_t base; uint32_t limit, limit_raw; uint8_t access, access2; uint16_t seg;\n"
        "                 uint32_t limit_low, limit_high; int checked; } x86seg;\n"
        "typedef struct { uint8_t icw1, icw4, mask, ins, pend, mask2; int icw; uint8_t vector; int read;\n"
        "                 uint8_t level_sensitive; } PIC;\n"
        "typedef struct { int nextcyc, memcycs, cycdiff, fetchcycles, fetchclocks, prefetchw;\n"
        "                 uint16_t prefetchpc; uint8_t prefetchqueue[6];\n"
        "                 int noint, takeint, inhlt, skipnextprint, firstrepcycle, current_diff;\n"
        "                 uint32_t oldds; uint64_t tsc_frac; } cpu808x_t;\n"
        "typedef struct {\n"
        "        cpu808x_t *x;\n"
        "        x86reg *regs;\n"
        "        uint32_t *pc, *oldpc, *eaaddr;\n"
        "        uint16_t *flags;\n"
        "        int8_t *ssegs;\n"
        "        int *cyc;\n"
        "        int8_t *rm_mod_reg;\n"
        "        x86seg *seg_cs, *seg_ds, *seg_es, *seg_ss;\n"
        "        uint32_t *easeg, *rmdat, *oldss;\n"
        "        int *tempc, *is8086, *hasfpu, *nmi, *nmi_enable, *nmi_mask, *ins, *insc;\n"
        "        PIC *pic;\n"
        "        uint64_t *tsc, *xt_cpu_multi;\n"
        "        uint32_t *timer_target;\n"
        "        uint8_t ***readlookup2, ***writelookup2;\n"
        "        uint8_t (*readmembl)(uint32_t addr);\n"
        "        void (*writemembl)(uint32_t addr, uint8_t val);\n"
        "        uint16_t (*readmemwl)(uint32_t addr);\n"
        "        void (*writememwl)(uint32_t addr, uint16_t val);\n"
        "        uint8_t (*inb)(uint16_t port);\n"
        "        void (*outb)(uint16_t port, uint8_t val);\n"
        "        int (*loadseg)(uint16_t seg, x86seg *s);\n"
        "        void (*loadcs)(uint16_t seg);\n"
        "        uint8_t (*picinterrupt)(void);\n"
        "        void (*timer_process)(void);\n"
        "        void (*fpu_op)(uint8_t opcode);\n"
        "} cpu808x_bridge_t;\n";

static cpu808x_bridge_t bridge;

int cpu808x_use_lua = 1;

static lua_State *core_L;
static int core_exec_ref = LUA_NOREF;
static char core_name[256];

static void bridge_init(void) {
        bridge.x = &x808x;
        bridge.regs = cpu_state.regs;
        bridge.pc = &cpu_state.pc;
        bridge.oldpc = &cpu_state.oldpc;
        bridge.eaaddr = &cpu_state.eaaddr;
        bridge.flags = &cpu_state.flags;
        bridge.ssegs = &cpu_state.ssegs;
        bridge.cyc = &cpu_state._cycles;
        bridge.rm_mod_reg = &cpu_state.rm_data.rm_mod_reg.rm;
        bridge.seg_cs = &cpu_state.seg_cs;
        bridge.seg_ds = &cpu_state.seg_ds;
        bridge.seg_es = &cpu_state.seg_es;
        bridge.seg_ss = &cpu_state.seg_ss;
        bridge.easeg = &easeg;
        bridge.rmdat = &rmdat;
        bridge.oldss = &oldss;
        bridge.tempc = &tempc;
        bridge.is8086 = &is8086;
        bridge.hasfpu = &hasfpu;
        bridge.nmi = &nmi;
        bridge.nmi_enable = &nmi_enable;
        bridge.nmi_mask = &nmi_mask;
        bridge.ins = &ins;
        bridge.insc = &insc;
        bridge.pic = &pic;
        bridge.tsc = &tsc;
        bridge.xt_cpu_multi = &xt_cpu_multi;
        bridge.timer_target = &timer_target;
        bridge.readlookup2 = &readlookup2;
        bridge.writelookup2 = &writelookup2;
        bridge.readmembl = readmembl;
        bridge.writemembl = writemembl;
        bridge.readmemwl = readmemwl;
        bridge.writememwl = writememwl;
        bridge.inb = inb;
        bridge.outb = outb;
        bridge.loadseg = loadseg;
        bridge.loadcs = loadcs;
        bridge.picinterrupt = picinterrupt;
        bridge.timer_process = timer_process;
        bridge.fpu_op = cpu808x_fpu_op;
}

#define LAYOUT_SIZE(type)                                                                                                        \
        do {                                                                                                                     \
                lua_pushinteger(L, sizeof(type));                                                                                \
                lua_setfield(L, -2, #type);                                                                                      \
        } while (0)
#define LAYOUT_FIELD(type, field)                                                                                                \
        do {                                                                                                                     \
                lua_pushinteger(L, offsetof(type, field));                                                                       \
                lua_setfield(L, -2, #type "." #field);                                                                           \
        } while (0)

/*{ ["type"] = sizeof, ["type.field"] = offsetof } for everything the cdef
  above describes, so the plugin can refuse to run on a mismatch.*/
static void push_layout(lua_State *L) {
        lua_newtable(L);
        LAYOUT_SIZE(x86reg);
        LAYOUT_SIZE(x86seg);
        LAYOUT_FIELD(x86seg, base);
        LAYOUT_FIELD(x86seg, seg);
        LAYOUT_SIZE(PIC);
        LAYOUT_FIELD(PIC, mask);
        LAYOUT_FIELD(PIC, pend);
        LAYOUT_SIZE(cpu808x_t);
        LAYOUT_FIELD(cpu808x_t, nextcyc);
        LAYOUT_FIELD(cpu808x_t, memcycs);
        LAYOUT_FIELD(cpu808x_t, cycdiff);
        LAYOUT_FIELD(cpu808x_t, fetchcycles);
        LAYOUT_FIELD(cpu808x_t, fetchclocks);
        LAYOUT_FIELD(cpu808x_t, prefetchw);
        LAYOUT_FIELD(cpu808x_t, prefetchpc);
        LAYOUT_FIELD(cpu808x_t, prefetchqueue);
        LAYOUT_FIELD(cpu808x_t, noint);
        LAYOUT_FIELD(cpu808x_t, takeint);
        LAYOUT_FIELD(cpu808x_t, inhlt);
        LAYOUT_FIELD(cpu808x_t, skipnextprint);
        LAYOUT_FIELD(cpu808x_t, firstrepcycle);
        LAYOUT_FIELD(cpu808x_t, current_diff);
        LAYOUT_FIELD(cpu808x_t, oldds);
        LAYOUT_FIELD(cpu808x_t, tsc_frac);
        LAYOUT_SIZE(cpu808x_bridge_t);
        LAYOUT_FIELD(cpu808x_bridge_t, readlookup2);
        LAYOUT_FIELD(cpu808x_bridge_t, fpu_op);
}

int cpu808x_lua_attach(lua_State *L, const char *name) {
        const char *plugin_name;

        bridge_init();

        lua_getfield(L, -1, "init");
        if (!lua_isfunction(L, -1)) {
                pclog("Lua plugin %s: no init function\n", name);
                lua_pop(L, 1);
                return -1;
        }
        lua_pushlightuserdata(L, &bridge);
        lua_pushstring(L, bridge_cdef);
        push_layout(L);
        if (lua_pcall(L, 3, 1, 0)) {
                pclog("Lua plugin %s: init failed: %s\n", name, lua_tostring(L, -1));
                lua_pop(L, 1);
                return -1;
        }
        if (!lua_isfunction(L, -1)) {
                pclog("Lua plugin %s: init must return the exec function\n", name);
                lua_pop(L, 1);
                return -1;
        }
        core_exec_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        core_L = L;

        lua_getfield(L, -1, "name");
        plugin_name = lua_tostring(L, -1);
        snprintf(core_name, sizeof(core_name), "%s", plugin_name ? plugin_name : name);
        lua_pop(L, 1);
        return 0;
}

int cpu808x_lua_load_file(const char *path) {
        lua_State *L = lua_engine_open_plugin(path);

        if (!L)
                return -1;
        if (cpu808x_lua_attach(L, path)) {
                lua_close(L);
                return -1;
        }
        return 0;
}

int cpu808x_lua_ready(void) { return cpu808x_use_lua && core_L && core_exec_ref != LUA_NOREF; }

const char *cpu808x_lua_name(void) { return core_L ? core_name : NULL; }

void cpu808x_lua_exec(int cycs) {
        lua_rawgeti(core_L, LUA_REGISTRYINDEX, core_exec_ref);
        lua_pushinteger(core_L, cycs);
        if (lua_pcall(core_L, 1, 0, 0)) {
                pclog("Lua 808x core %s failed: %s\n", core_name, lua_tostring(core_L, -1));
                pclog("Switching to the built-in C core\n");
                lua_pop(core_L, 1);
                luaL_unref(core_L, LUA_REGISTRYINDEX, core_exec_ref);
                core_exec_ref = LUA_NOREF;
                /*The state is shared, so the C core carries on from where the
                  Lua one stopped; the slice's cycles were already added.*/
                execx86(0);
        }
}
