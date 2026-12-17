/*
  um8881f.c - UMC UM8881F and UM8886F, part of the um866x C chipset plugin
  for MetaPC (see README.md).

  A copy of src/models/um8881f.c: it behaves the same, register for
  register (tests/chipset checks the two against each other). No machine of
  MetaPC's has these chips yet.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  Two PCI devices, each with 256 bytes of configuration space that hold what
  is written to them, from 04h on; 00h-03h are the IDs and cannot be
  written:

    card 16  UM8881F host to PCI bridge: vendor 1060h (UMC), device 8881h
    card 18  UM8886F PCI to ISA bridge: vendor 1060h, device 8886h

  The function number is not looked at. On the UM8881F, a write to 54h, or
  one that changes bits 7-6 of 55h, flushes the memory caches: the C code
  had the shadow RAM settings there (E0000h and F0000h), left out (they are
  comments in it).

  The two cards are only added when the machine starts: their registers are
  not cleared then (they are kept from the last time).
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"
#include "pci.h"

static uint8_t card_16[256];
static uint8_t card_18[256];

static void um8881f_write(int func, int addr, uint8_t val, void *priv) {
        if (addr == 0x54)
                flushmmucache_nopc();
        if (addr == 0x55) {
                if ((card_16[0x55] ^ val) & 0xc0)
                        flushmmucache_nopc();
        }
        if (addr >= 4)
                card_16[addr] = val;
}

static uint8_t um8881f_read(int func, int addr, void *priv) { return card_16[addr]; }

static void um8886f_write(int func, int addr, uint8_t val, void *priv) {
        if (addr >= 4)
                card_18[addr] = val;
}

static uint8_t um8886f_read(int func, int addr, void *priv) { return card_18[addr]; }

/*um8881f_init() of the C code.*/
void um8881f_start(void) {
        pci_add_specific(16, um8881f_read, um8881f_write, NULL);
        pci_add_specific(18, um8886f_read, um8886f_write, NULL);

        card_16[0] = card_18[0] = 0x60; /*UMC*/
        card_16[1] = card_18[1] = 0x10;
        card_16[2] = 0x81;
        card_16[3] = 0x88; /*UM8881 Host - PCI bridge*/
        card_18[2] = 0x86;
        card_18[3] = 0x88; /*UM8886 PCI - ISA bridge*/
}
