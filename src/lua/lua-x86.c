/*
  Plugin API, x86 part: the state of the emulator's x86 CPU (cpu_state, the
  structure every x86 core in MetaPC works on) and the internals of the
  built-in C cores.

  A CPU plugin needs this part only when it works on the same state as a
  built-in C core, so that either one can take over from the other: that is
  what lets a Lua core replace a C one without the rest of the emulator
  noticing, and lets the C core finish a slice if the Lua core fails. A core
  that keeps its own state (a new CPU, or one that is not x86) can ignore it.
*/
#include <stdint.h>

#include <lua.h>
#include <lauxlib.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "cpu808x.h"
#include "x86_ops.h"
#include "mem.h"
#include "386_common.h"
#include "x86_flags.h"
#include "codegen.h"
#include "lua-bridge.h"
#include "lua-x86.h"

extern int tempc;
extern uint32_t oldss, easeg, rmdat;
extern int is8086;
extern int cpu_block_end;

typedef struct pcem_x86_t {
        cpu_state_t *cpu;
        int *hasfpu;

        /*The 8088/8086 C core (src/cpu/808x.c): its internal state, the
          scratch values its helpers share with it, its segment loads and its
          8087 entry point.*/
        cpu808x_t *x808x;
        uint32_t *easeg, *rmdat, *oldss;
        int *tempc, *is8086;
        int (*loadseg)(uint16_t seg, x86seg *s);
        void (*loadcs)(uint16_t seg);
        void (*fpu_op_808x)(uint8_t opcode);

        /*The 386-and-later C core: its instruction functions (indexed by
          opcode | op32, as the core does; they change with the CPU model),
          the mode state the instructions depend on, and exception and
          interrupt delivery.*/
        OpFn **opcodes, **opcodes_0f;
        uint32_t *use32;
        int *stack32;
        uint16_t *cpu_cur_status;
        uint32_t *cr2, *cr3, *cr4;
        x86seg *gdt, *ldt, *idt, *tr;
        int *cpu_block_end, *x86_was_reset, *cpu_end_block_after_ins;
        int *trap;
        uint32_t *abrt_error;
        void (*x86_int)(int num);
        void (*x86_doabrt)(int abrt);
        void (*pmodeint)(int num, int soft);
        uint32_t (*mmutranslate)(uint32_t addr, int rw);

        /*Set by the tests only (see lua-x86.h): a core that sees it set
          calls it after every block it runs.*/
        void (**test_hook)(int ins, int partial);

        /*Helpers that are inline functions in C: an instruction fetch
          through the code cache (sets cpu_state.abrt on a page fault), the
          rebuild of cpu_state.flags from the lazy flags, and the physical
          address of a linear one.*/
        uint32_t (*fetchl)(uint32_t addr);
        void (*flags_rebuild)(void);
        uint32_t (*get_phys)(uint32_t addr);
        /*Machine-level events the core handles between blocks*/
        void (*x86_smi_enter)(void);
        void (*softresetx86)(void);
        void (*cpu_set_edx)(void);
        int *nmi_auto_clear;
        /*Whether the CPU runs on a dynarec, which decides how long a pass of
          a REP instruction is (REP_ITERATIONS in x86_ops_rep.h)*/
        int *cpu_use_dynarec;

        /*The C dynarec's timing model for the CPU (codegen_timing_*, set by
          cpu_set()): fed each instruction of a block as it is compiled, it
          adds the cycles to *timing_block_cycles (codegen_block_cycles).*/
        void (*timing_start)(void);
        void (*timing_prefix)(uint8_t prefix, uint32_t fetchdat);
        void (*timing_opcode)(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc);
        void (*timing_block_start)(void);
        void (*timing_block_end)(void);
        int (*timing_jump_cycles)(void);
        int *timing_block_cycles;

        /*The physical address of a linear one, or 0xffffffff if no page is
          mapped there, without a page fault or any other side effect: for
          code that runs on into the next page, as the C dynarec looks at it
          (get_phys_noabrt())*/
        uint32_t (*get_phys_noabrt)(uint32_t addr);
} pcem_x86_t;

static uint32_t helper_fetchl(uint32_t addr) { return fastreadl(addr); }
static void helper_flags_rebuild(void) { flags_rebuild(); }
/*The physical address of code at a linear address, as the C dynarec finds
  it (exec_recompiler()): get_phys(), which sets cpu_state.abrt for a page
  that is not mapped.*/
static uint32_t helper_get_phys(uint32_t addr) { return get_phys(addr); }
static uint32_t helper_get_phys_noabrt(uint32_t addr) {
        if ((cr0 >> 31) && readlookup2[addr >> 12] == -1 && mmutranslate_noabrt(addr, 0) == 0xffffffff)
                return 0xffffffff;
        return get_phys_noabrt(addr);
}

/*The timing model of the CPU, through the pointers cpu_set() sets*/
static void helper_timing_start(void) { codegen_timing_start(); }
static void helper_timing_prefix(uint8_t prefix, uint32_t fetchdat) { codegen_timing_prefix(prefix, fetchdat); }
static void helper_timing_opcode(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc) {
        codegen_timing_opcode(opcode, fetchdat, op_32, op_pc);
}
static void helper_timing_block_start(void) { codegen_timing_block_start(); }
static void helper_timing_block_end(void) { codegen_timing_block_end(); }
static int helper_timing_jump_cycles(void) { return codegen_timing_jump_cycles(); }

#if defined i386 || defined __i386 || defined __i386__ || defined _X86_
#define CDEF_FP_CONTROL2 "        uint16_t old_fp_control2, new_fp_control2;\n"
#else
#define CDEF_FP_CONTROL2 ""
#endif
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_ || defined __amd64__
#define CDEF_TRUNC_FP_CONTROL "        uint32_t trunc_fp_control;\n"
#else
#define CDEF_TRUNC_FP_CONTROL ""
#endif

static const char x86_cdef[] =
        "typedef union { uint32_t l; uint16_t w; struct { uint8_t l, h; } b; } x86reg;\n"
        "typedef struct { uint32_t base; uint32_t limit, limit_raw; uint8_t access, access2; uint16_t seg;\n"
        "                 uint32_t limit_low, limit_high; int checked; } x86seg;\n"
        "typedef union { uint64_t q; int64_t sq; uint32_t l[2]; int32_t sl[2]; uint16_t w[4]; int16_t sw[4];\n"
        "                uint8_t b[8]; int8_t sb[8]; float f[2]; } MMX_REG;\n"
        "typedef struct cpu_state_t {\n"
        "        x86reg regs[8];\n"
        "        uint8_t tag[8];\n"
        "        x86seg *ea_seg;\n"
        "        uint32_t eaaddr;\n"
        "        int flags_op;\n"
        "        uint32_t flags_res;\n"
        "        uint32_t flags_op1, flags_op2;\n"
        "        uint32_t pc;\n"
        "        uint32_t oldpc;\n"
        "        uint32_t op32;\n"
        "        int TOP;\n"
        "        union { struct { int8_t rm, mod, reg; } rm_mod_reg; uint32_t rm_mod_reg_data; } rm_data;\n"
        "        int8_t ssegs;\n"
        "        int8_t ismmx;\n"
        "        int8_t abrt;\n"
        "        int8_t smi_pending;\n"
        "        int _cycles;\n"
        "        int cpu_recomp_ins;\n"
        "        uint16_t npxs, npxc;\n"
        "        double ST[8];\n"
        "        uint16_t MM_w4[8];\n"
        "        MMX_REG MM[8];\n"
        "        uint32_t old_fp_control, new_fp_control;\n" CDEF_FP_CONTROL2 CDEF_TRUNC_FP_CONTROL
        "        x86seg seg_cs, seg_ds, seg_es, seg_ss, seg_fs, seg_gs;\n"
        "        union { uint32_t l; uint16_t w; } CR0;\n"
        "        uint16_t flags, eflags;\n"
        "        uint32_t smbase;\n"
        "} cpu_state_t;\n"
        "typedef struct { int nextcyc, memcycs, cycdiff, fetchcycles, fetchclocks, prefetchw;\n"
        "                 uint16_t prefetchpc; uint8_t prefetchqueue[6];\n"
        "                 int noint, takeint, inhlt, skipnextprint, firstrepcycle, current_diff;\n"
        "                 uint32_t oldds; uint64_t tsc_frac; } cpu808x_t;\n"
        "typedef int (*OpFn)(uint32_t fetchdat);\n"
        "typedef struct pcem_x86_t {\n"
        "        cpu_state_t *cpu;\n"
        "        int *hasfpu;\n"
        "        cpu808x_t *x808x;\n"
        "        uint32_t *easeg, *rmdat, *oldss;\n"
        "        int *tempc, *is8086;\n"
        "        int (*loadseg)(uint16_t seg, x86seg *s);\n"
        "        void (*loadcs)(uint16_t seg);\n"
        "        void (*fpu_op_808x)(uint8_t opcode);\n"
        "        OpFn **opcodes, **opcodes_0f;\n"
        "        uint32_t *use32;\n"
        "        int *stack32;\n"
        "        uint16_t *cpu_cur_status;\n"
        "        uint32_t *cr2, *cr3, *cr4;\n"
        "        x86seg *gdt, *ldt, *idt, *tr;\n"
        "        int *cpu_block_end, *x86_was_reset, *cpu_end_block_after_ins;\n"
        "        int *trap;\n"
        "        uint32_t *abrt_error;\n"
        "        void (*x86_int)(int num);\n"
        "        void (*x86_doabrt)(int abrt);\n"
        "        void (*pmodeint)(int num, int soft);\n"
        "        uint32_t (*mmutranslate)(uint32_t addr, int rw);\n"
        "        void (**test_hook)(int ins, int partial);\n"
        "        uint32_t (*fetchl)(uint32_t addr);\n"
        "        void (*flags_rebuild)(void);\n"
        "        uint32_t (*get_phys)(uint32_t addr);\n"
        "        void (*x86_smi_enter)(void);\n"
        "        void (*softresetx86)(void);\n"
        "        void (*cpu_set_edx)(void);\n"
        "        int *nmi_auto_clear;\n"
        "        int *cpu_use_dynarec;\n"
        "        void (*timing_start)(void);\n"
        "        void (*timing_prefix)(uint8_t prefix, uint32_t fetchdat);\n"
        "        void (*timing_opcode)(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc);\n"
        "        void (*timing_block_start)(void);\n"
        "        void (*timing_block_end)(void);\n"
        "        int (*timing_jump_cycles)(void);\n"
        "        int *timing_block_cycles;\n"
        "        uint32_t (*get_phys_noabrt)(uint32_t addr);\n"
        "} pcem_x86_t;\n";

static pcem_x86_t x86;

void (*lua_x86_test_hook)(int ins, int partial);

static void x86_init(void) {
        x86.cpu = &cpu_state;
        x86.hasfpu = &hasfpu;
        x86.x808x = &x808x;
        x86.easeg = &easeg;
        x86.rmdat = &rmdat;
        x86.oldss = &oldss;
        x86.tempc = &tempc;
        x86.is8086 = &is8086;
        x86.loadseg = loadseg;
        x86.loadcs = loadcs;
        x86.fpu_op_808x = cpu808x_fpu_op;
        x86.opcodes = &x86_opcodes;
        x86.opcodes_0f = &x86_opcodes_0f;
        x86.use32 = &use32;
        x86.stack32 = &stack32;
        x86.cpu_cur_status = &cpu_cur_status;
        x86.cr2 = &cr2;
        x86.cr3 = &cr3;
        x86.cr4 = &cr4;
        x86.gdt = &gdt;
        x86.ldt = &ldt;
        x86.idt = &idt;
        x86.tr = &tr;
        x86.cpu_block_end = &cpu_block_end;
        x86.x86_was_reset = &x86_was_reset;
        x86.cpu_end_block_after_ins = &cpu_end_block_after_ins;
        x86.trap = &trap;
        x86.abrt_error = &abrt_error;
        x86.x86_int = x86_int;
        x86.x86_doabrt = x86_doabrt;
        x86.pmodeint = pmodeint;
        x86.mmutranslate = mmutranslatereal;
        x86.test_hook = &lua_x86_test_hook;
        x86.fetchl = helper_fetchl;
        x86.flags_rebuild = helper_flags_rebuild;
        x86.get_phys = helper_get_phys;
        x86.x86_smi_enter = x86_smi_enter;
        x86.softresetx86 = softresetx86;
        x86.cpu_set_edx = cpu_set_edx;
        x86.nmi_auto_clear = &nmi_auto_clear;
        x86.cpu_use_dynarec = &cpu_use_dynarec;
        x86.timing_start = helper_timing_start;
        x86.timing_prefix = helper_timing_prefix;
        x86.timing_opcode = helper_timing_opcode;
        x86.timing_block_start = helper_timing_block_start;
        x86.timing_block_end = helper_timing_block_end;
        x86.timing_jump_cycles = helper_timing_jump_cycles;
        x86.timing_block_cycles = &codegen_block_cycles;
        x86.get_phys_noabrt = helper_get_phys_noabrt;
}

static void push_layout(lua_State *L) {
        lua_newtable(L);
        LUA_LAYOUT_SIZE(L, x86reg);
        LUA_LAYOUT_SIZE(L, x86seg);
        LUA_LAYOUT_FIELD(L, x86seg, base);
        LUA_LAYOUT_FIELD(L, x86seg, seg);
        LUA_LAYOUT_FIELD(L, x86seg, checked);
        LUA_LAYOUT_SIZE(L, MMX_REG);
        LUA_LAYOUT_SIZE(L, cpu_state_t);
        LUA_LAYOUT_FIELD(L, cpu_state_t, ea_seg);
        LUA_LAYOUT_FIELD(L, cpu_state_t, eaaddr);
        LUA_LAYOUT_FIELD(L, cpu_state_t, flags_op);
        LUA_LAYOUT_FIELD(L, cpu_state_t, pc);
        LUA_LAYOUT_FIELD(L, cpu_state_t, op32);
        LUA_LAYOUT_FIELD(L, cpu_state_t, TOP);
        LUA_LAYOUT_FIELD(L, cpu_state_t, rm_data);
        LUA_LAYOUT_FIELD(L, cpu_state_t, ssegs);
        LUA_LAYOUT_FIELD(L, cpu_state_t, smi_pending);
        LUA_LAYOUT_FIELD(L, cpu_state_t, _cycles);
        LUA_LAYOUT_FIELD(L, cpu_state_t, npxs);
        LUA_LAYOUT_FIELD(L, cpu_state_t, ST);
        LUA_LAYOUT_FIELD(L, cpu_state_t, MM_w4);
        LUA_LAYOUT_FIELD(L, cpu_state_t, MM);
        LUA_LAYOUT_FIELD(L, cpu_state_t, old_fp_control);
        LUA_LAYOUT_FIELD(L, cpu_state_t, seg_cs);
        LUA_LAYOUT_FIELD(L, cpu_state_t, seg_gs);
        LUA_LAYOUT_FIELD(L, cpu_state_t, CR0);
        LUA_LAYOUT_FIELD(L, cpu_state_t, flags);
        LUA_LAYOUT_FIELD(L, cpu_state_t, eflags);
        LUA_LAYOUT_FIELD(L, cpu_state_t, smbase);
        LUA_LAYOUT_SIZE(L, cpu808x_t);
        LUA_LAYOUT_FIELD(L, cpu808x_t, nextcyc);
        LUA_LAYOUT_FIELD(L, cpu808x_t, prefetchpc);
        LUA_LAYOUT_FIELD(L, cpu808x_t, prefetchqueue);
        LUA_LAYOUT_FIELD(L, cpu808x_t, noint);
        LUA_LAYOUT_FIELD(L, cpu808x_t, current_diff);
        LUA_LAYOUT_FIELD(L, cpu808x_t, oldds);
        LUA_LAYOUT_FIELD(L, cpu808x_t, tsc_frac);
        LUA_LAYOUT_SIZE(L, pcem_x86_t);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, x808x);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, fpu_op_808x);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, opcodes);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, cr2);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, gdt);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, trap);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, mmutranslate);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, test_hook);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, fetchl);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, nmi_auto_clear);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, cpu_use_dynarec);
        LUA_LAYOUT_FIELD(L, pcem_x86_t, get_phys_noabrt);
}

void lua_x86_push(lua_State *L) {
        x86_init();
        lua_bridge_push_part(L, "pcem_x86_t *", &x86, x86_cdef, push_layout);
}
