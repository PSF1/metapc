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
#include "ide.h"
#include "lpt.h"
#include "pci.h"
#include "serial.h"

#include "c-exports-table.h"

#if defined(__aarch64__) || defined(_M_ARM64)
static void c_export_clear_cache(void *start, void *end) { __builtin___clear_cache((char *)start, (char *)end); }
#endif

const c_export_t c_exports[] = {
#define C_PLUGIN_FUNC(n) {#n, (void *)&n, C_EXPORT_FUNC},
#define C_PLUGIN_FUNC_AS(n, host) {#n, (void *)&host, C_EXPORT_FUNC},
#define C_PLUGIN_DATA(n) {#n, (void *)&n, C_EXPORT_DATA},
#define C_PLUGIN_DATA_AS(n, host) {#n, (void *)&host, C_EXPORT_DATA},
#define C_PLUGIN_TABLE(n) {#n, (void *)n, C_EXPORT_TABLE},
#define C_PLUGIN_TABLE_PTR(n) {#n, (void *)&n, C_EXPORT_TABLE_PTR},
#include "c-exports.h"
#undef C_PLUGIN_FUNC
#undef C_PLUGIN_FUNC_AS
#undef C_PLUGIN_DATA
#undef C_PLUGIN_DATA_AS
#undef C_PLUGIN_TABLE
#undef C_PLUGIN_TABLE_PTR
        {NULL, NULL, 0}};
