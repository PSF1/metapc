/*
  acc2036.c - ACC 2036 system controller (Packard Bell Legend 300SX), part of
  the acc C chipset plugin for MetaPC (see acc.c and README.md).

  A copy of src/models/acc2036.c.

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
  holds what is written to it; registers BCh-FFh read FFh. Three of them do
  something in the emulator:

    22h  bits 1-0: how the shadowed areas of register 2Ch are read and
         written: 0 both from the ROM side (external), 1 read from RAM and
         write to the ROM side, 2 read from the ROM side and write to RAM,
         3 both from RAM
    2Ch  bit 3: F0000h-FFFFFh is shadowed as register 22h says (clear: the
         ROM side); bit 2: the same for E0000h-EFFFFh
    23h  bit 4: the RAM above 640 KB moves to the top of memory: 256 KB if
         either area of register 2Ch is shadowed, 384 KB if none is

  Writing register 23h first takes out a remapping done before. As in the C
  code, every register goes back to 0 when the machine is reset.
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"

static struct {
        int reg_idx;
        uint8_t regs[256];
} acc2036;

static void acc2036_shadow_recalc() {
        if (acc2036.regs[0x2c] & 8) {
                switch (acc2036.regs[0x22] & 3) {
                case 0:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                case 1:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                case 2:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                        break;
                case 3:
                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                        break;
                }
        } else
                mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);

        if (acc2036.regs[0x2c] & 4) {
                switch (acc2036.regs[0x22] & 3) {
                case 0:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                case 1:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                        break;
                case 2:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                        break;
                case 3:
                        mem_set_mem_state(0xe0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                        break;
                }
        } else
                mem_set_mem_state(0xe0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
}

static void acc2036_write(uint16_t addr, uint8_t val, void *p) {
        if (!(addr & 1))
                acc2036.reg_idx = val;
        else {
                acc2036.regs[acc2036.reg_idx] = val;

                switch (acc2036.reg_idx) {
                case 0x22:
                case 0x2c:
                        acc2036_shadow_recalc();
                        break;

                case 0x23:
                        mem_mapping_disable(&ram_remapped_mapping);
                        if (val & 0x10) {
                                if (acc2036.regs[0x2c] & 0xc)
                                        mem_remap_top_256k();
                                else
                                        mem_remap_top_384k();
                        }
                        break;
                }
        }
}

static uint8_t acc2036_read(uint16_t addr, void *p) {
        if (!(addr & 1))
                return acc2036.reg_idx;

        if (acc2036.reg_idx >= 0xbc)
                return 0xff;

        return acc2036.regs[acc2036.reg_idx];
}

/*acc2036_init() of the C code.*/
void acc2036_start(void) {
        memset(&acc2036, 0, sizeof(acc2036));
        io_sethandler(0x00f2, 0x0002, acc2036_read, NULL, NULL, acc2036_write, NULL, NULL, NULL);
}
