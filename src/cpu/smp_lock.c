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

/*cpu_irq.h, which needs the CPU's headers*/
extern int smp_lock_ops;
void smp_bus_lock(void);
void smp_bus_unlock(void);

volatile int smp_concurrent;
int smp_lock_ops;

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

/*The bus lock (cpu_irq.h): held or not, and how many times over, by this thread*/
static volatile int bus_held;
static __thread int bus_depth, bus_taken;

void smp_bus_lock(void) {
        int spins = 0;

        if (bus_depth++)
                return;
        bus_taken = smp_concurrent;
        if (!bus_taken)
                return;
        while (__atomic_exchange_n(&bus_held, 1, __ATOMIC_ACQUIRE)) {
                while (__atomic_load_n(&bus_held, __ATOMIC_RELAXED)) {
                        smp_cpu_relax();
                        if (++spins >= 10000) {
                                smp_yield();
                                spins = 0;
                        }
                }
        }
}

void smp_bus_unlock(void) {
        if (--bus_depth)
                return;
        if (bus_taken)
                __atomic_store_n(&bus_held, 0, __ATOMIC_RELEASE);
}
