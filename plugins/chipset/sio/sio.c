/*
  sio.c - Intel 82378IB System I/O (SIO), a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/sio.c, the PCI-to-ISA bridge of the Intel Premiere/PCI and
  Packard Bell PB520R machines: it behaves the same, register for register
  (tests/chipset checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  One PCI card, function 0 only (other functions read FFh and take nothing). The
  board says which card it is (chipset_pci_card) and how its slots are wired
  to the chip's interrupt inputs (the C code sets that). Its 256 bytes of
  configuration space read back as written except for these:

    00h-03h  8086h, 0484h; not writable, nor 08h-0Bh, 0Eh and 0Fh-4Bh
    04h      command: only bit 3 is kept, bits 2-0 are set;  05h, 06h always 0;
             07h always 02h
    60h-63h  the IRQ a PCI interrupt gives (bits 3-0; none with bit 7 set):
             INTA, INTC, INTB and INTD, in this order
    A2h      bit 7: a write to port B2h asks for a system management interrupt
    AAh-ABh  what asked for one (AAh bit 7: port B2h); a write only clears bits

  Ports B2h and B3h (APM control and status) keep what is written.
*/
#include <string.h>

#include "ibm.h"
#include "c-plugins.h"
#include "io.h"
#include "pci.h"
#include "x86.h"

typedef struct sio_t {
        struct {
                uint8_t apmc, apms;
        } pm;
} sio_t;
static sio_t sio;
static uint8_t card_sio[256];

#define REG_SMIEN 0xa2
#define REG_SMIREQ 0xaa

#define SMIEN_APMC (1 << 7)
#define SMIREQ_RAPMC (1 << 7)

/*The PCI interrupt each of 60h-63h routes.*/
static const int route_pci_int[4] = {PCI_INTA, PCI_INTC, PCI_INTB, PCI_INTD};

static void sio_write(int func, int addr, uint8_t val, void *priv) {
        if (func > 0)
                return;

        if (addr >= 0x0f && addr < 0x4c)
                return;

        switch (addr) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
        case 0x0e:
                return;

        case 0x04: /*Command register*/
                val &= 0x08;
                val |= 0x07;
                break;
        case 0x05:
                val = 0;
                break;

        case 0x06: /*Status*/
                val = 0;
                break;
        case 0x07:
                val = 0x02;
                break;

        case 0x60:
        case 0x61:
        case 0x62:
        case 0x63:
                pci_set_irq_routing(route_pci_int[addr - 0x60], (val & 0x80) ? PCI_IRQ_DISABLED : (val & 0xf));
                break;

        case REG_SMIREQ:
                card_sio[addr] &= val;
                return;
        case REG_SMIREQ + 1:
                card_sio[addr] &= val;
                return;
        }
        card_sio[addr] = val;
}

static uint8_t sio_read(int func, int addr, void *priv) {
        if (func > 0)
                return 0xff;

        return card_sio[addr];
}

static uint8_t sio_apm_read(uint16_t port, void *p) {
        sio_t *sio = (sio_t *)p;
        uint8_t ret = 0xff;

        switch (port) {
        case 0xb2:
                ret = sio->pm.apmc;
                break;

        case 0xb3:
                ret = sio->pm.apms;
                break;
        }
        return ret;
}

static void sio_apm_write(uint16_t port, uint8_t val, void *p) {
        sio_t *sio = (sio_t *)p;

        switch (port) {
        case 0xb2:
                sio->pm.apmc = val;
                if (card_sio[REG_SMIEN] & SMIEN_APMC) {
                        card_sio[REG_SMIREQ] |= SMIREQ_RAPMC;
                        x86_smi_trigger();
                }
                break;

        case 0xb3:
                sio->pm.apms = val;
                break;
        }
}

/*sio_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        memset(&sio, 0, sizeof(sio_t));

        pci_add_specific(chipset_pci_card, sio_read, sio_write, NULL);

        memset(card_sio, 0, 256);
        card_sio[0x00] = 0x86;
        card_sio[0x01] = 0x80; /*Intel*/
        card_sio[0x02] = 0x84;
        card_sio[0x03] = 0x04; /*82378IB (SIO)*/
        card_sio[0x04] = 0x07;
        card_sio[0x05] = 0x00;
        card_sio[0x06] = 0x00;
        card_sio[0x07] = 0x02;
        card_sio[0x08] = 0x03; /*A0 stepping*/

        card_sio[0x40] = 0x20;
        card_sio[0x41] = 0x00;
        card_sio[0x42] = 0x04;
        card_sio[0x43] = 0x00;
        card_sio[0x44] = 0x20;
        card_sio[0x45] = 0x10;
        card_sio[0x46] = 0x0f;
        card_sio[0x47] = 0x00;
        card_sio[0x48] = 0x01;
        card_sio[0x49] = 0x10;
        card_sio[0x4a] = 0x10;
        card_sio[0x4b] = 0x0f;
        card_sio[0x4c] = 0x56;
        card_sio[0x4d] = 0x40;
        card_sio[0x4e] = 0x07;
        card_sio[0x4f] = 0x4f;
        card_sio[0x54] = 0x00;
        card_sio[0x55] = 0x00;
        card_sio[0x56] = 0x00;
        card_sio[0x60] = 0x80;
        card_sio[0x61] = 0x80;
        card_sio[0x62] = 0x80;
        card_sio[0x63] = 0x80;
        card_sio[0x80] = 0x78;
        card_sio[0x81] = 0x00;
        card_sio[0xa0] = 0x08;
        card_sio[0xa8] = 0x0f;

        io_sethandler(0x00b2, 0x0002, sio_apm_read, NULL, NULL, sio_apm_write, NULL, NULL, &sio);
        return 0;
}
