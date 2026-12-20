/*
  MetaPC multiprocessor boards (Copyright 2026 Pedro A. Pelaez, GPL v2): the
  CPUs taking turns on one core (the built-in dynarec, or the C plugin's
  core that runs the CPU, src/cplugin), each with its own state, TLB and
  translated code (cpu_ctx.h), INIT and STARTUP (see smp.h).
*/

#include <stddef.h>
#include <string.h>
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif

#include "ibm.h"
#include "x86.h"
#include "x87.h"
#include "cpu.h"
#include "mem.h"
#include "codegen.h"
#include "timer.h"
#include "386_common.h"
#include "cpu_irq.h"
#include "apic.h"
#include "smp.h"
#ifdef PCEM_TINYCC
#include "c-plugins.h"
#endif

extern void (*cpu_reset_hook)(int hard);
extern void makemod1table();

int smp_cpus = 1;

enum { SMP_RUNNING = 0, SMP_WAIT_STARTUP };

/*What the scheduler knows of each CPU. Its state is its cpu_ctx_t (cpu_ctx.h), where it stays
  while other CPUs run.*/
static struct {
        int run_state;
        int halted; /*stopped on a HLT at the end of its last turn*/
        int init_pending;
        int startup_pending; /*vector + 1, 0 = none*/
        int fresh;           /*its state must be built before it runs (power on, INIT)*/
} cpus[SMP_MAX_CPUS];

static int in_cpu_reset;

/*Makes cpu the running one: cpu_cur points at its context.*/
static void switch_to(int cpu) {
        int cache = cpu_cache_int_enabled;

        if (cpu == smp_cpu)
                return;
        cpu_cur_set(&cpu_ctxs[cpu]);
        /*The memory timings follow the running CPU's cache (CR0.CD)*/
        if (cache != cpu_cache_int_enabled)
                cpu_update_waitstates();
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

/*cpu_smp_period_hook: the BSP has run for `ran` cycles; the APs run as long, from the same time.*/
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

static void smp_period(int ran) {
        uint64_t tsc_end = tsc; /*the BSP's: the machine's time*/
        int busy[SMP_MAX_CPUS] = {0};
        int c;

        busy[0] = !(cpu_halted && cs + cpu_state.pc == cpu_halted_pc);
        for (c = 1; c < smp_cpus; c++) {
                if (!wants_to_run(c))
                        continue;
                switch_to(c);
                tsc = tsc_end - ran;
                take_pending();
                if (cpus[c].run_state == SMP_RUNNING) {
                        cycles += ran;
                        cpu_halted = 0;
                        run_turn();
                        cpus[c].halted = cpu_halted && (cs + cpu_state.pc == cpu_halted_pc);
                        busy[c] = !cpus[c].halted;
                } else
                        cycles = 0;
                tsc = tsc_end;
                switch_to(0);
        }
        /*an INIT sent to the BSP (by an AP, or the BSP itself)*/
        if (cpus[0].init_pending) {
                cpus[0].init_pending = 0;
                do_init();
        }
        account_period(busy, ran);
        cpu_halted = 0; /*the BSP's HLT sets it again while it stays stopped*/
}

/*cpu_reset_hook: the machine was reset (hard), or a CPU went through a soft reset (the keyboard
  controller's or port 92h's reset line, a triple fault). On these boards the reset line reaches
  every CPU: the BSP starts the BIOS again and the APs wait for a STARTUP IPI.*/
static void smp_cpu_reset(int hard) {
        int c;

        if (in_cpu_reset)
                return;
        if (smp_cpu != 0) {
                /*An AP reset the machine: the BSP resets when it runs again, the AP stops here.*/
                cpus[0].init_pending = 1;
                cycles = 0;
        } else
                apic_reset_cpu(0);
        for (c = 1; c < smp_cpus; c++) {
                cpus[c].run_state = SMP_WAIT_STARTUP;
                cpus[c].fresh = 1;
                cpus[c].init_pending = 0;
                cpus[c].startup_pending = 0;
                cpus[c].halted = 0;
                apic_reset_cpu(c);
        }
        (void)hard;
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

void smp_init(int n) {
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
        apic_init(n);
        cpu_reset_hook = smp_cpu_reset;
        cpu_smp_period_hook = (n > 1) ? smp_period : NULL;
#ifdef PCEM_TINYCC
        /*Only a C core that can run the other CPUs' turns runs the CPU now*/
        c_cpu_contexts = n;
#endif
        pclog("SMP: %i CPU(s) with local APICs\n", n);
}

void smp_close(void) {
        switch_to(0);
        cpu_reset_hook = NULL;
        cpu_smp_period_hook = NULL;
        mem_set_cpus(1);
#ifdef PCEM_TINYCC
        c_cpu_contexts = 1;
#endif
        apic_close();
        smp_cpus = 1;
}
