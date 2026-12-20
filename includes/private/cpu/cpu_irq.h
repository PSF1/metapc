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

/*Set by HLT while it waits; cpu_halted_pc is where the HLT is.*/
#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern int cpu_halted;
#endif
#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern uint32_t cpu_halted_pc;
#endif

extern int nmi, nmi_mask, nmi_auto_clear;
extern int pic_intpending;
uint8_t picinterrupt();

/*A maskable interrupt is waiting for this CPU (IF not checked).*/
static inline int cpu_irq_pending(void) { return cpu_apic_active ? cpu_apic_irq_pending() : pic_intpending; }

/*Acknowledges the interrupt (the INTA cycle): its vector, or 0xFF if it went away.*/
static inline uint8_t cpu_irq_ack(void) { return cpu_apic_active ? cpu_apic_irq_ack() : picinterrupt(); }

/*An NMI is waiting for this CPU and NMIs are not blocked.*/
static inline int cpu_nmi_pending(void) {
        if (!nmi_enable)
                return 0;
        return cpu_apic_active ? cpu_apic_nmi_pending() : (nmi && nmi_mask);
}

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
