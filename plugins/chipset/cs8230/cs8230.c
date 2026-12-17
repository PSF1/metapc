/*
  cs8230.c - Chips and Technologies CS8230 chipset, a C chipset plugin for
  MetaPC (see README.md).

  A copy of src/models/cs8230.c, the chipset of the ECS 386/32 and Samsung
  SPC-6000A machines: it behaves the same, register for register
  (tests/chipset checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The CS8230 CHIPSet is six chips: the 82C301 bus controller, the 82C302
  page/interleave memory controller, the 82A303 high and 82A304 low address
  buffers, the 82B305 data buffer and the 82A306 control buffer. It is
  programmed through two ports: 22h takes the number of a configuration
  register, 23h reads or writes that register. Port 22h reads FFh.

  Every register holds what is written to it, but only these read back
  (the rest read FFh):

    04h  82C301 ID/version: bits 4-2 of what was written
    08h  82C302 ID/version: bits 4-0 of what was written
    05h-06h  82C301 registers
    09h-13h, 28h-2Ah  82C302 registers

  Seven of them say where the memory is read and written from, in 16 KB
  blocks:

    0Ah-0Dh  one bit per block from 40000h (0Ah bit 0) to BC000h (0Dh
             bit 7): set, the block is on the I/O channel (the ROM side);
             clear, it is the system board's RAM
    0Eh-0Fh  one bit per block from C0000h (0Eh bit 0) to FC000h (0Fh
             bit 7): set, the block is on the I/O channel; clear, register
             09h says
    09h      RAM or ROM in the boot area, for each 64 KB from C0000h: bits
             3 (C0000h), 2 (D0000h), 1 (E0000h) and 0 (F0000h) set read
             it from the ROM side, clear from RAM; bits 7, 6, 5 and 4 the
             same for writes

  Writing any of 09h-0Fh sets all 48 blocks again.

  The machine starts with all the registers at 0 (without setting any
  block). With more than 768 KB of RAM, the RAM from A0000h up (the 384 KB
  under 1 MB, or what there is of it above 640 KB) is made available at
  A0000h, so that the blocks the registers put on the system board have RAM
  behind them.
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"

static struct {
        int idx;
        uint8_t regs[256];
} cs8230;

static void shadow_control(uint32_t addr, uint32_t size, int state) {
        switch (state) {
        case 0x00:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                break;
        case 0x01:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                break;
        case 0x10:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 0x11:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                break;
        }
        flushmmucache_nopc();
}

static void rethink_shadow_mappings(void) {
        int c;

        for (c = 0; c < 4 * 8; c++) /*Addresses 40000-bffff in 16k blocks*/
        {
                if (cs8230.regs[0xa + (c >> 3)] & (1 << (c & 7)))
                        mem_set_mem_state(0x40000 + c * 0x4000, 0x4000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL); /*IO channel*/
                else
                        mem_set_mem_state(0x40000 + c * 0x4000, 0x4000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL); /*System board*/
        }
        for (c = 0; c < 2 * 8; c++) /*Addresses c0000-fffff in 16k blocks. System board ROM can be mapped here*/
        {
                if (cs8230.regs[0xe + (c >> 3)] & (1 << (c & 7)))
                        mem_set_mem_state(0xc0000 + c * 0x4000, 0x4000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL); /*IO channel*/
                else
                        shadow_control(0xc0000 + c * 0x4000, 0x4000, (cs8230.regs[9] >> (3 - (c >> 2))) & 0x11);
        }
}

static uint8_t cs8230_read(uint16_t port, void *p) {
        uint8_t ret = 0xff;

        if (port & 1) {
                switch (cs8230.idx) {
                case 0x04: /*82C301 ID/version*/
                        ret = cs8230.regs[cs8230.idx] & ~0xe3;
                        break;

                case 0x08: /*82C302 ID/Version*/
                        ret = cs8230.regs[cs8230.idx] & ~0xe0;
                        break;

                case 0x05:
                case 0x06: /*82C301 registers*/
                case 0x09:
                case 0x0a:
                case 0x0b:
                case 0x0c: /*82C302 registers*/
                case 0x0d:
                case 0x0e:
                case 0x0f:
                case 0x10:
                case 0x11:
                case 0x12:
                case 0x13:
                case 0x28:
                case 0x29:
                case 0x2a:
                        ret = cs8230.regs[cs8230.idx];
                        break;
                }
        }

        return ret;
}

static void cs8230_write(uint16_t port, uint8_t val, void *p) {
        if (!(port & 1))
                cs8230.idx = val;
        else {
                cs8230.regs[cs8230.idx] = val;
                switch (cs8230.idx) {
                case 0x09: /*RAM/ROM Configuration in boot area*/
                case 0x0a:
                case 0x0b:
                case 0x0c:
                case 0x0d:
                case 0x0e:
                case 0x0f: /*Address maps*/
                        rethink_shadow_mappings();
                        break;
                }
        }
}

/*cs8230_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        memset(&cs8230, 0, sizeof(cs8230));

        io_sethandler(0x0022, 0x0002, cs8230_read, NULL, NULL, cs8230_write, NULL, NULL, NULL);
        if (mem_size > 768) {
                mem_mapping_set_addr(&ram_mid_mapping, 0xa0000, mem_size > 1024 ? 0x60000 : 0x20000 + (mem_size - 768) * 1024);
                mem_mapping_set_exec(&ram_mid_mapping, ram + 0xa0000);
        }
        return 0;
}
