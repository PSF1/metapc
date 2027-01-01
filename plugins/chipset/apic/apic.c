/*
  apic.c - The local APIC of the Pentium and Pentium Pro, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/cpu/apic.c, MetaPC's own code: it behaves the same, register
  for register (tests/chipset checks the two against each other).

  Copyright (C) 2026, 2027 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  Each CPU has a local APIC, and sees its own at FEE00000h: registers of 32
  bits at 16-byte boundaries.

    020h       bits 27-24 the APIC's ID
    030h       version (11h, four local vector table entries; a Pentium Pro five)
    080h       task priority; 090h and 0A0h the processor's, which is the
               class of the interrupt in service if that is higher
    0B0h       written: end of the interrupt in service (EOI)
    0D0h, 0E0h logical destination, and how it is matched (flat, cluster)
    0F0h       bit 8 the APIC on; off, the local vector table is masked
    100h-170h  the 256 vectors in service, 180h-1F0h those that are level
               triggered, 200h-270h those that wait
    280h       errors since the last write to it
    300h, 310h an interrupt for other CPUs: writing 300h sends it
    320h       the timer's interrupt: bit 16 masked, bit 17 periodic
    340h       a Pentium Pro's: the performance counters' interrupt
    350h, 360h LINT0 (the 8259's INTR) and LINT1 (NMI); 370h the errors'
    380h       the timer's count, which starts it; 390h what is left of it
    3E0h       what the bus clock is divided by for the timer

  A Pentium Pro turns its APIC off with its APIC base register (MSR 1Bh, bit 11:
  cpu_apic_off[]): the registers are not there then, and no message reaches it.

  The CPU asks for its interrupts through the hooks of cpu_irq.h, after every
  block of code it runs: apic_hook_irq_pending() and apic_hook_nmi_pending()
  have to be quick. MetaPC calls the other functions of the APICs through
  apic_plugin (apic.h).

  The CPUs may run at the same time, each on a thread of its own (smp.h).
  The registers are reached with the I/O lock held, and the timers fire while
  no CPU runs; but the hooks are called without the lock. Those that take an
  interrupt, which changes the APICs and the 8259s, take it themselves;
  those that only look do not. smp_cpu, tsc and the other variables of a CPU
  are those of the CPU whose thread runs here.
*/

#include <string.h>

#include "ibm.h"
#include "x86.h"
#include "cpu.h"
#include "mem.h"
#include "pic.h"
#include "timer.h"
#include "cpu_irq.h"
#include "apic.h"
#include "ioapic.h"
#include "smp.h"
#include "c-plugins.h"

#define LVT_MASKED (1 << 16)
#define LVT_PERIODIC (1 << 17)
#define SVR_ENABLED (1 << 8)

/*The version register (cpu_apic_version): version 11h, and the highest local vector table entry. A
  Pentium has four (timer, LINT0, LINT1, error); a Pentium Pro also the performance counters'.*/
#define HAS_LVT_PERF ((cpu_apic_version >> 16) >= 4)

/*ESR bits*/
#define ESR_SEND_ACCEPT (1 << 2)
#define ESR_SEND_ILLEGAL (1 << 5)
#define ESR_RECEIVE_ILLEGAL (1 << 6)

typedef struct lapic_t {
        uint8_t id;
        uint32_t tpr, ldr, dfr, svr, esr;
        uint32_t esr_pending; /*errors since the last write to the ESR*/
        uint32_t icr_lo, icr_hi;
        uint32_t lvt_timer, lvt_lint0, lvt_lint1, lvt_error, lvt_perf;
        uint32_t timer_initial, timer_divide;
        double timer_start; /*tsc when the count was last loaded with timer_initial*/
        int timer_running;
        pc_timer_t timer;
        uint32_t irr[8], isr[8], tmr[8];
        int nmi_pending;
        int cpu;
} lapic_t;

static lapic_t lapic[SMP_MAX_CPUS];
static int lapic_count;
static mem_mapping_t apic_mapping;

/*Asked for after every block of code the CPU runs, mostly with no bit set: written out, as TinyCC
  makes slow code of a loop. It reads the words in the order the C code does, and each only once:
  a reset of the machine may clear them from another CPU's thread at any moment, and the search
  for the bit would not end.*/
static int highest_bit(const uint32_t *bits) {
        uint32_t w;
        int c, b = 31;

        if ((w = APIC_READ_ONCE(bits[7])))
                c = 7;
        else if ((w = APIC_READ_ONCE(bits[6])))
                c = 6;
        else if ((w = APIC_READ_ONCE(bits[5])))
                c = 5;
        else if ((w = APIC_READ_ONCE(bits[4])))
                c = 4;
        else if ((w = APIC_READ_ONCE(bits[3])))
                c = 3;
        else if ((w = APIC_READ_ONCE(bits[2])))
                c = 2;
        else if ((w = APIC_READ_ONCE(bits[1])))
                c = 1;
        else if ((w = APIC_READ_ONCE(bits[0])))
                c = 0;
        else
                return -1;
        while (!(w & (1u << b)))
                b--;
        return c * 32 + b;
}

#define BIT_SET(bits, v) (bits)[(v) >> 5] |= (1u << ((v)&31))
#define BIT_CLEAR(bits, v) (bits)[(v) >> 5] &= ~(1u << ((v)&31))
#define BIT_TEST(bits, v) ((bits)[(v) >> 5] & (1u << ((v)&31)))

/*The APIC takes interrupts: on for its CPU (cpu_apic_off[]) and enabled by software.*/
static int lapic_enabled(lapic_t *a) { return !cpu_apic_off[a->cpu] && (a->svr & SVR_ENABLED); }

/*Processor priority: the task priority, or the class of the highest vector in service if higher.*/
static uint32_t lapic_ppr(lapic_t *a) {
        int isrv = highest_bit(a->isr);

        if (isrv >= 0 && (uint32_t)(isrv & 0xf0) > (a->tpr & 0xf0))
                return isrv & 0xf0;
        return a->tpr & 0xff;
}

/*The vector the APIC would give the CPU now, or -1.*/
static int lapic_deliverable(lapic_t *a) {
        int v;

        if (!lapic_enabled(a))
                return -1;
        v = highest_bit(a->irr);
        if (v < 0)
                return -1;
        if ((uint32_t)(v & 0xf0) <= (lapic_ppr(a) & 0xf0))
                return -1;
        return v;
}

static void lapic_accept(lapic_t *a, uint8_t vector, int level);

/*Whether the CPU has to ask (cpu_irq.h), once something has been taken from the IRR or an NMI has.
  The bits set in the IRR and nmi_pending set it where they are set, after them.*/
static void lapic_update_waiting(lapic_t *a) { cpu_apic_waiting[a->cpu] = a->nmi_pending || highest_bit(a->irr) >= 0; }

/*An error: logged until the next write to the ESR, and the error interrupt if its LVT entry is unmasked.*/
static void lapic_error(lapic_t *a, uint32_t bits) {
        a->esr_pending |= bits;
        if (!(a->lvt_error & LVT_MASKED) && (a->lvt_error & 0xff) >= 16)
                lapic_accept(a, a->lvt_error & 0xff, 0);
}

static void lapic_accept(lapic_t *a, uint8_t vector, int level) {
        if (vector < 16) {
                lapic_error(a, ESR_RECEIVE_ILLEGAL);
                return;
        }
        BIT_SET(a->irr, vector);
        if (level)
                BIT_SET(a->tmr, vector);
        else
                BIT_CLEAR(a->tmr, vector);
        cpu_apic_waiting[a->cpu] = 1;
}

/*The 8259's INTR reaches this CPU: through LINT0 programmed as ExtINT, through an ExtINT entry of
  the I/O APIC, or, while the BSP's APIC is off or software-disabled, as through a plain INTR pin.*/
static int lapic_extint(lapic_t *a) {
        if (cpu_apic_off[a->cpu])
                return a->cpu == 0;
        if (a->svr & SVR_ENABLED) {
                if (!(a->lvt_lint0 & LVT_MASKED) && ((a->lvt_lint0 >> 8) & 7) == APIC_DM_EXTINT)
                        return 1;
        } else if (a->cpu == 0)
                return 1;
        return (apic_extint_cpus >> a->cpu) & 1;
}

static int lapic_lint1_nmi(lapic_t *a) {
        if (lapic_enabled(a))
                return !(a->lvt_lint1 & LVT_MASKED) && ((a->lvt_lint1 >> 8) & 7) == APIC_DM_NMI;
        return a->cpu == 0;
}

static int lapic_irq_pending(lapic_t *a) { return lapic_deliverable(a) >= 0 || (pic_intpending && lapic_extint(a)); }

static int lapic_nmi_pending(lapic_t *a) { return a->nmi_pending || (nmi && nmi_mask && lapic_lint1_nmi(a)); }

/*The hooks of the CPU core (cpu_irq.h), for the CPU running.*/
static int apic_hook_irq_pending(void) { return lapic_irq_pending(&lapic[smp_cpu]); }

static uint8_t apic_hook_irq_ack_cpu(void) {
        lapic_t *a = &lapic[smp_cpu];
        int v = lapic_deliverable(a);

        if (v >= 0) {
                BIT_CLEAR(a->irr, v);
                BIT_SET(a->isr, v);
                lapic_update_waiting(a);
                return v;
        }
        if (pic_intpending && lapic_extint(a))
                return picinterrupt();
        return 0xff;
}

/*The acknowledges change the APICs and the 8259s: under the I/O lock while the CPUs run at the
  same time (smp.h)*/
static uint8_t apic_hook_irq_ack(void) {
        uint8_t v;

        if (!smp_concurrent)
                return apic_hook_irq_ack_cpu();
        smp_io_lock();
        v = apic_hook_irq_ack_cpu();
        smp_io_unlock();
        return v;
}

static int apic_hook_nmi_pending(void) { return lapic_nmi_pending(&lapic[smp_cpu]); }

static void apic_hook_nmi_ack(void) {
        lapic_t *a = &lapic[smp_cpu];
        int locked = smp_concurrent;

        if (locked)
                smp_io_lock();
        if (a->nmi_pending) {
                a->nmi_pending = 0;
                lapic_update_waiting(a);
        } else if (nmi_auto_clear) {
                nmi_auto_clear = 0;
                nmi = 0;
        }
        if (locked)
                smp_io_unlock();
}

static int plugin_cpu_wakeup(int cpu, int if_flag) {
        if (cpu < 0 || cpu >= lapic_count)
                return 0;
        return (if_flag && lapic_irq_pending(&lapic[cpu])) || lapic_nmi_pending(&lapic[cpu]);
}

static void lapic_eoi(lapic_t *a) {
        int v = highest_bit(a->isr);

        if (v < 0)
                return;
        BIT_CLEAR(a->isr, v);
        if (BIT_TEST(a->tmr, v)) {
                BIT_CLEAR(a->tmr, v);
                ioapic_eoi(v);
        }
}

/*The CPUs a destination reaches.*/
static int lapic_match(uint8_t dest, int logical) {
        int mask = 0;
        int c;

        for (c = 0; c < lapic_count; c++) {
                lapic_t *a = &lapic[c];

                if (cpu_apic_off[c])
                        continue;
                if (!logical) {
                        if ((dest & 0x0f) == 0x0f || (dest & 0x0f) == a->id)
                                mask |= 1 << c;
                } else {
                        uint8_t ld = a->ldr >> 24;

                        if ((a->dfr >> 28) == 0xf) { /*flat*/
                                if (ld & dest)
                                        mask |= 1 << c;
                        } else { /*cluster*/
                                if (((dest >> 4) == 0xf || (dest >> 4) == (ld >> 4)) && (ld & dest & 0x0f))
                                        mask |= 1 << c;
                        }
                }
        }
        return mask;
}

static void lapic_deliver(int mask, int mode, uint8_t vector, int level) {
        int c;

        if (mode == APIC_DM_LOWEST) {
                int best = -1;

                for (c = 0; c < lapic_count; c++)
                        if ((mask & (1 << c)) && lapic_enabled(&lapic[c]) &&
                            (best < 0 || (lapic[c].tpr & 0xff) < (lapic[best].tpr & 0xff)))
                                best = c;
                if (best < 0)
                        return;
                mask = 1 << best;
                mode = APIC_DM_FIXED;
        }
        for (c = 0; c < lapic_count; c++) {
                if (!(mask & (1 << c)) || cpu_apic_off[c])
                        continue;
                switch (mode) {
                case APIC_DM_FIXED:
                        if (lapic_enabled(&lapic[c]))
                                lapic_accept(&lapic[c], vector, level);
                        break;
                case APIC_DM_SMI:
                        smp_send_smi(c);
                        break;
                case APIC_DM_NMI:
                        lapic[c].nmi_pending = 1;
                        cpu_apic_waiting[c] = 1;
                        break;
                case APIC_DM_INIT:
                        smp_send_init(c);
                        break;
                case APIC_DM_STARTUP:
                        smp_send_startup(c, vector);
                        break;
                default: /*ExtINT messages: the I/O APIC's go through apic_extint_cpus*/
                        break;
                }
        }
}

static void plugin_bus_message(uint8_t dest, int logical, int mode, uint8_t vector, int level_triggered, int src_cpu) {
        (void)src_cpu;
        lapic_deliver(lapic_match(dest, logical), mode, vector, level_triggered);
}

/*A write to ICR low sends the interrupt it describes.*/
static void lapic_send_ipi(lapic_t *a) {
        uint32_t lo = a->icr_lo;
        int mode = (lo >> 8) & 7;
        int logical = (lo >> 11) & 1;
        int assert = (lo >> 14) & 1;
        int level = (lo >> 15) & 1;
        int all = (1 << lapic_count) - 1;
        int mask;

        if (mode == APIC_DM_INIT && level && !assert)
                return; /*INIT level de-assert: only resynchronises the arbitration IDs*/
        if (mode == APIC_DM_FIXED && (lo & 0xff) < 16) {
                lapic_error(a, ESR_SEND_ILLEGAL);
                return;
        }
        switch ((lo >> 18) & 3) {
        case 1: /*self*/
                mask = 1 << a->cpu;
                break;
        case 2: /*all including self*/
                mask = all;
                break;
        case 3: /*all excluding self*/
                mask = all & ~(1 << a->cpu);
                break;
        default:
                mask = lapic_match(a->icr_hi >> 24, logical);
                if (!mask) {
                        /*No APIC on the bus took it: how a BIOS finds an empty socket*/
                        lapic_error(a, ESR_SEND_ACCEPT);
                        return;
                }
                break;
        }
        lapic_deliver(mask, mode, lo & 0xff, level && mode == APIC_DM_FIXED);
}

/*The timer counts the bus clock divided by the divide configuration.*/
static int lapic_timer_divisor(lapic_t *a) {
        int d = ((a->timer_divide & 8) >> 1) | (a->timer_divide & 3);

        return (d == 7) ? 1 : (2 << d);
}

static double lapic_cycles_per_count(lapic_t *a) {
        double bus = cpu_busspeed ? (double)cpu_busspeed : 66666666.0;

        return (double)cpu_get_speed() * lapic_timer_divisor(a) / bus;
}

static uint32_t lapic_timer_current(lapic_t *a) {
        double counts;

        if (!a->timer_running || !a->timer_initial)
                return 0;
        counts = ((double)tsc - a->timer_start) / lapic_cycles_per_count(a);
        if (counts < 0)
                counts = 0;
        if (counts >= a->timer_initial)
                return 0;
        return a->timer_initial - (uint32_t)counts;
}

static void lapic_timer_schedule(lapic_t *a) {
        double end = a->timer_start + (double)a->timer_initial * lapic_cycles_per_count(a);
        double delay = end - (double)tsc;

        if (delay < 1)
                delay = 1;
        if (delay > (double)0x20000000)
                delay = (double)0x20000000; /*the timer API's limit: looked at again then*/
        timer_set_delay_u64(&a->timer, (uint64_t)delay << 32);
}

static void lapic_timer_load(lapic_t *a) {
        a->timer_start = (double)tsc;
        a->timer_running = (a->timer_initial != 0);
        if (a->timer_running)
                lapic_timer_schedule(a);
        else
                timer_disable(&a->timer);
}

static void lapic_timer_callback(void *p) {
        lapic_t *a = (lapic_t *)p;
        double period = (double)a->timer_initial * lapic_cycles_per_count(a);

        if (!a->timer_running)
                return;
        if ((double)tsc < a->timer_start + period - 0.5) {
                lapic_timer_schedule(a); /*not there yet (a long count)*/
                return;
        }
        if (!(a->lvt_timer & LVT_MASKED))
                lapic_accept(a, a->lvt_timer & 0xff, 0);
        if (a->lvt_timer & LVT_PERIODIC) {
                a->timer_start += period;
                if (a->timer_start + period < (double)tsc)
                        a->timer_start = (double)tsc; /*missed whole periods*/
                lapic_timer_schedule(a);
        } else
                a->timer_running = 0;
}

static uint32_t lapic_read(lapic_t *a, uint32_t reg) {
        reg &= 0xff0;
        switch (reg) {
        case 0x020:
                return (uint32_t)a->id << 24;
        case 0x030:
                return cpu_apic_version;
        case 0x080:
                return a->tpr;
        case 0x090: /*arbitration priority*/
        case 0x0a0:
                return lapic_ppr(a);
        case 0x0d0:
                return a->ldr;
        case 0x0e0:
                return a->dfr;
        case 0x0f0:
                return a->svr;
        case 0x280:
                return a->esr;
        case 0x300:
                return a->icr_lo; /*delivery status 0: messages go at once*/
        case 0x310:
                return a->icr_hi;
        case 0x320:
                return a->lvt_timer;
        case 0x340:
                return HAS_LVT_PERF ? a->lvt_perf : 0;
        case 0x350:
                return a->lvt_lint0;
        case 0x360:
                return a->lvt_lint1;
        case 0x370:
                return a->lvt_error;
        case 0x380:
                return a->timer_initial;
        case 0x390:
                return lapic_timer_current(a);
        case 0x3e0:
                return a->timer_divide;
        }
        if (reg >= 0x100 && reg < 0x180)
                return a->isr[(reg - 0x100) >> 4];
        if (reg >= 0x180 && reg < 0x200)
                return a->tmr[(reg - 0x180) >> 4];
        if (reg >= 0x200 && reg < 0x280)
                return a->irr[(reg - 0x200) >> 4];
        return 0;
}

static uint32_t lapic_lvt(lapic_t *a, uint32_t val, uint32_t writable) {
        val &= writable;
        if (!(a->svr & SVR_ENABLED))
                val |= LVT_MASKED;
        return val;
}

static void lapic_write(lapic_t *a, uint32_t reg, uint32_t val) {
        reg &= 0xff0;
        switch (reg) {
        case 0x020:
                a->id = (val >> 24) & 0x0f;
                break;
        case 0x080:
                a->tpr = val & 0xff;
                break;
        case 0x0b0:
                lapic_eoi(a);
                break;
        case 0x0d0:
                a->ldr = val & 0xff000000;
                break;
        case 0x0e0:
                a->dfr = val | 0x0fffffff;
                break;
        case 0x0f0:
                a->svr = (val & 0x3f0) | 0x00f;
                if (!(a->svr & SVR_ENABLED)) {
                        a->lvt_timer |= LVT_MASKED;
                        a->lvt_lint0 |= LVT_MASKED;
                        a->lvt_lint1 |= LVT_MASKED;
                        a->lvt_error |= LVT_MASKED;
                        a->lvt_perf |= LVT_MASKED;
                }
                break;
        case 0x280: /*a write latches the errors since the last one*/
                a->esr = a->esr_pending;
                a->esr_pending = 0;
                break;
        case 0x300:
                a->icr_lo = val & 0x000ccfff;
                lapic_send_ipi(a);
                break;
        case 0x310:
                a->icr_hi = val & 0xff000000;
                break;
        case 0x320:
                a->lvt_timer = lapic_lvt(a, val, 0x300ff);
                break;
        case 0x340: /*the performance counters, which MetaPC does not have, never send it*/
                a->lvt_perf = lapic_lvt(a, val, 0x107ff);
                break;
        case 0x350:
                a->lvt_lint0 = lapic_lvt(a, val, 0x1a7ff) | (a->lvt_lint0 & (1 << 14));
                break;
        case 0x360:
                a->lvt_lint1 = lapic_lvt(a, val, 0x1a7ff) | (a->lvt_lint1 & (1 << 14));
                break;
        case 0x370:
                a->lvt_error = lapic_lvt(a, val, 0x100ff);
                break;
        case 0x380:
                a->timer_initial = val;
                lapic_timer_load(a);
                break;
        case 0x3e0: {
                uint32_t current = lapic_timer_current(a);
                int running = a->timer_running;

                a->timer_divide = val & 0xb;
                if (running) { /*the count goes on at the new rate*/
                        a->timer_start = (double)tsc - (double)(a->timer_initial - current) * lapic_cycles_per_count(a);
                        lapic_timer_schedule(a);
                }
                break;
        }
        }
}

static uint32_t plugin_read_reg(int cpu, uint32_t reg) { return (cpu >= 0 && cpu < lapic_count) ? lapic_read(&lapic[cpu], reg) : 0; }

static void plugin_write_reg(int cpu, uint32_t reg, uint32_t val) {
        if (cpu >= 0 && cpu < lapic_count)
                lapic_write(&lapic[cpu], reg, val);
}

/*The registers are 32 bits wide, at 16-byte boundaries; smaller accesses read part of one. They are
  not there for a CPU whose APIC is off.*/
static uint32_t apic_mem_readl(uint32_t addr, void *p) {
        return cpu_apic_off[smp_cpu] ? 0xffffffff : lapic_read(&lapic[smp_cpu], addr & 0xffc);
}

static uint16_t apic_mem_readw(uint32_t addr, void *p) { return apic_mem_readl(addr, p) >> ((addr & 2) * 8); }

static uint8_t apic_mem_readb(uint32_t addr, void *p) { return apic_mem_readl(addr, p) >> ((addr & 3) * 8); }

static void apic_mem_writel(uint32_t addr, uint32_t val, void *p) {
        if (!(addr & 0xc) && !cpu_apic_off[smp_cpu])
                lapic_write(&lapic[smp_cpu], addr & 0xff0, val);
}

static void apic_mem_writew(uint32_t addr, uint16_t val, void *p) {
        if (!(addr & 0xc) && !cpu_apic_off[smp_cpu])
                lapic_write(&lapic[smp_cpu], addr & 0xff0, (uint32_t)val << ((addr & 2) * 8));
}

static void apic_mem_writeb(uint32_t addr, uint8_t val, void *p) {
        if (!(addr & 0xc) && !cpu_apic_off[smp_cpu])
                lapic_write(&lapic[smp_cpu], addr & 0xff0, (uint32_t)val << ((addr & 3) * 8));
}

static void plugin_reset_cpu(int cpu) {
        lapic_t *a;
        uint8_t id;

        if (cpu < 0 || cpu >= lapic_count)
                return;
        a = &lapic[cpu];
        id = a->id;
        timer_disable(&a->timer);
        a->tpr = a->ldr = a->esr = a->esr_pending = 0;
        a->dfr = 0xffffffff;
        a->svr = 0x000000ff;
        a->icr_lo = a->icr_hi = 0;
        a->lvt_timer = a->lvt_lint0 = a->lvt_lint1 = a->lvt_error = a->lvt_perf = LVT_MASKED;
        a->timer_initial = 0;
        a->timer_divide = 0;
        a->timer_running = 0;
        memset(a->irr, 0, sizeof(a->irr));
        memset(a->isr, 0, sizeof(a->isr));
        memset(a->tmr, 0, sizeof(a->tmr));
        a->nmi_pending = 0;
        lapic_update_waiting(a);
        a->id = id;
}

static void plugin_close(void) {
        int c;

        cpu_apic_active = 0;
        for (c = 0; c < lapic_count; c++) {
                timer_disable(&lapic[c].timer);
                cpu_apic_waiting[c] = 1;
        }
        lapic_count = 0;
        apic_extint_cpus = 0;
}

static const apic_plugin_t functions = {plugin_close,       plugin_reset_cpu, plugin_bus_message, lapic_match,
                                        plugin_cpu_wakeup, plugin_read_reg,  plugin_write_reg};

/*apic_init(): the board has chipset_apic_cpus CPUs.*/
int metapc_chipset_start(const char *name) {
        int cpus = chipset_apic_cpus;
        int c;

        (void)name;
        if (cpus < 1 || cpus > SMP_MAX_CPUS)
                return 1;

        memset(lapic, 0, sizeof(lapic));
        lapic_count = cpus;
        apic_extint_cpus = 0;
        for (c = 0; c < cpus; c++) {
                lapic[c].cpu = c;
                lapic[c].id = c; /*the Dual processor's ID is the Primary's with bit 0 inverted*/
                timer_add(&lapic[c].timer, lapic_timer_callback, &lapic[c], 0);
                plugin_reset_cpu(c);
        }
        mem_mapping_add(&apic_mapping, APIC_BASE, 0x1000, apic_mem_readb, apic_mem_readw, apic_mem_readl, apic_mem_writeb,
                        apic_mem_writew, apic_mem_writel, NULL, MEM_MAPPING_EXTERNAL, NULL);

        cpu_apic_irq_pending = apic_hook_irq_pending;
        cpu_apic_irq_ack = apic_hook_irq_ack;
        cpu_apic_nmi_pending = apic_hook_nmi_pending;
        cpu_apic_nmi_ack = apic_hook_nmi_ack;
        cpu_apic_active = 1;
        apic_plugin = &functions;
        return 0;
}
