/*
  compaq.c - Compaq Deskpro 386 memory remapping, a C chipset plugin for
  MetaPC (see README.md).

  A copy of src/models/compaq.c, the board logic of the Compaq Deskpro 386:
  it behaves the same, access for access (tests/chipset checks the two
  against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The Deskpro 386 has no chipset registers MetaPC emulates: it only shows
  the RAM from A0000h to FFFFFh (the 384 KB the video memory and the ROMs
  hide below 1 MB) again at FA0000h-FFFFFFh, at the top of the first 16 MB.
  An access to FA0000h + x goes to the RAM at 80000h + (x & 7FFFFh); the
  mapping is set when the machine starts, as RAM of the board's own
  (MEM_MAPPING_INTERNAL), and its code can be run from ram + A0000h.

  The accesses note the page they reach in the CPU's lookup tables
  (addreadlookup(), addwritelookup()) as RAM accesses do, and writes go
  through mem_write_ram*_page(), which tells the dynamic recompiler about
  code written over.
*/
#include "ibm.h"
#include "mem.h"

static mem_mapping_t compaq_ram_mapping;

static uint8_t compaq_read_ram(uint32_t addr, void *priv) {
        addr = (addr & 0x7ffff) + 0x80000;
        addreadlookup(mem_logical_addr, addr);
        return ram[addr];
}
static uint16_t compaq_read_ramw(uint32_t addr, void *priv) {
        addr = (addr & 0x7ffff) + 0x80000;
        addreadlookup(mem_logical_addr, addr);
        return *(uint16_t *)&ram[addr];
}
static uint32_t compaq_read_raml(uint32_t addr, void *priv) {
        addr = (addr & 0x7ffff) + 0x80000;
        addreadlookup(mem_logical_addr, addr);
        return *(uint32_t *)&ram[addr];
}
static void compaq_write_ram(uint32_t addr, uint8_t val, void *priv) {
        addr = (addr & 0x7ffff) + 0x80000;
        addwritelookup(mem_logical_addr, addr);
        mem_write_ramb_page(addr, val, &pages[addr >> 12]);
}
static void compaq_write_ramw(uint32_t addr, uint16_t val, void *priv) {
        addr = (addr & 0x7ffff) + 0x80000;
        addwritelookup(mem_logical_addr, addr);
        mem_write_ramw_page(addr, val, &pages[addr >> 12]);
}
static void compaq_write_raml(uint32_t addr, uint32_t val, void *priv) {
        addr = (addr & 0x7ffff) + 0x80000;
        addwritelookup(mem_logical_addr, addr);
        mem_write_raml_page(addr, val, &pages[addr >> 12]);
}

/*compaq_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        mem_mapping_add(&compaq_ram_mapping, 0xfa0000, 0x60000, compaq_read_ram, compaq_read_ramw, compaq_read_raml,
                        compaq_write_ram, compaq_write_ramw, compaq_write_raml, ram + 0xa0000, MEM_MAPPING_INTERNAL, NULL);
        return 0;
}
