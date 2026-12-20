#ifndef _CPU_CTX_TIME_H_
#define _CPU_CTX_TIME_H_

/*A CPU's time stamp counter (MetaPC, Copyright 2026 Pedro A. Pelaez, GPL v2): the first part of
  its cpu_ctx_t (cpu_ctx.h), here on its own for timer.h, which every file includes and which
  cannot have the CPU's types. The plugin SDK sees the plain variables (timer.h).*/

#ifndef METAPC_C_PLUGIN

#include <stdint.h>

typedef struct cpu_ctx_time_t {
        uint64_t tsc; /*the machine's time while the CPU runs (timer.h)*/
        uint64_t tsc_read_offset;
        int tsc_sync_on, tsc_sync_cycles;
} cpu_ctx_time_t;

struct cpu_ctx_t;

/*cpu_cur: the CPU the host thread runs (cpu_ctx.h), one for each thread; every thread starts on
  the first CPU. cpu_cur_set() points it at another CPU.

  On 64-bit Windows it is kept in TLS slot CPU_CUR_TLS_SLOT of the thread's TEB, which
  cpu_cur_impl.h takes when the process starts, and read with one instruction (gs: on x86-64, x18
  on arm64). MinGW's thread-local variables take three dependent loads, which cost the built-in
  interpreter 7-19%. Elsewhere it is a thread-local variable, one load already.*/
#if defined(_WIN32) && (defined(__x86_64__) || defined(__aarch64__)) && defined(__GNUC__)
#define CPU_CUR_TLS_SLOT 63 /*the last of the TEB's 64*/
#define CPU_CUR_TEB_OFFSET 0x1678 /*TlsSlots, at 0x1480 in a 64-bit TEB, + 63 * 8*/
#define CPU_CUR_STR2(x) #x
#define CPU_CUR_STR(x) CPU_CUR_STR2(x)

/*The read names this, so that it is done again after cpu_cur_set() (which clobbers memory), and
  after any store the compiler cannot tell apart from one to it; otherwise the compiler may keep
  the value.*/
static char cpu_cur_dep __attribute__((unused));

static inline struct cpu_ctx_t *cpu_cur_get(void) {
        struct cpu_ctx_t *p;

#ifdef __x86_64__
        __asm__("movq %%gs:" CPU_CUR_STR(CPU_CUR_TEB_OFFSET) ", %0" : "=r"(p) : "m"(cpu_cur_dep));
#else
        __asm__("ldr %0, [x18, #" CPU_CUR_STR(CPU_CUR_TEB_OFFSET) "]" : "=r"(p) : "m"(cpu_cur_dep));
#endif
        return p;
}

static inline void cpu_cur_set(struct cpu_ctx_t *p) {
#ifdef __x86_64__
        __asm__ volatile("movq %0, %%gs:" CPU_CUR_STR(CPU_CUR_TEB_OFFSET) : : "r"(p) : "memory");
#else
        __asm__ volatile("str %0, [x18, #" CPU_CUR_STR(CPU_CUR_TEB_OFFSET) "]" : : "r"(p) : "memory");
#endif
}
#else
extern __thread struct cpu_ctx_t *cpu_cur_tls;
#define cpu_cur_get() (cpu_cur_tls)
#define cpu_cur_set(p) (cpu_cur_tls = (p))
#endif

#define cpu_cur (cpu_cur_get())

#define tsc (((cpu_ctx_time_t *)cpu_cur)->tsc)
#define tsc_read_offset (((cpu_ctx_time_t *)cpu_cur)->tsc_read_offset)
#define tsc_sync_on (((cpu_ctx_time_t *)cpu_cur)->tsc_sync_on)
#define tsc_sync_cycles (((cpu_ctx_time_t *)cpu_cur)->tsc_sync_cycles)

#endif /* METAPC_C_PLUGIN */

#endif /* _CPU_CTX_TIME_H_ */
