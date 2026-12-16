/*
  MetaPC multiprocessor boards (Copyright 2026 Pedro A. Pelaez, GPL v2): the
  CPUs taking turns on one core (the built-in dynarec, or the C plugin's
  core that runs the CPU, src/cplugin), their saved contexts, INIT and
  STARTUP (see smp.h).
*/

#include <string.h>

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

extern int cgate16, cgate32, intgatesize;
extern uint32_t abrt_error;
extern void (*cpu_reset_hook)(int hard);
extern int cpu_is_dual_processor;

int smp_cpus = 1;
int smp_cpu = 0;

/*What belongs to one CPU of the core's state. Everything else (the code
  cache, memory, the timers, the CPU model) is the machine's. Values that
  last only within one instruction or one block are left out: CPUs change
  between blocks only.*/
typedef struct smp_context_t {
        cpu_state_t state;
        uint32_t cr2, cr3, cr4;
        uint32_t dr[8];
        x86seg gdt, ldt, idt, tr;
        uint16_t sysenter_cs;
        uint32_t sysenter_eip, sysenter_esp;
        uint16_t cpu_cur_status;
        uint32_t use32;
        int stack32;
        int nmi_enable;
        int trap;
        int cgate16, cgate32, intgatesize;
        int oldcpl;
        uint32_t oldss;
        uint32_t abrt_error;
        int x86_was_reset;
        uint32_t x87_pc_off, x87_op_off;
        uint16_t x87_pc_seg, x87_op_seg;
        uint64_t tsc_read_offset;
        int codegen_flat_ds, codegen_flat_ss;
        int cpu_cache_int_enabled;
} smp_context_t;

enum { SMP_RUNNING = 0, SMP_WAIT_STARTUP };

static struct {
        smp_context_t ctx; /*while the CPU is not running*/
        int run_state;
        int halted; /*stopped on a HLT at the end of its last turn*/
        int init_pending;
        int startup_pending; /*vector + 1, 0 = none*/
        int fresh;           /*its context must be built before it runs (power on, INIT)*/
} cpus[SMP_MAX_CPUS];

static int in_cpu_reset;

static void ctx_save(smp_context_t *c) {
        c->state = cpu_state;
        c->cr2 = cr2;
        c->cr3 = cr3;
        c->cr4 = cr4;
        memcpy(c->dr, dr, sizeof(c->dr));
        c->gdt = gdt;
        c->ldt = ldt;
        c->idt = idt;
        c->tr = tr;
        c->sysenter_cs = sysenter_cs;
        c->sysenter_eip = sysenter_eip;
        c->sysenter_esp = sysenter_esp;
        c->cpu_cur_status = cpu_cur_status;
        c->use32 = use32;
        c->stack32 = stack32;
        c->nmi_enable = nmi_enable;
        c->trap = trap;
        c->cgate16 = cgate16;
        c->cgate32 = cgate32;
        c->intgatesize = intgatesize;
        c->oldcpl = oldcpl;
        c->oldss = oldss;
        c->abrt_error = abrt_error;
        c->x86_was_reset = x86_was_reset;
        c->x87_pc_off = x87_pc_off;
        c->x87_op_off = x87_op_off;
        c->x87_pc_seg = x87_pc_seg;
        c->x87_op_seg = x87_op_seg;
        c->tsc_read_offset = tsc_read_offset;
        c->codegen_flat_ds = codegen_flat_ds;
        c->codegen_flat_ss = codegen_flat_ss;
        c->cpu_cache_int_enabled = cpu_cache_int_enabled;
}

static void ctx_load(const smp_context_t *c) {
        int cache = cpu_cache_int_enabled;
        /*The host's floating point control (MXCSR, x87 control word, FPSCR/FPCR) that the
          recompiler puts back after each conversion is the host's, not the CPU's: a context
          never run (zeroed) would load 0, unmasking every host floating point exception.*/
        uint32_t old_fp_control = cpu_state.old_fp_control;
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_
        uint16_t old_fp_control2 = cpu_state.old_fp_control2;
#endif
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_ || defined __amd64__
        uint32_t trunc_fp_control = cpu_state.trunc_fp_control;
#endif

        cpu_state = c->state;
        cpu_state.old_fp_control = old_fp_control;
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_
        cpu_state.old_fp_control2 = old_fp_control2;
#endif
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_ || defined __amd64__
        cpu_state.trunc_fp_control = trunc_fp_control;
#endif
        /*The rounding control the recompiler loads follows this CPU's x87 control word*/
        codegen_set_rounding_mode((cpu_state.npxc >> 10) & 3);
        cr2 = c->cr2;
        cr3 = c->cr3;
        cr4 = c->cr4;
        memcpy(dr, c->dr, sizeof(dr));
        gdt = c->gdt;
        ldt = c->ldt;
        idt = c->idt;
        tr = c->tr;
        sysenter_cs = c->sysenter_cs;
        sysenter_eip = c->sysenter_eip;
        sysenter_esp = c->sysenter_esp;
        cpu_cur_status = c->cpu_cur_status;
        use32 = c->use32;
        stack32 = c->stack32;
        nmi_enable = c->nmi_enable;
        trap = c->trap;
        cgate16 = c->cgate16;
        cgate32 = c->cgate32;
        intgatesize = c->intgatesize;
        oldcpl = c->oldcpl;
        oldss = c->oldss;
        abrt_error = c->abrt_error;
        x86_was_reset = c->x86_was_reset;
        x87_pc_off = c->x87_pc_off;
        x87_op_off = c->x87_op_off;
        x87_pc_seg = c->x87_pc_seg;
        x87_op_seg = c->x87_op_seg;
        tsc_read_offset = c->tsc_read_offset;
        codegen_flat_ds = c->codegen_flat_ds;
        codegen_flat_ss = c->codegen_flat_ss;
        cpu_cache_int_enabled = c->cpu_cache_int_enabled;
        if (cache != cpu_cache_int_enabled)
                cpu_update_waitstates();

        /*The TLB (the lookup tables) belongs to the CPU that filled it*/
        flushmmucache();
        get_phys_virt = 0xffffffff;
}

/*Makes cpu the running one.*/
static void switch_to(int cpu) {
        if (cpu == smp_cpu)
                return;
        ctx_save(&cpus[smp_cpu].ctx);
        smp_cpu = cpu;
        cpu_is_dual_processor = (cpu != 0);
        ctx_load(&cpus[cpu].ctx);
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
        return apic_cpu_wakeup(c, smp_cpu_if(c)) || cpus[c].ctx.state.smi_pending;
}

/*Runs the running CPU's turn on the core that runs the BSP: a C plugin's core, when the BSP's
  period ran there, or the built-in dynarec.*/
static void run_turn(void) {
#ifdef PCEM_TINYCC
        if (c_cpu_running()) {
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
        uint64_t tsc_end = tsc;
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
        if (cpu == smp_cpu)
                cpu_state.smi_pending = 1;
        else
                cpus[cpu].ctx.state.smi_pending = 1;
}

int smp_cpu_if(int cpu) {
        if (cpu == smp_cpu)
                return (cpu_state.flags & I_FLAG) ? 1 : 0;
        return (cpus[cpu].ctx.state.flags & I_FLAG) ? 1 : 0;
}

int smp_cpu_waiting(int cpu) { return cpu > 0 && cpu < smp_cpus && cpus[cpu].run_state == SMP_WAIT_STARTUP; }

int smp_cpu_busy(int cpu) { return (cpu >= 0 && cpu < smp_cpus) ? act_percent[cpu] : -1; }

void smp_init(int n) {
        int c;

        if (n < 1)
                n = 1;
        if (n > SMP_MAX_CPUS)
                n = SMP_MAX_CPUS;
        smp_cpus = n;
        smp_cpu = 0;
        cpu_is_dual_processor = 0;
        memset(cpus, 0, sizeof(cpus));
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
        if (smp_cpu != 0)
                switch_to(0);
        cpu_reset_hook = NULL;
        cpu_smp_period_hook = NULL;
        cpu_is_dual_processor = 0;
#ifdef PCEM_TINYCC
        c_cpu_contexts = 1;
#endif
        apic_close();
        smp_cpus = 1;
}
