/*
  acc2168.c - ACC 2168 system controller (Packard Bell PB410A), part of the
  acc C chipset plugin for MetaPC (see acc.c and README.md).

  A copy of src/models/acc2168.c.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chip is programmed through two ports: F2h takes the number of a
  configuration register, F3h reads or writes that register. Every register
  holds what is written to it and reads it back. One does something in the
  emulator:

    02h  bit 3: F0000h-FFFFFh is shadowed; bit 2: the same for
         E0000h-EFFFFh. Bits 5-4 say how a shadowed area is used: 00h
         read from the ROM side and write to RAM, 10h both from RAM, 20h
         both from the ROM side, 30h read from RAM and write to the ROM
         side. An area that is not shadowed is the ROM side.

  It also has port 92h: bit 1 is the A20 gate, bit 0 going from 0 to 1
  resets the CPU; bits 7-2 read as 1. Port 78h reads 0.

  As in the C code, every register goes back to 0 when the machine is reset.
  On the PB410A this chip shares ports F2h and F3h with the ACC 3221
  (acc3221.c): a read gives what both answer, ANDed.
*/
#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"
#include "x86.h"

static struct {
        int reg_idx;
        uint8_t regs[256];
        uint8_t port_62;
} acc2168;

static void acc2168_shadow_recalc() {
        if (acc2168.regs[0x02] & 8) {
                switch (acc2168.regs[0x02] & 0x30) {
                case 0x00:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                        break;
                case 0x10:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                        break;
                case 0x20:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                case 0x30:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                }
        } else
                mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);

        if (acc2168.regs[0x02] & 4) {
                switch (acc2168.regs[0x02] & 0x30) {
                case 0x00:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                        break;
                case 0x10:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                        break;
                case 0x20:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                case 0x30:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                }
        } else
                mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
}

static void acc2168_write(uint16_t addr, uint8_t val, void *p) {
        if (!(addr & 1))
                acc2168.reg_idx = val;
        else {
                acc2168.regs[acc2168.reg_idx] = val;

                switch (acc2168.reg_idx) {
                case 0x02:
                        acc2168_shadow_recalc();
                        break;
                }
        }
}

static uint8_t acc2168_read(uint16_t addr, void *p) {
        if (!(addr & 1))
                return acc2168.reg_idx;

        return acc2168.regs[acc2168.reg_idx];
}

static uint8_t port78_read(uint16_t addr, void *p) { return 0; }

static uint8_t port92_read(uint16_t addr, void *p) { return acc2168.port_62 | 0xfc; }

static void port92_write(uint16_t addr, uint8_t val, void *p) {
        if ((mem_a20_alt ^ val) & 2) {
                mem_a20_alt = val & 2;
                mem_a20_recalc();
        }
        if ((~acc2168.port_62 & val) & 1) {
                softresetx86();
                cpu_set_edx();
        }
        acc2168.port_62 = val | 0xfC;
}

/*acc2168_init() of the C code.*/
void acc2168_start(void) {
        memset(&acc2168, 0, sizeof(acc2168));
        io_sethandler(0x00f2, 0x0002, acc2168_read, NULL, NULL, acc2168_write, NULL, NULL, NULL);
        io_sethandler(0x0078, 0x0001, port78_read, NULL, NULL, NULL, NULL, NULL, NULL);
        io_sethandler(0x0092, 0x0001, port92_read, NULL, NULL, port92_write, NULL, NULL, NULL);
}
