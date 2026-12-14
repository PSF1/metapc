/*
  ali1429.c - ALi M1429 chipset, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/ali1429.c, the chipset of the AMI 486 clone and AMI
  WinBIOS 486 machines: it behaves the same, register for register
  (tests/chipset checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is programmed through two ports: 22h takes the number of a
  configuration register, 23h reads or writes that register. All 256
  registers hold what is written to them; with a Cyrix CPU, registers 20h
  and C0h-FFh read FFh, as the CPU's own configuration registers sit on the
  same ports. Two of them do something in the emulator:

    13h  one bit per 32 KB block from C0000h (bit 0) to F8000h (bit 7): the
         block is shadowed as register 14h says (clear: the ROM side)
    14h  bits 1-0: how the shadowed blocks are read and written: 0 both
         from the ROM side (external), 1 read from RAM and write to the ROM
         side, 2 read from the ROM side and write to RAM, 3 both from RAM

  Every reset of the PC (not only the ones that start the machine again)
  sets all the registers to FFh, without changing the memory states; the
  register number written to port 22h is kept, as in the C code.
*/
#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"

static int ali1429_index;
static uint8_t ali1429_regs[256];

static void ali1429_recalc(void) {
        int c;

        for (c = 0; c < 8; c++) {
                uint32_t base = 0xc0000 + (c << 15);
                if (ali1429_regs[0x13] & (1 << c)) {
                        switch (ali1429_regs[0x14] & 3) {
                        case 0:
                                mem_set_mem_state(base, 0x8000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                                break;
                        case 1:
                                mem_set_mem_state(base, 0x8000, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                                break;
                        case 2:
                                mem_set_mem_state(base, 0x8000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                                break;
                        case 3:
                                mem_set_mem_state(base, 0x8000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                                break;
                        }
                } else
                        mem_set_mem_state(base, 0x8000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        }

        flushmmucache();
}

static void ali1429_write(uint16_t port, uint8_t val, void *priv) {
        if (!(port & 1))
                ali1429_index = val;
        else {
                ali1429_regs[ali1429_index] = val;
                switch (ali1429_index) {
                case 0x13:
                case 0x14:
                        ali1429_recalc();
                        break;
                }
        }
}

static uint8_t ali1429_read(uint16_t port, void *priv) {
        if (!(port & 1))
                return ali1429_index;
        if ((ali1429_index >= 0xc0 || ali1429_index == 0x20) && cpu_iscyrix)
                return 0xff; /*Don't conflict with Cyrix config registers*/
        return ali1429_regs[ali1429_index];
}

/*ali1429_reset() of the C code: MetaPC calls it on every reset of the PC.*/
void metapc_chipset_reset(const char *name) { memset(ali1429_regs, 0xff, 256); }

/*ali1429_init() of the C code. The C code leaves the registers to the
  ali1429_reset() that comes right after; the start sets them as well, so
  that the chipset is in its state after a reset on its own.*/
int metapc_chipset_start(const char *name) {
        memset(ali1429_regs, 0xff, 256);
        io_sethandler(0x0022, 0x0002, ali1429_read, NULL, NULL, ali1429_write, NULL, NULL, NULL);
        return 0;
}
