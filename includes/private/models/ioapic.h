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

/*For the tests.*/
uint32_t ioapic_read_reg(uint8_t reg);
void ioapic_write_reg(uint8_t reg, uint32_t val);

#endif /* _IOAPIC_H_ */
