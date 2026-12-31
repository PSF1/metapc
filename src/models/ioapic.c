/*
  MetaPC Intel 82093AA I/O APIC (Copyright 2026 Pedro A. Pelaez, GPL v2):
  the index and data registers, 24 redirection entries, edge and level
  inputs with Remote IRR, ExtINT for the 8259 (see ioapic.h).
*/

#include <string.h>

#include "ibm.h"
#include "mem.h"
#include "apic.h"
#include "ioapic.h"
#ifdef PCEM_TINYCC
#include "c-plugins.h"
#endif

/*Redirection entry bits (low dword)*/
#define RTE_DELIVERY_STATUS (1 << 12)
#define RTE_REMOTE_IRR (1 << 14)
#define RTE_LEVEL (1 << 15)
#define RTE_MASKED (1 << 16)
#define RTE_READONLY (RTE_DELIVERY_STATUS | RTE_REMOTE_IRR)

/*Version 11h, 24 entries (the highest is 17h).*/
#define IOAPIC_VERSION 0x00170011

static struct {
        uint32_t base;
        uint8_t index;
        uint8_t id;
        uint32_t rte_lo[IOAPIC_PINS], rte_hi[IOAPIC_PINS];
        int pin_level[IOAPIC_PINS];
        int present;
        mem_mapping_t mapping;
} ioapic;

const ioapic_plugin_t *ioapic_plugin; /*plugins/chipset/ioapic, when it runs the I/O APIC*/

static int rte_mode(int pin) { return (ioapic.rte_lo[pin] >> 8) & 7; }

/*The CPUs the unmasked ExtINT entries send the 8259 to.*/
static void ioapic_update_extint(void) {
        int mask = 0;
        int pin;

        for (pin = 0; pin < IOAPIC_PINS; pin++) {
                uint32_t lo = ioapic.rte_lo[pin];

                if (!(lo & RTE_MASKED) && rte_mode(pin) == APIC_DM_EXTINT) {
                        /*the I/O APIC sends ExtINT as a message to the destination's CPUs*/
                        mask |= apic_match(ioapic.rte_hi[pin] >> 24, (lo >> 11) & 1);
                }
        }
        apic_extint_cpus = mask;
}

static void ioapic_send(int pin) {
        uint32_t lo = ioapic.rte_lo[pin];
        int mode = rte_mode(pin);

        if (lo & RTE_MASKED)
                return;
        if (mode == APIC_DM_EXTINT)
                return; /*the 8259's own INTR (apic_extint_cpus)*/
        if (lo & RTE_LEVEL) {
                if (ioapic.rte_lo[pin] & RTE_REMOTE_IRR)
                        return; /*the CPU has not sent the EOI of the last one*/
                ioapic.rte_lo[pin] |= RTE_REMOTE_IRR;
        }
        apic_bus_message(ioapic.rte_hi[pin] >> 24, (lo >> 11) & 1, mode, lo & 0xff, (lo & RTE_LEVEL) ? 1 : 0, -1);
}

void ioapic_set_pin(int pin, int state) {
        if (ioapic_plugin) {
                ioapic_plugin->set_pin(pin, state);
                return;
        }
        if (!ioapic.present || pin < 0 || pin >= IOAPIC_PINS)
                return;
        if (state == 2) { /*a pulse*/
                if (!(ioapic.rte_lo[pin] & RTE_LEVEL))
                        ioapic_send(pin);
                else if (!ioapic.pin_level[pin]) {
                        ioapic.pin_level[pin] = 1;
                        ioapic_send(pin);
                }
                return;
        }
        if (state) {
                int was = ioapic.pin_level[pin];

                ioapic.pin_level[pin] = 1;
                if ((ioapic.rte_lo[pin] & RTE_LEVEL) || !was)
                        ioapic_send(pin);
        } else
                ioapic.pin_level[pin] = 0;
}

void ioapic_eoi(uint8_t vector) {
        int pin;

        if (ioapic_plugin) {
                ioapic_plugin->eoi(vector);
                return;
        }
        if (!ioapic.present)
                return;
        for (pin = 0; pin < IOAPIC_PINS; pin++) {
                if ((ioapic.rte_lo[pin] & 0xff) == vector && (ioapic.rte_lo[pin] & RTE_REMOTE_IRR)) {
                        ioapic.rte_lo[pin] &= ~RTE_REMOTE_IRR;
                        if ((ioapic.rte_lo[pin] & RTE_LEVEL) && ioapic.pin_level[pin])
                                ioapic_send(pin); /*still asserted*/
                }
        }
}

uint32_t ioapic_read_reg(uint8_t reg) {
        if (ioapic_plugin)
                return ioapic_plugin->read_reg(reg);
        switch (reg) {
        case 0x00:
                return (uint32_t)ioapic.id << 24;
        case 0x01:
                return IOAPIC_VERSION;
        case 0x02: /*arbitration ID*/
                return (uint32_t)ioapic.id << 24;
        }
        if (reg >= 0x10 && reg < 0x10 + 2 * IOAPIC_PINS) {
                int pin = (reg - 0x10) >> 1;

                return (reg & 1) ? ioapic.rte_hi[pin] : ioapic.rte_lo[pin];
        }
        return 0xffffffff;
}

void ioapic_write_reg(uint8_t reg, uint32_t val) {
        if (ioapic_plugin) {
                ioapic_plugin->write_reg(reg, val);
                return;
        }
        if (reg == 0x00) {
                ioapic.id = (val >> 24) & 0x0f;
                return;
        }
        if (reg >= 0x10 && reg < 0x10 + 2 * IOAPIC_PINS) {
                int pin = (reg - 0x10) >> 1;

                if (reg & 1)
                        ioapic.rte_hi[pin] = val & 0xff000000;
                else {
                        uint32_t was = ioapic.rte_lo[pin];

                        ioapic.rte_lo[pin] = (val & ~RTE_READONLY) | (was & RTE_REMOTE_IRR);
                        if (!(ioapic.rte_lo[pin] & RTE_LEVEL))
                                ioapic.rte_lo[pin] &= ~RTE_REMOTE_IRR;
                        /*unmasked with a level input still high: it goes now*/
                        if ((was & RTE_MASKED) && !(val & RTE_MASKED) && (val & RTE_LEVEL) && ioapic.pin_level[pin])
                                ioapic_send(pin);
                }
                ioapic_update_extint();
        }
}

/*IOREGSEL at base + 00h, IOWIN at base + 10h; the 82093AA takes only 32-bit accesses to them,
  narrower ones are let through as parts of them.*/
static uint32_t ioapic_mem_readl(uint32_t addr, void *p) {
        switch (addr & 0xff) {
        case 0x00:
                return ioapic.index;
        case 0x10:
                return ioapic_read_reg(ioapic.index);
        }
        return 0xffffffff;
}

static uint16_t ioapic_mem_readw(uint32_t addr, void *p) { return ioapic_mem_readl(addr & ~3, p) >> ((addr & 2) * 8); }

static uint8_t ioapic_mem_readb(uint32_t addr, void *p) { return ioapic_mem_readl(addr & ~3, p) >> ((addr & 3) * 8); }

static void ioapic_mem_writel(uint32_t addr, uint32_t val, void *p) {
        switch (addr & 0xff) {
        case 0x00:
                ioapic.index = val & 0xff;
                break;
        case 0x10:
                ioapic_write_reg(ioapic.index, val);
                break;
        }
}

static void ioapic_mem_writew(uint32_t addr, uint16_t val, void *p) {
        if ((addr & 0xff) == 0x00)
                ioapic.index = val & 0xff;
}

static void ioapic_mem_writeb(uint32_t addr, uint8_t val, void *p) {
        if ((addr & 0xff) == 0x00)
                ioapic.index = val;
}

void ioapic_reset(void) {
        int pin;

        if (ioapic_plugin) {
                ioapic_plugin->reset();
                return;
        }
        ioapic.index = 0;
        for (pin = 0; pin < IOAPIC_PINS; pin++) {
                ioapic.rte_lo[pin] = RTE_MASKED;
                ioapic.rte_hi[pin] = 0;
                ioapic.pin_level[pin] = 0;
        }
        ioapic_update_extint();
}

void ioapic_init(uint32_t base, uint8_t id) {
        ioapic_plugin = NULL;
#ifdef PCEM_TINYCC
        chipset_ioapic_base = base;
        chipset_ioapic_id = id;
        if (c_chipset_start("ioapic"))
                return; /*plugins/chipset/ioapic*/
        ioapic_plugin = NULL; /*a start that failed may have set it*/
#endif
        memset(&ioapic, 0, sizeof(ioapic));
        ioapic.base = base;
        ioapic.id = id & 0x0f;
        ioapic.present = 1;
        ioapic_reset();
        mem_mapping_add(&ioapic.mapping, base, 0x100, ioapic_mem_readb, ioapic_mem_readw, ioapic_mem_readl, ioapic_mem_writeb,
                        ioapic_mem_writew, ioapic_mem_writel, NULL, MEM_MAPPING_EXTERNAL, NULL);
}

void ioapic_close(void) {
        if (ioapic_plugin) {
                ioapic_plugin->close();
                ioapic_plugin = NULL;
                return;
        }
        ioapic.present = 0;
        apic_extint_cpus = 0;
}
