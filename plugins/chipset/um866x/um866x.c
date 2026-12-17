/*
  um866x.c - UMC chips, a C chipset plugin for MetaPC (see README.md).

  One plugin for the two UMC parts MetaPC has:

    um8669f  the UM8669F Super I/O of the Award 430VX PCI board
             (um8669f.c)
    um8881f  the UM8881F host to PCI bridge and UM8886F PCI to ISA bridge
             (um8881f.c); no machine of MetaPC's has them yet

  Each file is a copy of MetaPC's C code for the chip (src/models), and
  behaves the same, register for register (tests/chipset checks them against
  each other). MetaPC calls metapc_chipset_start() with the name of the chip
  each time a machine with it starts or is reset.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include "ibm.h"

void um8669f_start(void);
void um8881f_start(void);

int metapc_chipset_start(const char *name) {
        if (!strcmp(name, "um8669f"))
                um8669f_start();
        else if (!strcmp(name, "um8881f"))
                um8881f_start();
        else
                return 1; /*not one of ours: MetaPC runs it on its C code*/
        return 0;
}
