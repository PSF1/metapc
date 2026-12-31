/*
  dells200.c - the chipset registers of the Dell System 200, a C chipset
  plugin for MetaPC (see README.md).

  A copy of src/models/dells200.c: it behaves the same, access for access
  (tests/chipset checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  The registers

  Three ports, which read back what was written:
    A4h  bit 6 the A20 gate (with the keyboard controller's: either turns it
         on)
    A5h  bit 0 leaves only the first 256 KB of the RAM: the rest of the low
         RAM and the RAM above 1 MB are not there. Clear: 640 KB, and the RAM
         above 1 MB
    ABh  does nothing else
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"

static uint8_t regs[3]; /*A4h, A5h, ABh*/

static uint8_t dells200_in(uint16_t addr, void *priv) {
        switch (addr) {
        case 0xa4:
                return regs[0];
        case 0xa5:
                return regs[1];
        default:
                return regs[2];
        }
}

static void dells200_out(uint16_t addr, uint8_t val, void *priv) {
        switch (addr) {
        case 0xa4:
                regs[0] = val;
                mem_a20_alt = val & 0x40;
                mem_a20_recalc();
                break;
        case 0xa5:
                regs[1] = val;
                if (val & 1) {
                        mem_mapping_set_addr(&ram_low_mapping, 0, 0x40000);
                        mem_mapping_disable(&ram_high_mapping);
                } else {
                        mem_mapping_set_addr(&ram_low_mapping, 0, 0xa0000);
                        mem_mapping_enable(&ram_high_mapping);
                }
                break;
        case 0xab:
                regs[2] = val;
                break;
        }
}

/*dells200_chipset_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        memset(regs, 0, sizeof(regs));

        io_sethandler(0x00a4, 0x0002, dells200_in, NULL, NULL, dells200_out, NULL, NULL, NULL);
        io_sethandler(0x00ab, 0x0001, dells200_in, NULL, NULL, dells200_out, NULL, NULL, NULL);
        return 0;
}
