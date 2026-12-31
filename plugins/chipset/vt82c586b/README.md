# VIA VT82C586B (C chipset plugin)

This plugin sets up the VT82C586B south bridge of the FIC VA-503+ machine in
place of MetaPC's built-in code (`src/models/vt82c586b.c`): the PCI interrupt
routing, the IDE controller with its bus master, and the power management.
MetaPC compiles it with TinyCC (libtcc) when a machine with this chip starts;
nothing has to be built by hand. Edit `vt82c586b.c` and restart the machine to
try a change. Set `enabled = 0` in `plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `vt82c586b.c`; how chipset
plugins work is in `docs/c-plugins.md`. The north bridge of this board is the
plugin `mvp3`, and its Super I/O chip `w83877` or `fdc37c669`.

## Credits

A copy of `src/models/vt82c586b.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff vt82c586b`)
runs random PCI configuration space and port accesses and IDE transfers through
the bus master on both, and compares every value read, the RAM, and everything
the chip does to the rest of the PC. `vt82c586b_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts or
is reset. The PCI card the chip is comes from the C code (`chipset_pci_card`),
which also sets the slots' interrupts. The transfers of the bus master are done
by MetaPC's `sff_bus_master_*()` (`src/ide/ide_sff8038i.c`), on the state the
plugin keeps.
