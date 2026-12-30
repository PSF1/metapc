#include "ibm.h"
#include "device.h"
#include "io.h"
#include "mem.h"
#include "pic.h"

#include "pci.h"

/* Cards 0-31 are the devices of bus 0; PCI_AGP_CARD is device 0 of the bus behind the chipset's
   PCI-to-AGP bridge, the AGP slot. */
#define PCI_CARDS (PCI_AGP_CARD + 1)

void (*pci_card_write[PCI_CARDS])(int func, int addr, uint8_t val, void *priv);
uint8_t (*pci_card_read[PCI_CARDS])(int func, int addr, void *priv);
void *pci_priv[PCI_CARDS];
static int pci_irq_routing[PCI_CARDS];
static int pci_irq_active[PCI_CARDS];
static int pci_irqs[4];
static int pci_card_valid[PCI_CARDS];

/* The bus number the BIOS gave the bus behind the PCI-to-AGP bridge (0: none yet). Buses past it
   would be behind bridges on it, and there are none. */
static int pci_agp_secondary;

static int pci_index, pci_func, pci_card, pci_bus, pci_enable, pci_key;
int pci_burst_time, pci_nonburst_time;
int agp_burst_time, agp_nonburst_time;
double agp_bus_timing;

/* The card a configuration cycle on this bus and device goes to, or -1 for none. */
static int pci_target(int bus, int card) {
        if (!bus)
                return card;
        if (pci_agp_secondary && bus == pci_agp_secondary && !card)
                return PCI_AGP_CARD;
        return -1;
}

void pci_set_agp_bus(int secondary) { pci_agp_secondary = secondary; }

void pci_cf8_write(uint16_t port, uint32_t val, void *p) {
        pci_index = val & 0xff;
        pci_func = (val >> 8) & 7;
        pci_card = (val >> 11) & 31;
        pci_bus = (val >> 16) & 0xff;
        pci_enable = (val >> 31) & 1;
}

uint32_t pci_cf8_read(uint16_t port, void *p) {
        return pci_index | (pci_func << 8) | (pci_card << 11) | (pci_bus << 16) | (pci_enable << 31);
}

void pci_write(uint16_t port, uint8_t val, void *priv) {
        //        pclog("pci_write: port=%04x val=%02x %08x:%08x\n", port, val, cs, pc);
        switch (port) {
        case 0xcfc:
        case 0xcfd:
        case 0xcfe:
        case 0xcff:
                if (!pci_enable)
                        return;

                //                pclog("PCI write bus %i card %i func %i index %02X val %02X  %04X:%04X\n", pci_bus, pci_card,
                //                pci_func, pci_index | (port & 3), val, CS, pc);

                {
                        int target = pci_target(pci_bus, pci_card);
                        if (target >= 0 && pci_card_write[target])
                                pci_card_write[target](pci_func, pci_index | (port & 3), val, pci_priv[target]);
                }
                break;
        }
}

uint8_t pci_read(uint16_t port, void *priv) {
        //        pclog("pci_read: port=%04x  %08x:%08x\n", port, cs, pc);
        switch (port) {
        case 0xcfc:
        case 0xcfd:
        case 0xcfe:
        case 0xcff:
                if (!pci_enable)
                        return 0xff;

                //                pclog("PCI read  bus %i card %i func %i index %02X\n", pci_bus, pci_card, pci_func, pci_index |
                //                (port & 3));

                {
                        int target = pci_target(pci_bus, pci_card);
                        if (target >= 0 && pci_card_read[target])
                                return pci_card_read[target](pci_func, pci_index | (port & 3), pci_priv[target]);
                }
                return 0xff;
        }
        return 0xff;
}

void pci_type2_write(uint16_t port, uint8_t val, void *priv);
uint8_t pci_type2_read(uint16_t port, void *priv);

void pci_type2_write(uint16_t port, uint8_t val, void *priv) {
        //        pclog("pci_type2_write: port=%04x val=%02x %08x:%08x\n", port, val, cs, pc);
        if (port == 0xcf8) {
                pci_func = (val >> 1) & 7;
                /* A key written while the registers are open leaves them open. */
                if (!pci_key && (val & 0xf0))
                        io_sethandler(0xc000, 0x1000, pci_type2_read, NULL, NULL, pci_type2_write, NULL, NULL, NULL);
                else if (pci_key && !(val & 0xf0))
                        io_removehandler(0xc000, 0x1000, pci_type2_read, NULL, NULL, pci_type2_write, NULL, NULL, NULL);
                pci_key = val & 0xf0;
        } else if (port == 0xcfa) {
                pci_bus = val;
        } else {
                pci_card = (port >> 8) & 0xf;
                pci_index = port & 0xff;

                //                pclog("PCI write bus %i card %i func %i index %02X val %02X  %04X:%04X\n", pci_bus, pci_card,
                //                pci_func, pci_index | (port & 3), val, CS, pc);

                if (!pci_bus && pci_card_write[pci_card])
                        pci_card_write[pci_card](pci_func, pci_index | (port & 3), val, pci_priv[pci_card]);
        }
}

uint8_t pci_type2_read(uint16_t port, void *priv) {
        //        pclog("pci_type2_read: port=%04x  %08x:%08x\n", port, cs, pc);
        if (port == 0xcf8) {
                return pci_key | (pci_func << 1);
        } else if (port == 0xcfa) {
                return pci_bus;
        } else {
                pci_card = (port >> 8) & 0xf;
                pci_index = port & 0xff;

                //                pclog("PCI read  bus %i card %i func %i index %02X           %04X:%04X\n", pci_bus, pci_card,
                //                pci_func, pci_index | (port & 3), CS, pc);

                if (!pci_bus && pci_card_write[pci_card])
                        return pci_card_read[pci_card](pci_func, pci_index | (port & 3), pci_priv[pci_card]);
        }
        return 0xff;
}

void pci_set_irq_routing(int pci_int, int irq) {
        pci_irqs[pci_int - 1] = irq;
        //        pclog("pci_set_irq_routing: pci_int=%i irq=%i\n", pci_int, irq);
}

void pci_set_card_routing(int card, int pci_int) {
        pci_irq_routing[card] = pci_int;
        //        pclog("pci_irq_routing: card=%i pci_int=%i\n", card, pci_int);
}

/*An I/O APIC wired to PIRQA#-PIRQD# (pirq 0-3), told when a line goes up or down. The cards
  sharing a line hold it up together.*/
void (*pci_pirq_hook)(int pirq, int state);
static int pci_pirq_count[4];
/*Set while a PCI interrupt the PIIX routes to an IRQ goes to the 8259: it is not on the ISA bus,
  so an I/O APIC's ISA inputs do not see it.*/
int pci_irq_to_pic;

void pci_set_irq(int card, int pci_int) {
        //        pclog("pci_set_irq: card=%i irq_routing=%i\n", card, pci_irq_routing[card]);
        if (pci_irq_routing[card]) {
                int irq = ((pci_int - PCI_INTA) + (pci_irq_routing[card] - PCI_INTA)) & 3;
                //                pclog("  irq=%i pci_irqs=%i active=%i\n", irq, pci_irqs[irq], pci_irq_active[card]);
                if (pci_irqs[irq] != PCI_IRQ_DISABLED && !pci_irq_active[card]) {
                        pci_irq_to_pic = 1;
                        picint(1 << pci_irqs[irq]);
                        pci_irq_to_pic = 0;
                }
                if (!pci_irq_active[card] && pci_pirq_count[irq]++ == 0 && pci_pirq_hook)
                        pci_pirq_hook(irq, 1);
                pci_irq_active[card] = 1;
        }
}

void pci_clear_irq(int card, int pci_int) {
        //        pclog("pci_clear_irq: card=%i irq_routing=%i\n", card, pci_irq_routing[card]);
        if (pci_irq_routing[card]) {
                int irq = ((pci_int - PCI_INTA) + (pci_irq_routing[card] - PCI_INTA)) & 3;
                //                pclog("  irq=%i pci_irqs=%i active=%i\n", irq, pci_irqs[irq], pci_irq_active[card]);
                if (pci_irqs[irq] != PCI_IRQ_DISABLED && pci_irq_active[card]) {
                        pci_irq_to_pic = 1;
                        picintc(1 << pci_irqs[irq]);
                        pci_irq_to_pic = 0;
                }
                if (pci_irq_active[card] && pci_pirq_count[irq] > 0 && --pci_pirq_count[irq] == 0 && pci_pirq_hook)
                        pci_pirq_hook(irq, 0);
                pci_irq_active[card] = 0;
        }
}

void pci_init(int type) {
        int c;

        PCI = 1;
        pci_key = pci_func = pci_bus = 0; /* closed: the machine's start took the handlers out */

        if (type == PCI_CONFIG_TYPE_1) {
                io_sethandler(0x0cf8, 0x0001, NULL, NULL, pci_cf8_read, NULL, NULL, pci_cf8_write, NULL);
                io_sethandler(0x0cfc, 0x0004, pci_read, NULL, NULL, pci_write, NULL, NULL, NULL);
        } else {
                io_sethandler(0x0cf8, 0x0001, pci_type2_read, NULL, NULL, pci_type2_write, NULL, NULL, NULL);
                io_sethandler(0x0cfa, 0x0001, pci_type2_read, NULL, NULL, pci_type2_write, NULL, NULL, NULL);
        }

        for (c = 0; c < PCI_CARDS; c++) {
                pci_card_read[c] = NULL;
                pci_card_write[c] = NULL;
                pci_priv[c] = NULL;
                pci_irq_routing[c] = 0;
                pci_irq_active[c] = 0;
                pci_card_valid[c] = 0;
        }

        for (c = 0; c < 4; c++) {
                pci_irqs[c] = PCI_IRQ_DISABLED;
                pci_pirq_count[c] = 0;
        }

        pci_agp_secondary = 0;
}

void pci_slot(int card) { pci_card_valid[card] = 1; }

void pci_agp_slot(void) { pci_card_valid[PCI_AGP_CARD] = 1; }

int pci_agp_slot_used(void) { return PCI && (pci_card_read[PCI_AGP_CARD] || pci_card_write[PCI_AGP_CARD]); }

int pci_add_agp(uint8_t (*read)(int func, int addr, void *priv), void (*write)(int func, int addr, uint8_t val, void *priv),
                void *priv) {
        if (!PCI || !pci_card_valid[PCI_AGP_CARD] || pci_card_read[PCI_AGP_CARD] || pci_card_write[PCI_AGP_CARD])
                return -1;
        pci_card_read[PCI_AGP_CARD] = read;
        pci_card_write[PCI_AGP_CARD] = write;
        pci_priv[PCI_AGP_CARD] = priv;
        return PCI_AGP_CARD;
}

void pci_add_specific(int card, uint8_t (*read)(int func, int addr, void *priv),
                      void (*write)(int func, int addr, uint8_t val, void *priv), void *priv) {
        pci_card_read[card] = read;
        pci_card_write[card] = write;
        pci_priv[card] = priv;
}

int pci_add(uint8_t (*read)(int func, int addr, void *priv), void (*write)(int func, int addr, uint8_t val, void *priv),
            void *priv) {
        int c;

        if (!PCI)
                return -1;

        for (c = 0; c < 32; c++) {
                if (pci_card_valid[c] && !pci_card_read[c] && !pci_card_write[c]) {
                        pci_card_read[c] = read;
                        pci_card_write[c] = write;
                        pci_priv[c] = priv;
                        return c;
                }
        }

        if (current_device_name)
                warning("Failed to initialise PCI device '%s' due to insufficient available slots", current_device_name);
        else
                warning("Failed to initialise PCI device due to insufficient available slots");
        return -1;
}
