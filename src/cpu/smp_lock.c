/*
  MetaPC multiprocessor boards (Copyright 2026 Pedro A. Pelaez, GPL v2): the I/O lock, which
  the CPUs take to reach the devices while they run at the same time on their own threads
  (smp.h). On its own, without the rest of cpu/smp.c, for the programs that test the ports and
  the memory.
*/

#include <stddef.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <sched.h>
#endif
#include "smp.h"

volatile int smp_concurrent;

void smp_cpu_relax(void) {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#elif defined(__aarch64__)
        __asm__ volatile("yield");
#endif
}

void smp_yield(void) {
#ifdef _WIN32
        SwitchToThread();
#else
        sched_yield();
#endif
}

/*The thread that holds the lock, and how many times over*/
static void *volatile io_owner;
static int io_depth;
static __thread char io_token; /*its address tells the threads apart*/

void smp_io_lock(void) {
        void *me = &io_token;
        int spins = 0;

        if (__atomic_load_n(&io_owner, __ATOMIC_RELAXED) == me) {
                io_depth++;
                return;
        }
        for (;;) {
                void *none = NULL;

                if (__atomic_compare_exchange_n(&io_owner, &none, me, 0, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
                        break;
                smp_cpu_relax();
                if (++spins >= 10000) {
                        smp_yield();
                        spins = 0;
                }
        }
        io_depth = 1;
}

void smp_io_unlock(void) {
        if (--io_depth == 0)
                __atomic_store_n(&io_owner, NULL, __ATOMIC_RELEASE);
}
