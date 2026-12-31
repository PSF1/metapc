#ifndef _APIC_H_
#define _APIC_H_

#include <stdint.h>

/*The local APIC of a Pentium (P54C/P55C), at FEE00000h (cpu/apic.c).

  Each CPU sees its own local APIC at the same address. The local APICs talk
  to each other and to the I/O APIC (models/ioapic.c) over the APIC bus,
  which MetaPC delivers at once.*/

#define APIC_BASE 0xfee00000

/*A 32-bit variable another CPU's thread may change meanwhile, read once here, whatever the
  compiler and its options.*/
#define APIC_READ_ONCE(v) (*(const volatile uint32_t *)&(v))

/*Delivery modes, as in the ICR and the I/O APIC's redirection entries.*/
enum {
        APIC_DM_FIXED = 0,
        APIC_DM_LOWEST = 1,
        APIC_DM_SMI = 2,
        APIC_DM_NMI = 4,
        APIC_DM_INIT = 5,
        APIC_DM_STARTUP = 6,
        APIC_DM_EXTINT = 7
};

/*Makes the local APICs of the board's CPUs, maps them and points the CPU core's interrupt
  hooks at them.*/
void apic_init(int cpus);
void apic_close(void);

/*Power-on or INIT state of a CPU's local APIC (the ID is kept).*/
void apic_reset_cpu(int cpu);

/*Sends a message on the APIC bus: from the I/O APIC (src_cpu -1) or a CPU's ICR. dest is an
  APIC ID (physical) or a logical destination; the CPUs it reaches get it at once.*/
void apic_bus_message(uint8_t dest, int logical, int mode, uint8_t vector, int level_triggered, int src_cpu);

/*The CPUs (bit n = CPU n) a physical or logical destination reaches.*/
int apic_match(uint8_t dest, int logical);

/*Something waits for a CPU that would stop a HLT: an interrupt it would take with IF = if_flag,
  or an NMI.*/
int apic_cpu_wakeup(int cpu, int if_flag);

/*CPUs (bit n = CPU n) that the I/O APIC sends the 8259's interrupt to (ExtINT entries); set by
  models/ioapic.c.*/
extern int apic_extint_cpus;

/*(MetaPC) The local APICs on a C plugin (plugins/chipset/apic): what the plugin gives in its
  start, once it has mapped the registers and set the hooks of cpu_irq.h. The functions here then
  call the plugin's. NULL: they run on the C code of cpu/apic.c.*/
typedef struct apic_plugin_t {
        void (*close)(void);
        void (*reset_cpu)(int cpu);
        void (*bus_message)(uint8_t dest, int logical, int mode, uint8_t vector, int level_triggered, int src_cpu);
        int (*match)(uint8_t dest, int logical);
        int (*cpu_wakeup)(int cpu, int if_flag);
        uint32_t (*read_reg)(int cpu, uint32_t reg);
        void (*write_reg)(int cpu, uint32_t reg, uint32_t val);
} apic_plugin_t;
extern const apic_plugin_t *apic_plugin;

/*For the tests: a CPU's register at offset reg (FEE00000h + reg), read and written as that CPU.*/
uint32_t apic_read_reg(int cpu, uint32_t reg);
void apic_write_reg(int cpu, uint32_t reg, uint32_t val);

#endif /* _APIC_H_ */
