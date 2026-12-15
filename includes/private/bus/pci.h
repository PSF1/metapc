#ifndef _PCI_H_
#define _PCI_H_
void pci_init(int type);
void pci_slot(int card);
void pci_add_specific(int card, uint8_t (*read)(int func, int addr, void *priv),
                      void (*write)(int func, int addr, uint8_t val, void *priv), void *priv);
int pci_add(uint8_t (*read)(int func, int addr, void *priv), void (*write)(int func, int addr, uint8_t val, void *priv),
            void *priv);
/* The AGP slot: the board has one (pci_agp_slot), and the card in it is device 0 of the bus behind
   the chipset's PCI-to-AGP bridge. pci_add_agp puts a card there and returns PCI_AGP_CARD, its
   number for pci_set_irq and pci_set_card_routing, or -1 when the board has no free AGP slot.
   The bridge tells the bus which bus number the BIOS gave the bus behind it with pci_set_agp_bus. */
#define PCI_AGP_CARD 32
void pci_agp_slot(void);
int pci_add_agp(uint8_t (*read)(int func, int addr, void *priv), void (*write)(int func, int addr, uint8_t val, void *priv),
                void *priv);
void pci_set_agp_bus(int secondary);
/* A card is in the AGP slot. */
int pci_agp_slot_used(void);
void pci_set_irq_routing(int card, int irq);
void pci_set_card_routing(int card, int pci_int);
void pci_set_irq(int card, int pci_int);
void pci_clear_irq(int card, int pci_int);

#define PCI_REG_COMMAND 0x04

#define PCI_COMMAND_IO 0x01
#define PCI_COMMAND_MEM 0x02

#define PCI_CONFIG_TYPE_1 1
#define PCI_CONFIG_TYPE_2 2

#define PCI_INTA 1
#define PCI_INTB 2
#define PCI_INTC 3
#define PCI_INTD 4

#define PCI_IRQ_DISABLED -1

extern int pci_burst_time, pci_nonburst_time;
/* The AGP slot runs at twice the PCI clock (66 MHz on a 33 MHz PCI bus): CPU cycles per access as for
   PCI, and CPU cycles per AGP clock. */
extern int agp_burst_time, agp_nonburst_time;
extern double agp_bus_timing;

#endif /* _PCI_H_ */
