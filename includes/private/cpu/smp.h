#ifndef _SMP_H_
#define _SMP_H_

#include <stdint.h>

/*Boards with more than one CPU (cpu/smp.c).

  MetaPC runs every CPU on the one built-in core: the CPUs take turns, each
  running for the same stretch of emulated time (the dynarec's 5 us period)
  before the timers fire. The CPU that is not running keeps its state (its
  registers and everything else of the core that belongs to one CPU) in a
  saved context. The first CPU (the bootstrap processor, BSP) owns the
  machine's time; the others are application processors (APs), which wait
  for a STARTUP IPI after reset, as a Dual processor Pentium does.

  Only Pentiums of the built-in dynarec core with a local APIC can be paired.*/

#define SMP_MAX_CPUS 2

/*The CPUs the machine has and the one running now (0 = BSP).*/
extern int smp_cpus;
extern int smp_cpu;

/*Starts the board's CPUs (1 or 2), their local APICs included; once at machine start.*/
void smp_init(int cpus);
void smp_close(void);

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
