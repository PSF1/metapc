#ifndef _CPU_CTX_TIME_H_
#define _CPU_CTX_TIME_H_

/*A CPU's time stamp counter (MetaPC, Copyright 2026 Pedro A. Pelaez, GPL v2): the first part of
  its cpu_ctx_t (cpu_ctx.h), here on its own for timer.h, which every file includes and which
  cannot have the CPU's types. The plugin SDK sees the plain variables (timer.h).*/

#ifndef METAPC_C_PLUGIN

#include <stdint.h>

/*How cpu_cur is kept. One host thread runs every CPU, in turns (smp.c), so a plain variable will do:
  a thread-local one costs the built-in interpreter 7-19% on Windows (MinGW reaches a thread's
  variables through three loads). Threads of their own for the CPUs will make it per thread.*/
#define CPU_THREAD_LOCAL

typedef struct cpu_ctx_time_t {
        uint64_t tsc; /*the machine's time while the CPU runs (timer.h)*/
        uint64_t tsc_read_offset;
        int tsc_sync_on, tsc_sync_cycles;
} cpu_ctx_time_t;

struct cpu_ctx_t;
/*The CPU the host thread runs (cpu_ctx.h)*/
extern CPU_THREAD_LOCAL struct cpu_ctx_t *cpu_cur;

#define tsc (((cpu_ctx_time_t *)cpu_cur)->tsc)
#define tsc_read_offset (((cpu_ctx_time_t *)cpu_cur)->tsc_read_offset)
#define tsc_sync_on (((cpu_ctx_time_t *)cpu_cur)->tsc_sync_on)
#define tsc_sync_cycles (((cpu_ctx_time_t *)cpu_cur)->tsc_sync_cycles)

#endif /* METAPC_C_PLUGIN */

#endif /* _CPU_CTX_TIME_H_ */
