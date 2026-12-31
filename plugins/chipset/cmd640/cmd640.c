/*
  cmd640.c - CMD Technology CMD640B IDE controller, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/models/cmd640.c, the PCI IDE controller of the Packard Bell
  PB520R machine: it behaves the same, register for register (tests/chipset
  checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  Only the legacy mode: the two IDE channels at their usual ports. One PCI
  card (chipset_pci_card), function 0 only (other functions read FFh and take
  nothing), 1095h, 0640h. Of its configuration space only these are
  writable; the others read what they do at start:

    04h      command: bit 0 turns both channels on, clear, off; bits 6 and 0
             are kept. It starts at 01h with both off, until it is written
    07h      bits 7, 2 and 1
    3Ch      interrupt line, 0Eh at start
*/
#include <string.h>

#include "ibm.h"
#include "c-plugins.h"
#include "ide.h"
#include "pci.h"

static uint8_t card_cmd640[256];

static void cmd640_write(int func, int addr, uint8_t val, void *priv) {
        if (func > 0)
                return;

        switch (addr) {
        case 0x04:
                ide_pri_disable();
                ide_sec_disable();
                if (val & 0x01) {
                        ide_pri_enable();
                        ide_sec_enable();
                }
                card_cmd640[0x04] = val & 0x41;
                break;
        case 0x07:
                card_cmd640[0x07] = val & 0x86;
                break;
        case 0x3c:
                card_cmd640[0x3c] = val;
                break;
        }
}

static uint8_t cmd640_read(int func, int addr, void *p) {
        if (func > 0)
                return 0xff;

        return card_cmd640[addr];
}

/*cmd640b_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        pci_add_specific(chipset_pci_card, cmd640_read, cmd640_write, NULL);

        memset(card_cmd640, 0, 256);
        card_cmd640[0x00] = 0x95;
        card_cmd640[0x01] = 0x10; /**/
        card_cmd640[0x02] = 0x40;
        card_cmd640[0x03] = 0x06; /*CMD640*/
        card_cmd640[0x04] = 0x01;
        card_cmd640[0x05] = 0x00;
        card_cmd640[0x06] = 0x00;
        card_cmd640[0x07] = 0x02;
        card_cmd640[0x08] = 0x00; /*Revision*/
        card_cmd640[0x09] = 0x00; /*Programming interface*/
        card_cmd640[0x0a] = 0x01; /*Sub class - IDE controller*/
        card_cmd640[0x0b] = 0x01; /*Base class - Mass storage controller*/

        card_cmd640[0x3c] = 0x0e; /*Interrupt line*/
        card_cmd640[0x3d] = 1;

        card_cmd640[0x50] = 0x02; /*Revision = 2*/
        card_cmd640[0x51] = 0x80; /*2nd port disabled, drive 1 read ahead disabled*/
        card_cmd640[0x57] = 0x0c; /*Drive 2/3 read ahead disabled*/
        card_cmd640[0x59] = 0x40; /*Burst length*/

        ide_pri_disable();
        ide_sec_disable();
        return 0;
}
