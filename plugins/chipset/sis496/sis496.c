/*
  sis496.c - SiS 496/497 chipset, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/devices/sis496.c, the chipset of the "Award SiS 496/497" 486
  board: it behaves the same, register for register (tests/chipset checks the
  two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is PCI device 5: 256 bytes of configuration space (the same for
  every function). 04h-07h and 40h-FFh read back what is written, the rest is
  not writable: 1039h, 0496h (SiS 496/497), revision 2, class 06h (bridge).
  Those that do something:

    44h      the shadow RAM: a bit for each 32 KB from C0000h, bit 0 the first
    45h      bits 1-0, where the areas of 44h are read from and written to:
             0 read from the ROM, written to the RAM
             1 the ROM
             2 the RAM
             3 read from the RAM, not written
             The other areas are the ROM (or the bus).
    C0h-C3h  the IRQ of the PCI interrupt lines INTA to INTD: bits 3-0, if
             bit 7 is set (clear: none)

  The interrupt lines of the board's slots (devices 11, 13 and 15) are set
  when the machine starts, and the 8259s have the registers at 4D0h and 4D1h
  that make each IRQ edge or level triggered.
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"
#include "pci.h"
#include "pic.h"

static uint8_t pci_conf[256];

static void sis496_recalcmapping(void) {
        static const int states[4] = {MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL,
                                      MEM_READ_INTERNAL | MEM_WRITE_INTERNAL, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL};
        int c;

        for (c = 0; c < 8; c++)
                mem_set_mem_state(0xc0000 + (c << 15), 0x8000,
                                  (pci_conf[0x44] & (1 << c)) ? states[pci_conf[0x45] & 3]
                                                              : (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL));
        flushmmucache();
}

static void sis496_write(int func, int addr, uint8_t val, void *priv) {
        uint8_t old = pci_conf[addr];

        if ((addr >= 4 && addr < 8) || addr >= 0x40)
                pci_conf[addr] = val;

        switch (addr) {
        case 0x44: /*Shadow configure*/
        case 0x45:
                if (old != val)
                        sis496_recalcmapping();
                break;

        case 0xc0: /*IRQ routing*/
        case 0xc1:
        case 0xc2:
        case 0xc3:
                pci_set_irq_routing(PCI_INTA + (addr - 0xc0), (val & 0x80) ? (val & 0xf) : PCI_IRQ_DISABLED);
                break;
        }
}

static uint8_t sis496_read(int func, int addr, void *priv) { return pci_conf[addr]; }

/*sis496_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        pci_add_specific(5, sis496_read, sis496_write, NULL);

        memset(pci_conf, 0, sizeof(pci_conf));
        pci_conf[0x00] = 0x39; /*SiS*/
        pci_conf[0x01] = 0x10;
        pci_conf[0x02] = 0x96; /*496/497*/
        pci_conf[0x03] = 0x04;

        pci_conf[0x04] = 7;
        pci_conf[0x05] = 0;

        pci_conf[0x06] = 0x80;
        pci_conf[0x07] = 0x02;

        pci_conf[0x08] = 2; /*Device revision*/

        pci_conf[0x09] = 0x00; /*Device class (PCI bridge)*/
        pci_conf[0x0a] = 0x00;
        pci_conf[0x0b] = 0x06;

        pci_conf[0x0e] = 0x00; /*Single function device*/

        pci_set_card_routing(15, PCI_INTA);
        pci_set_card_routing(13, PCI_INTD);
        pci_set_card_routing(11, PCI_INTC);

        pic_init_elcrx();
        return 0;
}
