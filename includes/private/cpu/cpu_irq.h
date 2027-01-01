#ifndef _CPU_IRQ_H_
#define _CPU_IRQ_H_

/*Where the built-in CPU cores take their maskable interrupts and NMIs from.

  Without local APICs (every board but the dual-processor ones) the CPU's
  INTR pin is the 8259 PICs' output (pic_intpending, picinterrupt()) and its
  NMI pin the board's NMI logic, as always. A board with local APICs
  (models/apic.c) sets cpu_apic_active: then the running CPU's local APIC
  decides (its pending vectors, the 8259 through LINT0 or the I/O APIC as an
  ExtINT, NMIs from LINT1 or from other CPUs). The hooks live in
  386_common.c so that the CPU tests link without the APIC.*/

extern int cpu_apic_active;
extern int (*cpu_apic_irq_pending)(void);
extern uint8_t (*cpu_apic_irq_ack)(void);
extern int (*cpu_apic_nmi_pending)(void);
extern void (*cpu_apic_nmi_ack)(void);

/*For each CPU, zero while its local APIC has nothing of its own for it: no vector in its IRR, no NMI
  from another CPU. Then only the board's pins (pic_intpending, nmi) can have something, and while
  they are quiet too the CPU need not call the hooks, which it would after every block. The APIC's
  code changes it with the I/O lock held (smp.h) or while no CPU runs, after what it tells of; the
  CPUs read it without the lock. One that is not zero for nothing costs time, no more: it is 1
  unless the APIC's code says otherwise.*/
extern int cpu_apic_waiting[];

/*The local APICs' version register (30h): 00030011h a Pentium's (four local vectors, the default),
  00040011h a Pentium Pro's or Pentium II's, which has a fifth (340h). Set before they start.*/
extern uint32_t cpu_apic_version;
/*For each CPU, non-zero while its local APIC is turned off with bit 11 of the APIC base register
  (MSR 1Bh, from the Pentium Pro on): its registers are not there, no message reaches it, and the
  INTR and NMI pins are plain ones. A reset of the board turns it on.*/
extern int cpu_apic_off[];

extern void (*cpu_smp_period_hook)(int ran);
void exec386_dynarec_run(void);

/*(api 4) Locked instructions (the LOCK prefix, XCHG with memory) on a multiprocessor board whose
  CPUs run at the same time on their own threads (smp.h): smp_lock_ops is set for the machine,
  the recompilers leave those instructions to the interpreter, and the interpreter runs each one
  under the bus lock, which keeps the other CPUs' locked instructions out meanwhile. The lock
  is taken only while the CPUs do run at the same time, and may be taken again by its holder.*/
extern int smp_lock_ops;
void smp_bus_lock(void);
void smp_bus_unlock(void);

/*(MetaPC) x86 keeps each CPU's loads in order, and its stores (TSO); an ARM host reorders them.
  With smp_lock_ops set, a CPU's core follows each load of guest memory with smp_load_order() and
  puts smp_store_order() before each store, so the other CPUs see them in the x86 order: the
  load barrier keeps a load ahead of the later loads and stores, the store barrier the earlier
  stores ahead of the store. Nothing on an x86 host, whose own order is TSO.*/
#if defined(__aarch64__) && defined(__TINYC__)
#include <stdatomic.h>
#define smp_load_order() ({ if (smp_lock_ops) atomic_thread_fence(memory_order_acquire); })
#define smp_store_order() ({ if (smp_lock_ops) atomic_thread_fence(memory_order_release); })
#elif defined(__aarch64__)
#define smp_load_order() ({ if (smp_lock_ops) __asm__ __volatile__("dmb ishld" ::: "memory"); })
#define smp_store_order() ({ if (smp_lock_ops) __asm__ __volatile__("dmb ishst" ::: "memory"); })
#else
#define smp_load_order() ((void)0)
#define smp_store_order() ((void)0)
#endif

/*Set by HLT while it waits; cpu_halted_pc is where the HLT is.*/
#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern int cpu_halted;
#endif
#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern uint32_t cpu_halted_pc;
#endif

#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern int smp_cpu;
#endif
extern int nmi, nmi_mask, nmi_auto_clear;
extern int pic_intpending;
uint8_t picinterrupt();

/*A maskable interrupt is waiting for this CPU (IF not checked). This and cpu_nmi_pending() are
  macros, as they are asked after every block and the C plugins' compiler does not put a function
  within another.*/
#define cpu_irq_pending()                                                                                                        \
        (cpu_apic_active ? ((cpu_apic_waiting[smp_cpu] || pic_intpending) && cpu_apic_irq_pending()) : pic_intpending)

/*Acknowledges the interrupt (the INTA cycle): its vector, or 0xFF if it went away.*/
static inline uint8_t cpu_irq_ack(void) { return cpu_apic_active ? cpu_apic_irq_ack() : picinterrupt(); }

/*An NMI is waiting for this CPU and NMIs are not blocked.*/
#define cpu_nmi_pending()                                                                                                        \
        (cpu_apic_active ? (nmi_enable && (cpu_apic_waiting[smp_cpu] || nmi) && cpu_apic_nmi_pending())                          \
                         : (nmi && nmi_mask && nmi_enable))

/*The CPU takes the NMI.*/
static inline void cpu_nmi_ack(void) {
        if (cpu_apic_active)
                cpu_apic_nmi_ack();
        else if (nmi_auto_clear) {
                nmi_auto_clear = 0;
                nmi = 0;
        }
}

#endif /* _CPU_IRQ_H_ */
