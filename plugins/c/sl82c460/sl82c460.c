/*
  sl82c460.c - Symphony Labs SL82C460 (Haydn II) chipset, a C chipset plugin
  for MetaPC (see README.md).

  A copy of src/models/sl82c460.c, the chipset of the Elonex PC-425X
  machine: it behaves the same, register for register (tests/chipset checks
  the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is programmed through two ports: A8h takes the number of a
  configuration register, A9h reads or writes that register. Port A8h reads
  back the number last written to it. All 256 registers hold what is written
  to them and read it back; they are all cleared when the machine starts.

  Three of them say where the memory from C0000h is read and written from,
  two bits per block (bit 0 of the pair: writes go to the RAM; bit 1: reads
  come from the RAM; clear, they go to the ROM or the card on the bus):

    18h  C0000h, C4000h, C8000h, CC000h (16 KB each), bits 1-0 to 7-6
    19h  D0000h, D4000h, D8000h, DC000h (16 KB each), bits 1-0 to 7-6
    1Bh  bits 5-4: E0000h-EFFFFh; bits 3-2: F0000h-FFFFFh

  A write to any of the three sets all ten blocks again.
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"

static struct {
        int reg_idx;
        uint8_t regs[256];
} sl82c460;

static void sl82c460_shadow_set(uint32_t base, uint32_t size, int state) {
        switch (state) {
        case 0:
                mem_set_mem_state(base, size, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 1:
                mem_set_mem_state(base, size, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                break;
        case 2:
                mem_set_mem_state(base, size, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 3:
                mem_set_mem_state(base, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                break;
        }
}

static void sl82c460_shadow_recalc(void) {
        sl82c460_shadow_set(0xc0000, 0x4000, sl82c460.regs[0x18] & 3);
        sl82c460_shadow_set(0xc4000, 0x4000, (sl82c460.regs[0x18] >> 2) & 3);
        sl82c460_shadow_set(0xc8000, 0x4000, (sl82c460.regs[0x18] >> 4) & 3);
        sl82c460_shadow_set(0xcc000, 0x4000, (sl82c460.regs[0x18] >> 6) & 3);
        sl82c460_shadow_set(0xd0000, 0x4000, sl82c460.regs[0x19] & 3);
        sl82c460_shadow_set(0xd4000, 0x4000, (sl82c460.regs[0x19] >> 2) & 3);
        sl82c460_shadow_set(0xd8000, 0x4000, (sl82c460.regs[0x19] >> 4) & 3);
        sl82c460_shadow_set(0xdc000, 0x4000, (sl82c460.regs[0x19] >> 6) & 3);
        sl82c460_shadow_set(0xe0000, 0x10000, (sl82c460.regs[0x1b] >> 4) & 3);
        sl82c460_shadow_set(0xf0000, 0x10000, (sl82c460.regs[0x1b] >> 2) & 3);
}

static void sl82c460_write(uint16_t addr, uint8_t val, void *p) {
        if (!(addr & 1))
                sl82c460.reg_idx = val;
        else {
                sl82c460.regs[sl82c460.reg_idx] = val;

                switch (sl82c460.reg_idx) {
                case 0x18:
                case 0x19:
                case 0x1b:
                        sl82c460_shadow_recalc();
                        break;
                }
        }
}

static uint8_t sl82c460_read(uint16_t addr, void *p) {
        if (!(addr & 1))
                return sl82c460.reg_idx;

        return sl82c460.regs[sl82c460.reg_idx];
}

/*sl82c460_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        memset(&sl82c460, 0, sizeof(sl82c460));
        io_sethandler(0x00a8, 0x0002, sl82c460_read, NULL, NULL, sl82c460_write, NULL, NULL, NULL);
        return 0;
}
