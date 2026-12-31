/*
  The table of what MetaPC gives C plugins (the list is c-exports.h), with
  each entry's address in this build.
*/
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if !defined(_WIN32)
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_ops.h"
#include "x87.h"
#include "x87_timings.h"
#include "386_common.h"
#include "cpu_irq.h"
#include "mem.h"
#include "mem_window.h"
#include "codegen.h"
#include "codegen_allocator.h"
#include "io.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "cpu808x.h"
#include "fdc.h"
#include "fdd.h"
#include "ide.h"
#include "ide_sff8038i.h"
#include "lpt.h"
#include "pci.h"
#include "agp.h"
#include "serial.h"
#include "device.h"
#include "f82c710_upc.h"
#include "keyboard_at.h"
#include "acer386sx.h"
#include "pit.h"
#include "apic.h"
#include "ioapic.h"
#include "smp.h"
#include "sound.h"
#include "c-plugins.h"

#include "c-exports-table.h"

#if defined(__aarch64__) || defined(_M_ARM64)
static void c_export_clear_cache(void *start, void *end) { __builtin___clear_cache((char *)start, (char *)end); }
#endif

/*The address of each variable for a CPU, taken with cpu_cur pointing at it: a variable of each
  CPU (cpu_ctx.h, a macro for a field of *cpu_cur) is that CPU's; any other is the one variable
  there is.*/
#define C_PLUGIN_FUNC(n)
#define C_PLUGIN_FUNC_AS(n, host)
#define C_PLUGIN_DATA(n)                                                                                                         \
        static void *cpu_addr_##n(cpu_ctx_t *ctx) {                                                                              \
                cpu_ctx_t *cur = cpu_cur;                                                                                        \
                void *addr;                                                                                                      \
                                                                                                                                 \
                cpu_cur_set(ctx);                                                                                                \
                addr = (void *)&n;                                                                                               \
                cpu_cur_set(cur);                                                                                                \
                return addr;                                                                                                     \
        }
#define C_PLUGIN_DATA_AS(n, host)                                                                                                \
        static void *cpu_addr_##n(cpu_ctx_t *ctx) {                                                                              \
                cpu_ctx_t *cur = cpu_cur;                                                                                        \
                void *addr;                                                                                                      \
                                                                                                                                 \
                cpu_cur_set(ctx);                                                                                                \
                addr = (void *)&host;                                                                                            \
                cpu_cur_set(cur);                                                                                                \
                return addr;                                                                                                     \
        }
#define C_PLUGIN_TABLE(n)
#define C_PLUGIN_TABLE_PTR(n)                                                                                                    \
        static void *cpu_addr_##n(cpu_ctx_t *ctx) {                                                                              \
                cpu_ctx_t *cur = cpu_cur;                                                                                        \
                void *addr;                                                                                                      \
                                                                                                                                 \
                cpu_cur_set(ctx);                                                                                                \
                addr = (void *)&n;                                                                                               \
                cpu_cur_set(cur);                                                                                                \
                return addr;                                                                                                     \
        }
#include "c-exports.h"
#undef C_PLUGIN_FUNC
#undef C_PLUGIN_FUNC_AS
#undef C_PLUGIN_DATA
#undef C_PLUGIN_DATA_AS
#undef C_PLUGIN_TABLE
#undef C_PLUGIN_TABLE_PTR

/*A variable's address comes from cpu_addr (addr is NULL): see c_export_addr() in c-plugins.c.*/
const c_export_t c_exports[] = {
#define C_PLUGIN_FUNC(n) {#n, (void *)&n, C_EXPORT_FUNC, NULL},
#define C_PLUGIN_FUNC_AS(n, host) {#n, (void *)&host, C_EXPORT_FUNC, NULL},
#define C_PLUGIN_DATA(n) {#n, NULL, C_EXPORT_DATA, cpu_addr_##n},
#define C_PLUGIN_DATA_AS(n, host) {#n, NULL, C_EXPORT_DATA, cpu_addr_##n},
#define C_PLUGIN_TABLE(n) {#n, (void *)n, C_EXPORT_TABLE, NULL},
#define C_PLUGIN_TABLE_PTR(n) {#n, NULL, C_EXPORT_TABLE_PTR, cpu_addr_##n},
#include "c-exports.h"
#undef C_PLUGIN_FUNC
#undef C_PLUGIN_FUNC_AS
#undef C_PLUGIN_DATA
#undef C_PLUGIN_DATA_AS
#undef C_PLUGIN_TABLE
#undef C_PLUGIN_TABLE_PTR
        {NULL, NULL, 0}};
