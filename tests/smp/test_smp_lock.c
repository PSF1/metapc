/*
  The locks the CPUs of a multiprocessor board take while they run at the
  same time on their own threads (src/cpu/smp_lock.c), checked from real
  host threads (Copyright 2026 Pedro A. Pelaez, GPL v2): two threads add to
  plain counters inside the I/O lock and inside the bus lock. A lock that
  lets both in at once, or whose release does not publish the writes made
  under it (a missing barrier on a host that reorders memory accesses, such
  as Arm), loses additions. Also: the locks may be taken again by their
  holder, the bus lock is no lock while the CPUs take turns, and asking for
  the performance cores does no harm.
*/

#include <stdio.h>
#include <stdint.h>
#include "smp.h"
#include "thread.h"

extern int smp_lock_ops;
void smp_bus_lock(void);
void smp_bus_unlock(void);

void pclog(const char *format, ...) { (void)format; }

#define ROUNDS 1000000

/*Plain counters, read and written in two steps (volatile, so the compiler keeps both): only the
  lock keeps the other thread out between them.*/
static volatile uint32_t io_count, io_shadow, bus_count, bus_shadow;
static volatile int start;
static event_t *done[2];
static int failures;

static void worker(void *p) {
        int me = (int)(intptr_t)p, c;

        thread_prefer_performance();
        while (!__atomic_load_n(&start, __ATOMIC_ACQUIRE))
                smp_cpu_relax();
        for (c = 0; c < ROUNDS; c++) {
                uint32_t v;

                smp_io_lock();
                smp_io_lock(); /*again, as a device reached from a device does*/
                v = io_count;
                io_shadow = v;
                io_count = v + 1;
                smp_io_unlock();
                smp_io_unlock();

                smp_bus_lock();
                v = bus_count;
                bus_shadow = v;
                bus_count = v + 1;
                smp_bus_unlock();
        }
        thread_set_event(done[me]);
}

static void expect(const char *what, uint32_t got, uint32_t want) {
        if (got != want) {
                printf("FAIL: %s: %u, want %u\n", what, got, want);
                failures++;
        } else
                printf("ok: %s: %u\n", what, got);
}

int main(void) {
        int c;

        /*Taking turns: the bus lock is no lock, but counts its depth*/
        smp_concurrent = 0;
        smp_bus_lock();
        smp_bus_lock();
        smp_bus_unlock();
        smp_bus_unlock();

        /*The CPUs at the same time, on two threads*/
        smp_concurrent = 1;
        smp_lock_ops = 1;
        for (c = 0; c < 2; c++) {
                done[c] = thread_create_event();
                thread_create(worker, (void *)(intptr_t)c);
        }
        __atomic_store_n(&start, 1, __ATOMIC_RELEASE);
        for (c = 0; c < 2; c++)
                thread_wait_event(done[c], -1);

        /*Each thread's last unlock published its writes: read them under the lock, as a CPU would*/
        smp_io_lock();
        expect("additions inside the I/O lock", io_count, 2 * ROUNDS);
        smp_io_unlock();
        smp_bus_lock();
        expect("additions inside the bus lock", bus_count, 2 * ROUNDS);
        smp_bus_unlock();
        (void)io_shadow;
        (void)bus_shadow;
        return failures ? 1 : 0;
}
