/*
  What the 808x-class CPU tests give C plugins (src/cplugin): the part of
  MetaPC's list (c-exports.h) that the 8088/8086, 80186/80188 and V20/V30
  plugins use, linked to the tests' stand-ins (test_stubs.c) and to the C
  core under test, rather than the whole list (most of it belongs to parts
  of MetaPC these tests do not build).

  Every name here must be in c-exports.h, with the same kind: the enum below
  is built from that list, and an entry it does not have does not compile.
  A plugin that uses a name of MetaPC's missing here fails to link in the
  tests (TinyCC names it in the log): add it here, and to c-exports.h if it
  is not there either.
*/
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x87.h"
#include "x87_timings.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "cpu808x.h"
#include "io.h"
#include "mem_window.h"

#include "c-exports-table.h"

/*One enumerator per entry of MetaPC's list, by kind.*/
enum {
#define C_PLUGIN_FUNC(n) listed_func_##n,
#define C_PLUGIN_FUNC_AS(n, host) listed_func_##n,
#define C_PLUGIN_DATA(n) listed_data_##n,
#define C_PLUGIN_DATA_AS(n, host) listed_data_##n,
#define C_PLUGIN_TABLE(n) listed_table_##n,
#define C_PLUGIN_TABLE_PTR(n) listed_data_##n,
#include "c-exports.h"
#undef C_PLUGIN_FUNC
#undef C_PLUGIN_FUNC_AS
#undef C_PLUGIN_DATA
#undef C_PLUGIN_DATA_AS
#undef C_PLUGIN_TABLE
#undef C_PLUGIN_TABLE_PTR
        listed_end
};

extern int ins;
extern int nmi;
extern int cpu_block_end;
extern uint32_t easeg; /*oldss, mod1add, mod1seg: the CPU's (cpu_ctx.h)*/
extern uint8_t znptable8[256];

#if defined(_WIN32)
#define FESETROUND FA(fesetround, c_export_fesetround)
#else
#define FESETROUND F(fesetround)
#endif

/*The names given to the plugins: F a function, D a variable, FA and A a
  function and a variable under another name.*/
#define TEST_EXPORTS                                                                                                             \
        /*The C library*/                                                                                                        \
        F(malloc) F(calloc) F(realloc) F(free) F(memset) F(memcpy) F(memmove) F(memcmp) F(strlen) F(strcmp) F(strncmp)           \
        F(strcpy) F(strncpy) F(snprintf) F(vsnprintf) F(rand) F(srand) F(getenv) F(atoi) F(qsort) F(atan2) F(ceil) F(cos)        \
        F(floor) F(fmod) F(log) F(pow) F(sin) F(sqrt) F(tan) F(fabs) FESETROUND                                               \
        /*Logging, memory, ports, interrupts, timers*/                                                                           \
        F(pclog) F(fatal) F(readmembl) F(writemembl) F(readmemwl) F(writememwl) F(inb) F(outb) F(inw) F(outw)                    \
        F(picint) F(picinterrupt) F(timer_process) D(ram) D(rammask) D(readlookup2) D(writelookup2) D(nmi) D(nmi_enable) D(nmi_mask)       \
        D(nmi_auto_clear) D(pic_intpending) D(timer_target) D(tsc)                                                               \
        /*The CPU*/                                                                                                              \
        F(loadseg) F(loadcs) F(x86_int) F(x87_gettag) F(x87_settag) D(cpu_state) D(cpu_block_end) D(cpu_cur_status) D(timing_rr) D(insc) D(easeg) D(oldss) D(mod1add)     \
        D(mod1seg) D(znptable8) D(fpu_type) D(fpucount) D(x87_timings) D(x87_op_off) D(x87_op_seg) D(x87_pc_off) D(x87_pc_seg)   \
        /*The 8088/8086 core*/                                                                                                   \
        F(cpu808x_fpu_op) D(x808x) D(hasfpu) D(is8086) D(pic) D(xt_cpu_multi) A(metapc_ins, ins)                                         \
        FA(metapc_codegen_set_rounding_mode, codegen_set_rounding_mode)

/*Each name is in MetaPC's list, with the same kind.*/
#define F(n) enum { checked_func_##n = listed_func_##n };
#define D(n) enum { checked_data_##n = listed_data_##n };
#define A(n, host) enum { checked_data_##n = listed_data_##n };
#define FA(n, host) enum { checked_func_##n = listed_func_##n };
TEST_EXPORTS
#undef F
#undef D
#undef A
#undef FA

/*A variable's address, as in c-exports.c: one of the CPU's (cpu_ctx.h) is that CPU's.*/
#define F(n)
#define D(n)                                                                                                                     \
        static void *test_addr_##n(cpu_ctx_t *ctx) {                                                                             \
                cpu_ctx_t *cur = cpu_cur;                                                                                        \
                void *addr;                                                                                                      \
                                                                                                                                 \
                cpu_cur_set(ctx);                                                                                                \
                addr = (void *)&n;                                                                                      \
                cpu_cur_set(cur);                                                                                                \
                return addr;                                                                                                     \
        }
#define A(n, host)                                                                                                               \
        static void *test_addr_##n(cpu_ctx_t *ctx) {                                                                             \
                cpu_ctx_t *cur = cpu_cur;                                                                                        \
                void *addr;                                                                                                      \
                                                                                                                                 \
                cpu_cur_set(ctx);                                                                                                \
                addr = (void *)&host;                                                                                      \
                cpu_cur_set(cur);                                                                                                \
                return addr;                                                                                                     \
        }
#define FA(n, host)
TEST_EXPORTS
#undef F
#undef D
#undef A
#undef FA

const c_export_t c_exports[] = {
#define F(n) {#n, (void *)&n, C_EXPORT_FUNC, NULL},
#define D(n) {#n, NULL, C_EXPORT_DATA, test_addr_##n},
#define A(n, host) {#n, NULL, C_EXPORT_DATA, test_addr_##n},
#define FA(n, host) {#n, (void *)&host, C_EXPORT_FUNC, NULL},
        TEST_EXPORTS
#undef F
#undef D
#undef A
#undef FA
        {NULL, NULL, 0}};

/* c-plugins.c also loads chipset plugins, and takes their port handlers and
   RAM windows out when one fails to start. These tests load CPU plugins only:
   stand-ins, so that it links where unused code is not dropped (lld). */
void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv) {}
void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv), void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv) {}
void mem_windows_clear(void) {}
