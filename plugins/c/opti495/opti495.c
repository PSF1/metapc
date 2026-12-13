/*
  opti495.c - OPTi 82C495 system controller, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/models/opti495.c, the chipset of the AMI 386DX and MR 386DX
  machines: it behaves the same, register for register (tests/chipset
  checks the two against each other). It is the smallest chipset plugin and
  the example to start from for others.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is programmed through two ports: 22h takes the number of a
  configuration register, 24h reads or writes that register. Registers
  20h-2Ch hold what is written to them (the others read FFh and ignore
  writes). Two of them do something in the emulator:

    21h  bit 4: the external (board) cache on or off
    22h  bit 7: where F0000h-FFFFFh is read from and written to: set (the
         state after reset), reads from the BIOS ROM and writes into the
         RAM below it; clear, reads from that RAM (the BIOS copied there:
         shadow RAM) and ignores writes

  The rest (wait states, DRAM banks, the other shadow areas, non-cacheable
  blocks) is stored and read back but does not change the emulation, as in
  the C code. See the end of src/models/opti495.c for what each register
  means on the real chip.

  As in the C code, the registers keep their values when the machine is
  reset, except register 22h, which goes back to 80h.
*/
#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"

static uint8_t optiregs[0x10];
static int optireg;

static void opti495_write(uint16_t addr, uint8_t val, void *p) {
        switch (addr) {
        case 0x22:
                optireg = val;
                break;
        case 0x24:
                if (optireg >= 0x20 && optireg <= 0x2C) {
                        optiregs[optireg - 0x20] = val;
                        if (optireg == 0x21) {
                                cpu_cache_ext_enabled = val & 0x10;
                                cpu_update_waitstates();
                        }
                        if (optireg == 0x22) {
                                if (!(val & 0x80))
                                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_INTERNAL | MEM_WRITE_DISABLED);
                                else
                                        mem_set_mem_state(0xf0000, 0x10000, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                        }
                }
                break;
        }
}

static uint8_t opti495_read(uint16_t addr, void *p) {
        switch (addr) {
        case 0x24:
                if (optireg >= 0x20 && optireg <= 0x2C)
                        return optiregs[optireg - 0x20];
                break;
        }
        return 0xFF;
}

/*Plugin: opti495_init() of the C code. MetaPC calls it each time a machine
  with the chipset starts or is reset.*/
int metapc_chipset_start(const char *name) {
        io_sethandler(0x0022, 0x0001, opti495_read, NULL, NULL, opti495_write, NULL, NULL, NULL);
        io_sethandler(0x0024, 0x0001, opti495_read, NULL, NULL, opti495_write, NULL, NULL, NULL);
        optiregs[0x22 - 0x20] = 0x80;
        return 0;
}
