#ifndef _IOAPIC_H_
#define _IOAPIC_H_

#include <stdint.h>

/*The Intel 82093AA I/O APIC (models/ioapic.c): 24 interrupt inputs, each
  sent to local APICs as its redirection entry says. On a board with a PIIX3
  its inputs are wired as the MultiProcessor Specification's default
  configuration has them: INTIN0 the 8259's INTR, INTIN2 IRQ0 (the PIT),
  INTIN1 and INTIN3-15 the ISA IRQs of the same number; INTIN16-19 the PCI
  interrupts PIRQA#-PIRQD#.*/

#define IOAPIC_BASE 0xfec00000
#define IOAPIC_PINS 24

void ioapic_init(uint32_t base, uint8_t id);
void ioapic_close(void);
void ioapic_reset(void);

/*An input goes high (1), low (0), or pulses (2: an edge from a device that never lowers it).*/
void ioapic_set_pin(int pin, int state);

/*A local APIC's EOI for a level-triggered vector: the entries with that vector are free again.*/
void ioapic_eoi(uint8_t vector);

/*(MetaPC) The I/O APIC on a C plugin (plugins/chipset/ioapic): what the plugin gives in its
  start, once it has mapped the registers. The functions here then call the plugin's. NULL: they
  run on the C code of models/ioapic.c.*/
typedef struct ioapic_plugin_t {
        void (*close)(void);
        void (*reset)(void);
        void (*set_pin)(int pin, int state);
        void (*eoi)(uint8_t vector);
        uint32_t (*read_reg)(uint8_t reg);
        void (*write_reg)(uint8_t reg, uint32_t val);
} ioapic_plugin_t;
extern const ioapic_plugin_t *ioapic_plugin;

/*For the tests.*/
uint32_t ioapic_read_reg(uint8_t reg);
void ioapic_write_reg(uint8_t reg, uint32_t val);

#endif /* _IOAPIC_H_ */
