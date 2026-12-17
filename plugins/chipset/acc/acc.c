/*
  acc.c - ACC Micro chipsets, a C chipset plugin for MetaPC (see README.md).

  One plugin for the three ACC Micro chips MetaPC has:

    acc2036  the ACC 2036 system controller of the Packard Bell Legend
             300SX (acc2036.c)
    acc2168  the ACC 2168 system controller of the Packard Bell PB410A
             (acc2168.c)
    acc3221  the ACC 3221 Super I/O of the PB410A (acc3221.c)

  Each file is a copy of MetaPC's C code for the chip (src/models), and
  behaves the same, register for register (tests/chipset checks them against
  each other). MetaPC calls metapc_chipset_start() with the name of the chip
  each time a machine with it starts or is reset; the PB410A starts acc2168
  and then acc3221.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include "ibm.h"

void acc2036_start(void);
void acc2168_start(void);
void acc3221_start(void);

int metapc_chipset_start(const char *name) {
        if (!strcmp(name, "acc2036"))
                acc2036_start();
        else if (!strcmp(name, "acc2168"))
                acc2168_start();
        else if (!strcmp(name, "acc3221"))
                acc3221_start();
        else
                return 1; /*not one of ours: MetaPC runs it on its C code*/
        return 0;
}
