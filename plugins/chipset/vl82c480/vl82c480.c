/*
  vl82c480.c - VLSI VL82C480 chipset, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/vl82c480.c, the chipset of the IBM PS/1 model 2133:
  it behaves the same, register for register (tests/chipset checks the two
  against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  The cache SRAM's Direct Access mode follows 86Box's
  src/chipset/vl82c480.c (86Box, https://86box.net/, GNU GPL version 2 or
  later; Copyright 2020 Miran Grca).

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is programmed through two ports: ECh takes the number of a
  configuration register, EDh reads or writes that register. Port ECh reads
  back the number last written to it. Only registers 01h-24h take writes;
  register 00h reads 90h, the chipset's ID; the rest read 00h. All are
  cleared when the machine starts.

  Six registers say where the memory from A0000h is read and written from,
  two bits per 16 KB block (bit 0 of the pair: writes go to the RAM; bit 1:
  reads come from the RAM; clear, they go to the bus), bits 1-0 for the
  first block of the 64 KB up to bits 7-6 for the last:

    0Dh  A0000h-AFFFFh      10h  D0000h-DFFFFh
    0Eh  B0000h-BFFFFh      11h  E0000h-EFFFFh
    0Fh  C0000h-CFFFFh      12h  F0000h-FFFFFh

  The other ports:

    92h  bit 1: the A20 gate; bit 0 going from 0 to 1 resets the CPU.
         Reads back what was written (bit 1 also follows EEh).
    EEh  a read turns the A20 gate on, a write turns it off (and bit 1 of
         port 92h with it). Reads FFh.
    EFh  a read resets the CPU. Reads FFh.

  Register 19h (CACHCTL), bits 2-0 = 111b, is Direct Access: the cache's
  128 KB of data SRAM takes the place of the first 128 KB of RAM, so that
  the BIOS can size and test it without touching the RAM (the PS/1 model
  2133 BIOS does it while it counts the memory, with its own code and data
  in the RAM below).
*/
#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"
#include "x86.h"

#define VL82C480_SRAM_SIZE (128 * 1024)

static struct {
        int cfg_index;
        uint8_t cfg_regs[256];

        uint8_t port_92;

        uint8_t sram[VL82C480_SRAM_SIZE];
        mem_mapping_t sram_mapping;
} vl82c480;

#define CFG_ID 0x00
#define CFG_AAXS 0x0d
#define CFG_BAXS 0x0e
#define CFG_CAXS 0x0f
#define CFG_DAXS 0x10
#define CFG_EAXS 0x11
#define CFG_FAXS 0x12
#define CFG_CACHCTL 0x19

#define ID_VL82C480 0x90

static void shadow_control(uint32_t addr, uint32_t size, int state) {
        switch (state) {
        case 0:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 1:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                break;
        case 2:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 3:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                break;
        }
        flushmmucache_nopc();
}

/*The four 16 KB blocks of the 64 KB at base, two bits each.*/
static void shadow_64k(uint32_t base, uint8_t val) {
        shadow_control(base, 0x4000, val & 3);
        shadow_control(base + 0x4000, 0x4000, (val >> 2) & 3);
        shadow_control(base + 0x8000, 0x4000, (val >> 4) & 3);
        shadow_control(base + 0xc000, 0x4000, (val >> 6) & 3);
}

/*The cache SRAM, in Direct Access mode.*/
static uint8_t sram_read(uint32_t addr, void *p) { return vl82c480.sram[addr & (VL82C480_SRAM_SIZE - 1)]; }
static uint16_t sram_readw(uint32_t addr, void *p) { return sram_read(addr, p) | (sram_read(addr + 1, p) << 8); }
static uint32_t sram_readl(uint32_t addr, void *p) { return sram_readw(addr, p) | (sram_readw(addr + 2, p) << 16); }
static void sram_write(uint32_t addr, uint8_t val, void *p) { vl82c480.sram[addr & (VL82C480_SRAM_SIZE - 1)] = val; }
static void sram_writew(uint32_t addr, uint16_t val, void *p) {
        sram_write(addr, val & 0xff, p);
        sram_write(addr + 1, val >> 8, p);
}
static void sram_writel(uint32_t addr, uint32_t val, void *p) {
        sram_writew(addr, val & 0xffff, p);
        sram_writew(addr + 2, val >> 16, p);
}

static void cache_control(uint8_t val) {
        if ((val & 7) == 7)
                mem_mapping_enable(&vl82c480.sram_mapping);
        else
                mem_mapping_disable(&vl82c480.sram_mapping);
        flushmmucache();
}

static void vl82c480_write(uint16_t addr, uint8_t val, void *p) {
        switch (addr) {
        case 0x92:
                if ((mem_a20_alt ^ val) & 2) {
                        mem_a20_alt = val & 2;
                        mem_a20_recalc();
                }
                if ((~vl82c480.port_92 & val) & 1) {
                        softresetx86();
                        cpu_set_edx();
                }
                vl82c480.port_92 = val;
                break;

        case 0xec:
                vl82c480.cfg_index = val;
                break;

        case 0xed:
                if (vl82c480.cfg_index >= 0x01 && vl82c480.cfg_index <= 0x24) {
                        vl82c480.cfg_regs[vl82c480.cfg_index] = val;
                        switch (vl82c480.cfg_index) {
                        case CFG_AAXS:
                                shadow_64k(0xa0000, val);
                                break;
                        case CFG_BAXS:
                                shadow_64k(0xb0000, val);
                                break;
                        case CFG_CAXS:
                                shadow_64k(0xc0000, val);
                                break;
                        case CFG_DAXS:
                                shadow_64k(0xd0000, val);
                                break;
                        case CFG_EAXS:
                                shadow_64k(0xe0000, val);
                                break;
                        case CFG_FAXS:
                                shadow_64k(0xf0000, val);
                                break;
                        case CFG_CACHCTL:
                                cache_control(val);
                                break;
                        }
                }
                break;

        case 0xee:
                if (mem_a20_alt) {
                        vl82c480.port_92 &= ~2;
                        mem_a20_alt = 0;
                        mem_a20_recalc();
                }
                break;
        }
}

static uint8_t vl82c480_read(uint16_t addr, void *p) {
        uint8_t ret = 0xff;

        switch (addr) {
        case 0x92:
                ret = vl82c480.port_92;
                break;

        case 0xec:
                ret = vl82c480.cfg_index;
                break;

        case 0xed:
                ret = vl82c480.cfg_regs[vl82c480.cfg_index];
                break;

        case 0xee:
                if (!mem_a20_alt) {
                        vl82c480.port_92 |= 2;
                        mem_a20_alt = 1;
                        mem_a20_recalc();
                }
                break;

        case 0xef:
                softresetx86();
                cpu_set_edx();
                break;
        }

        return ret;
}

/*vl82c480_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        memset(&vl82c480, 0, sizeof(vl82c480));
        vl82c480.cfg_regs[CFG_ID] = ID_VL82C480;

        mem_mapping_add(&vl82c480.sram_mapping, 0, VL82C480_SRAM_SIZE, sram_read, sram_readw, sram_readl, sram_write, sram_writew,
                        sram_writel, NULL, MEM_MAPPING_INTERNAL, NULL);
        mem_mapping_disable(&vl82c480.sram_mapping);

        io_sethandler(0x0092, 0x0001, vl82c480_read, NULL, NULL, vl82c480_write, NULL, NULL, NULL);
        io_sethandler(0x00ec, 0x0004, vl82c480_read, NULL, NULL, vl82c480_write, NULL, NULL, NULL);
        return 0;
}
