#ifndef _SMP_H_
#define _SMP_H_

#include <stdint.h>

/*Boards with more than one CPU (cpu/smp.c).

  Each CPU has its own state, TLB and translated code (cpu_ctx.h), and its
  own copy of the C plugin's core, compiled for it. The first CPU (the
  bootstrap processor, BSP) owns the machine's time; the others are
  application processors (APs), which wait for a STARTUP IPI after reset, as
  a Dual processor Pentium or a Pentium Pro does. The CPUs run in periods of emulated time,
  after which the timers fire; smp_exec() runs them, in one of two ways:

  - Threads (the default): each AP runs on a host thread of its own, at the
    same time as the BSP, which stays on the emulation thread with the
    timers and the devices. Each period every CPU runs its share and waits
    for the others; then the timers fire. While the CPUs run at the same
    time (smp_concurrent), whatever reaches the devices from a CPU (ports,
    memory that is not RAM, interrupt acknowledges) takes the I/O lock,
    and no thread touches another CPU's TLB or code cache: it leaves marks
    the other CPU takes. An AP that has nothing to do (HLT) is not run, and
    its thread sleeps. Only the C plugin cores run this way.
  - Turns: one host thread runs every CPU, in turn, for the same stretch of
    emulated time; a turn starts by pointing cpu_cur at the CPU. Repeatable
    to the cycle, for the tests and for bisecting by emulated time; the
    built-in core always runs this way.

  Only CPUs with a local APIC can be paired (smp_cpu_has_apic()), on the built-in dynarec core
  or on a C plugin built on plugins/cpu/dynarec.*/

#define SMP_MAX_CPUS 2

/*The CPUs the machine has and the one running now (0 = BSP).*/
extern int smp_cpus;
#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern int smp_cpu;
#endif

/*Whether the machine's CPU has a local APIC: a Pentium, Pentium Pro or Pentium II.*/
int smp_cpu_has_apic(void);

/*Starts the board's CPUs (1 or 2), their local APICs included; once at machine start. threads:
  the APs run on their own host threads (1), or every CPU takes turns on one (0).*/
void smp_init(int cpus, int threads);
void smp_close(void);

/*Runs the CPUs for cycs cycles of the BSP (instead of the core's own exec function) when the
  machine has more than one.*/
void smp_exec(int cycs);

/*Non-zero while the CPUs run at the same time on their own threads (see above).*/
extern volatile int smp_concurrent;
/*The I/O lock: one CPU at a time in the devices while smp_concurrent. A thread may take it again
  while it holds it.*/
void smp_io_lock(void);
void smp_io_unlock(void);
/*For a thread that waits on another: a pause while it spins, and its time slice given up.*/
void smp_cpu_relax(void);
void smp_yield(void);

/*An INIT reaches a CPU: it starts again, waiting for a STARTUP IPI if it is an AP.*/
void smp_send_init(int cpu);
/*A STARTUP IPI: an AP waiting for one starts in real mode at vector:0000.*/
void smp_send_startup(int cpu, uint8_t vector);
/*An SMI reaches a CPU.*/
void smp_send_smi(int cpu);

/*The CPU's EFLAGS.IF, also of a CPU that is not running.*/
int smp_cpu_if(int cpu);
/*Non-zero while the CPU waits for a STARTUP IPI.*/
int smp_cpu_waiting(int cpu);
/*How busy the CPU was over the last half second of emulated time (the share of its turns that
  did not end stopped on a HLT), 0-100; -1 before the first half second or with one CPU.*/
int smp_cpu_busy(int cpu);

#endif /* _SMP_H_ */
