/*
  MetaPC multiprocessor boards (Copyright 2026 Pedro A. Pelaez, GPL v2): the
  CPUs, each with its own state, TLB and translated code (cpu_ctx.h), on the
  core that runs the BSP (the built-in dynarec, or the C plugin's core,
  src/cplugin); the APs on host threads of their own or taking turns with the
  BSP on its thread; INIT and STARTUP (see smp.h).
*/

#include <stddef.h>
#include <stdint.h>
#include <string.h>
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif

#include "ibm.h"
#include "x86.h"
#include "x87.h"
#include "cpu.h"
#include "mem.h"
#include "device.h"
#include "model.h"
#include "codegen.h"
#include "timer.h"
#include "386_common.h"
#include "cpu_irq.h"
#include "apic.h"
#include "smp.h"
#include "thread.h"
#ifdef PCEM_TINYCC
#include "c-plugins.h"
#endif

extern void (*cpu_reset_hook)(int hard);
extern void makemod1table();

/*smp_cpus: in 386_common.c, with the CPUs' contexts*/

enum { SMP_RUNNING = 0, SMP_WAIT_STARTUP };

/*Where each CPU has its SMBASE after a reset; an INIT leaves it as it is.*/
#define SMBASE_RESET 0x30000

/*What the scheduler knows of each CPU. Its state is its cpu_ctx_t (cpu_ctx.h), where it stays
  while other CPUs run.*/
static struct {
        int run_state;
        int halted; /*stopped on a HLT at the end of its last turn*/
        int init_pending;
        int startup_pending; /*vector + 1, 0 = none*/
        int fresh;           /*its state must be built before it runs (power on, INIT)*/
} cpus[SMP_MAX_CPUS];

/*Set while a thread puts its CPU through a reset of its own (INIT), which is not the board's*/
static __thread int in_cpu_reset;

/*The APs run on their own threads (smp_init()).*/
static int smp_threads;

/*Makes cpu the running one: cpu_cur points at its context.*/
static void switch_to(int cpu) {
        if (cpu == smp_cpu)
                return;
        cpu_cur_set(&cpu_ctxs[cpu]);
}

/*Clears the state of the AP cpu_cur points at, as at power on: what it keeps is what MetaPC set
  up for it once, its TLB, pages and code cache (mem_set_cpus(), codegen_init()), and the host's
  floating point control (a context never run would unmask every host floating point
  exception).*/
static void ctx_clear(void) {
        cpu_ctx_t *ctx = cpu_cur;
        cpu_ctx_t keep = *ctx;

        /*the fields before the TLB*/
        memset(ctx, 0, (uint8_t *)&readlookup - (uint8_t *)ctx);
        ctx->index = keep.index;
        nmi_enable = 1;
        recomp_page = -1;
        cpu_state.smbase = SMBASE_RESET;
        get_phys_virt = 0xffffffff;
        ctx->state.old_fp_control = keep.state.old_fp_control;
        ctx->state.new_fp_control = keep.state.new_fp_control;
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_
        ctx->state.old_fp_control2 = keep.state.old_fp_control2;
        ctx->state.new_fp_control2 = keep.state.new_fp_control2;
#endif
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_ || defined __amd64__
        ctx->state.trunc_fp_control = keep.state.trunc_fp_control;
#endif
}

/*INIT of the running CPU: the state of a reset, the A20 mask and the x87 left as they are.*/
static void do_init(void) {
        uint32_t mask = rammask;

        in_cpu_reset = 1;
        softresetx86();
        in_cpu_reset = 0;
        rammask = mask;
        cpu_set_edx();
        cpu_state.smi_pending = 0;
        nmi_enable = 1;
        apic_reset_cpu(smp_cpu);
}

/*Handles what was sent to the running CPU while it was not running: INIT, then STARTUP.*/
static void take_pending(void) {
        int c = smp_cpu;
        int locked = smp_concurrent;

        if (locked)
                smp_io_lock();
        if (cpus[c].fresh || cpus[c].init_pending) {
                cpus[c].fresh = 0;
                cpus[c].init_pending = 0;
                do_init();
                if (c != 0)
                        cpus[c].run_state = SMP_WAIT_STARTUP; /*a STARTUP sent after the INIT is still pending*/
        }
        if (cpus[c].startup_pending) {
                uint8_t vector = cpus[c].startup_pending - 1;

                cpus[c].startup_pending = 0;
                if (cpus[c].run_state == SMP_WAIT_STARTUP) {
                        cpus[c].run_state = SMP_RUNNING;
                        loadcs(vector << 8);
                        cpu_state.pc = 0;
                        cpus[c].halted = 0;
                }
        }
        if (locked)
                smp_io_unlock();
}

static int wants_to_run(int c) {
        if (cpus[c].init_pending || cpus[c].startup_pending)
                return 1;
        if (cpus[c].run_state != SMP_RUNNING)
                return 0;
        if (!cpus[c].halted)
                return 1;
        return apic_cpu_wakeup(c, smp_cpu_if(c)) || cpu_ctxs[c].state.smi_pending;
}

/*Runs the running CPU's turn on the core that runs the BSP: a C plugin's core, when the BSP's
  period ran there, or the built-in dynarec.*/
static void run_turn(void) {
#ifdef PCEM_TINYCC
        if (c_cpu_can_run(smp_cpu)) {
                c_cpu_run();
                return;
        }
#endif
        exec386_dynarec_run();
}

/*How busy each CPU is: the cycles of its turns that did not end stopped on a HLT, over windows
  of half a second of emulated time.*/
static uint64_t act_busy[SMP_MAX_CPUS], act_total;
static int act_percent[SMP_MAX_CPUS];

static void account_period(const int *busy, int ran) {
        int c;

        for (c = 0; c < smp_cpus; c++)
                if (busy[c])
                        act_busy[c] += ran;
        act_total += ran;
        if (act_total >= (uint64_t)cpu_get_speed() / 2) {
                for (c = 0; c < smp_cpus; c++) {
                        act_percent[c] = (int)((act_busy[c] * 100 + act_total / 2) / act_total);
                        act_busy[c] = 0;
                }
                act_total = 0;
        }
}

/*Runs the running CPU, an AP, for a period of cycs cycles: what was sent to it first. Non-zero if
  it was busy (it did not end the period stopped on a HLT).*/
static int ap_period(int cycs) {
        int c = smp_cpu;

        mem_take_pending_flush(); /*what another CPU asked of its TLB while they ran at the same time*/
        take_pending();
        if (cpus[c].run_state != SMP_RUNNING) {
                cycles = 0;
                return 0;
        }
        cycles += cycs;
        cpu_halted = 0;
        run_turn();
        cpus[c].halted = cpu_halted && (cs + cpu_state.pc == cpu_halted_pc);
        return !cpus[c].halted;
}

/*The end of a period, for the BSP: an INIT sent to it (by an AP, or the BSP itself), how busy
  the CPUs were.*/
static void bsp_period_end(int *busy, int ran) {
        busy[0] = !(cpu_halted && cs + cpu_state.pc == cpu_halted_pc);
        if (cpus[0].init_pending) {
                cpus[0].init_pending = 0;
                do_init();
        }
        account_period(busy, ran);
        cpu_halted = 0; /*the BSP's HLT sets it again while it stays stopped*/
}

/*Taking turns: the BSP has run for `ran` cycles; the APs run as long, from the same time.*/
static void smp_period(int ran) {
        uint64_t tsc_end = tsc; /*the BSP's: the machine's time*/
        int busy[SMP_MAX_CPUS] = {0};
        int c;

        for (c = 1; c < smp_cpus; c++) {
                if (!wants_to_run(c))
                        continue;
                switch_to(c);
                tsc = tsc_end - ran;
                busy[c] = ap_period(ran);
                tsc = tsc_end;
                switch_to(0);
        }
        bsp_period_end(busy, ran);
}

/*Threads: each AP's thread, and what the BSP tells it.*/
static struct {
        thread_t *thread;
        event_t *wake;   /*set when the thread sleeps and the BSP has a period for it*/
        event_t *exited; /*the thread is gone*/
        int go;          /*the last period the BSP gave it, -1 to end the thread*/
        int done;        /*the last period it finished*/
        int sleeping;
        int cycs; /*how long the period is*/
        int busy; /*it did not end the period on a HLT*/
        int launched; /*it runs this period*/
} ap_threads[SMP_MAX_CPUS];
static int period_nr;

/*Waits for the BSP to give the thread a period after `last`: spins for a while, as one comes
  every few microseconds while the CPU is busy, then sleeps. The period, or -1 to end.*/
static int ap_wait(int c, int last) {
        int spins, go;

        for (;;) {
                for (spins = 0; spins < 20000; spins++) {
                        go = __atomic_load_n(&ap_threads[c].go, __ATOMIC_ACQUIRE);
                        if (go != last)
                                return go;
                        smp_cpu_relax();
                }
                __atomic_store_n(&ap_threads[c].sleeping, 1, __ATOMIC_SEQ_CST);
                if (__atomic_load_n(&ap_threads[c].go, __ATOMIC_SEQ_CST) == last)
                        thread_wait_event(ap_threads[c].wake, -1);
                thread_reset_event(ap_threads[c].wake);
                __atomic_store_n(&ap_threads[c].sleeping, 0, __ATOMIC_SEQ_CST);
        }
}

static void ap_thread(void *p) {
        int c = (int)(intptr_t)p;
        int last = 0;

        cpu_cur_set(&cpu_ctxs[c]);
        thread_prefer_performance(); /*on the cores the emulation thread asks for, too*/
        for (;;) {
                int go = ap_wait(c, last);

                if (go < 0)
                        break;
                last = go;
                ap_threads[c].busy = ap_period(ap_threads[c].cycs);
                __atomic_store_n(&ap_threads[c].done, go, __ATOMIC_RELEASE);
        }
        thread_set_event(ap_threads[c].exited);
}

static void ap_tell(int c, int go) {
        __atomic_store_n(&ap_threads[c].go, go, __ATOMIC_SEQ_CST);
        if (__atomic_load_n(&ap_threads[c].sleeping, __ATOMIC_SEQ_CST))
                thread_set_event(ap_threads[c].wake);
}

/*Non-zero if this period the APs can run on their threads: the C plugin's core runs the CPUs,
  and its copy for each AP compiles (here, on the BSP's thread: TinyCC is not reentrant).*/
static int threads_can_run(void) {
#ifdef PCEM_TINYCC
        int c;

        if (!smp_threads || !c_cpu_running())
                return 0;
        for (c = 1; c < smp_cpus; c++)
                if (!c_cpu_can_run(c))
                        return 0;
        return 1;
#else
        return 0;
#endif
}

/*Sets the time of CPU c, which is not running.*/
static void set_tsc(int c, uint64_t t) {
        cpu_ctx_t *cur = cpu_cur;

        cpu_cur_set(&cpu_ctxs[c]);
        tsc = t;
        cpu_cur_set(cur);
}

/*The start of a period: the APs with something to do start it on their threads, from the BSP's
  time now, for cycs cycles.*/
static void aps_start(int cycs) {
        uint64_t start = tsc;
        int c;

        period_nr = period_nr % 0x3fffffff + 1; /*never 0, where the threads start*/
        for (c = 1; c < smp_cpus; c++) {
                ap_threads[c].launched = wants_to_run(c);
                if (!ap_threads[c].launched)
                        continue;
                set_tsc(c, start);
                ap_threads[c].cycs = cycs;
                smp_concurrent = 1;
                ap_tell(c, period_nr);
        }
}

/*The end of a period: the BSP has run for `ran` cycles and waits for the APs it started.*/
static void aps_finish(int ran) {
        uint64_t tsc_end = tsc;
        int busy[SMP_MAX_CPUS] = {0};
        int c;

        for (c = 1; c < smp_cpus; c++) {
                int spins = 0;

                if (!ap_threads[c].launched)
                        continue;
                while (__atomic_load_n(&ap_threads[c].done, __ATOMIC_ACQUIRE) != period_nr) {
                        smp_cpu_relax();
                        if (++spins >= 10000) {
                                smp_yield();
                                spins = 0;
                        }
                }
                busy[c] = ap_threads[c].busy;
                set_tsc(c, tsc_end);
        }
        smp_concurrent = 0;
        mem_take_pending_flush();
        bsp_period_end(busy, ran);
}

/*How the APs ran last (logged when it changes)*/
static int threads_running;

void smp_exec(int cycs) {
        int threads = threads_can_run();
        /*5 us periods taking turns, as the built-in dynarec runs one CPU; 10 us on threads, where
          each period costs a wait for the other CPUs*/
        int cyc_period = cycs / (threads ? 1000 : 2000);

        if (smp_threads && threads != threads_running) {
                threads_running = threads;
                pclog("SMP: the APs run %s\n", threads ? "on their own threads" : "taking turns with the BSP");
        }
        cycles_main += cycs;
        while (cycles_main > 0) {
                int cycles_start, ran;

                cycles += cyc_period;
                cycles_start = cycles;
                if (threads)
                        aps_start(cyc_period);
                run_turn();
                ran = cycles_start - cycles;
                if (threads)
                        aps_finish(ran);
                else
                        smp_period(ran);
                if (TIMER_VAL_LESS_THAN_VAL(timer_target, (uint32_t)tsc))
                        timer_process();
                cycles_main -= ran;
        }
}

static void threads_start(void) {
        int c;

        for (c = 1; c < smp_cpus; c++) {
                ap_threads[c].go = ap_threads[c].done = 0;
                ap_threads[c].sleeping = 0;
                ap_threads[c].wake = thread_create_event();
                ap_threads[c].exited = thread_create_event();
                ap_threads[c].thread = thread_create(ap_thread, (void *)(intptr_t)c);
        }
}

static void threads_stop(void) {
        int c;

        for (c = 1; c < SMP_MAX_CPUS; c++) {
                if (!ap_threads[c].thread)
                        continue;
                ap_tell(c, -1);
                thread_set_event(ap_threads[c].wake);
                thread_wait_event(ap_threads[c].exited, -1);
                thread_destroy_event(ap_threads[c].wake);
                thread_destroy_event(ap_threads[c].exited);
                ap_threads[c].thread = NULL;
        }
}

/*cpu_reset_hook: the machine was reset (hard), or a CPU went through a soft reset (the keyboard
  controller's or port 92h's reset line, a triple fault). On these boards the reset line reaches
  every CPU: the BSP starts the BIOS again and the APs wait for a STARTUP IPI.*/
static void smp_cpu_reset(int hard) {
        int locked = smp_concurrent;
        int c;

        if (in_cpu_reset)
                return;
        if (locked)
                smp_io_lock();
        if (smp_cpu != 0) {
                /*An AP reset the machine: the BSP resets when it runs again, the AP stops here.*/
                cpus[0].init_pending = 1;
                cycles = 0;
        } else
                apic_reset_cpu(0);
        memset(cpu_apic_off, 0, sizeof(cpu_apic_off[0]) * SMP_MAX_CPUS);
        for (c = 1; c < smp_cpus; c++) {
                cpus[c].run_state = SMP_WAIT_STARTUP;
                cpus[c].fresh = 1;
                cpus[c].init_pending = 0;
                cpus[c].startup_pending = 0;
                cpus[c].halted = 0;
                if (hard)
                        cpu_ctxs[c].state.smbase = SMBASE_RESET;
                apic_reset_cpu(c);
        }
        if (locked)
                smp_io_unlock();
}

void smp_send_init(int cpu) {
        if (cpu < 0 || cpu >= smp_cpus)
                return;
        cpus[cpu].init_pending = 1;
        cpus[cpu].startup_pending = 0;
        if (cpu == smp_cpu)
                cycles = 0; /*taken at the end of this turn*/
}

void smp_send_startup(int cpu, uint8_t vector) {
        if (cpu <= 0 || cpu >= smp_cpus)
                return;
        /*Ignored unless the CPU waits for it, or an INIT sent before is still to be taken*/
        if (cpus[cpu].run_state == SMP_WAIT_STARTUP || cpus[cpu].init_pending || cpus[cpu].fresh)
                cpus[cpu].startup_pending = vector + 1;
}

void smp_send_smi(int cpu) {
        if (cpu < 0 || cpu >= smp_cpus)
                return;
        cpu_ctxs[cpu].state.smi_pending = 1;
}

int smp_cpu_if(int cpu) { return (cpu_ctxs[cpu].state.flags & I_FLAG) ? 1 : 0; }

int smp_cpu_waiting(int cpu) { return cpu > 0 && cpu < smp_cpus && cpus[cpu].run_state == SMP_WAIT_STARTUP; }

int smp_cpu_busy(int cpu) { return (cpu >= 0 && cpu < smp_cpus) ? act_percent[cpu] : -1; }

/*The CPUs the boards can have two of: their type in the CPU table.*/
static int smp_cpu_type(void) { return models[model]->cpu[cpu_manufacturer].cpus[cpu].cpu_type; }

static int smp_cpu_is_p6(void) { return smp_cpu_type() == CPU_PENTIUMPRO || smp_cpu_type() == CPU_PENTIUM_2; }

int smp_cpu_has_apic(void) { return smp_cpu_is_p6() || smp_cpu_type() == CPU_PENTIUM || smp_cpu_type() == CPU_PENTIUMMMX; }

void smp_init(int n, int threads) {
        int c;

        if (n < 1)
                n = 1;
        if (n > SMP_MAX_CPUS)
                n = SMP_MAX_CPUS;
        smp_cpus = n;
        cpu_cur_set(&cpu_ctxs[0]);
        memset(cpus, 0, sizeof(cpus));
        /*Each AP: its TLB and pages, its code cache, the BSP's opcode tables (cpu_set() set them up
          for the BSP)*/
        mem_set_cpus(n);
        for (c = 1; c < n; c++) {
                cpu_ctx_t *ctx = &cpu_ctxs[c];

                cpu_cur_set(ctx);
                if (!ctx->codegen_ready) {
#if defined(__APPLE__) && defined(__aarch64__)
                        pthread_jit_write_protect_np(0);
#endif
                        codegen_init();
#if defined(__APPLE__) && defined(__aarch64__)
                        pthread_jit_write_protect_np(1);
#endif
                        ctx->codegen_ready = 1;
                }
                ctx_clear();
                makemod1table();
                codegen_reset();
                ctx->ops = cpu_ctxs[0].ops;
                cpu_cur_set(&cpu_ctxs[0]);
        }
#ifdef PCEM_TINYCC
        c_cpu_cpus_reset();
#endif
        memset(act_busy, 0, sizeof(act_busy));
        act_total = 0;
        for (c = 0; c < SMP_MAX_CPUS; c++)
                act_percent[c] = -1;
        for (c = 1; c < n; c++) {
                cpus[c].run_state = SMP_WAIT_STARTUP;
                cpus[c].fresh = 1;
        }
        memset(cpu_apic_off, 0, sizeof(cpu_apic_off[0]) * SMP_MAX_CPUS);
        cpu_apic_version = smp_cpu_is_p6() ? 0x00040011 : 0x00030011;
        apic_init(n);
        cpu_update_waitstates(); /*the APs' memory timings*/
        cpu_reset_hook = smp_cpu_reset;
        smp_threads = threads && n > 1;
        smp_lock_ops = smp_threads; /*before any code is translated for the machine*/
        threads_running = 0;
        if (smp_threads)
                threads_start();
#ifdef PCEM_TINYCC
        /*Only a C core that can run the other CPUs' turns runs the CPU now*/
        c_cpu_contexts = n;
#endif
        pclog("SMP: %i CPU(s) with local APICs%s\n", n, smp_threads ? ", the APs on their own threads" : "");
}

void smp_close(void) {
        threads_stop();
        smp_threads = 0;
        smp_lock_ops = 0;
        switch_to(0);
        cpu_reset_hook = NULL;
        mem_set_cpus(1);
#ifdef PCEM_TINYCC
        c_cpu_contexts = 1;
#endif
        apic_close();
        smp_cpus = 1;
}
