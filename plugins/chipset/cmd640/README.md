# CMD640B (C chipset plugin)

This plugin sets up the CMD640B, the PCI IDE controller of the Packard Bell
PB520R machine, in place of MetaPC's built-in code (`src/models/cmd640.c`). MetaPC
compiles it with TinyCC (libtcc) when a machine with this chip starts; nothing
has to be built by hand. Edit `cmd640.c` and restart the machine to try a change.
Set `enabled = 0` in `plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `cmd640.c`; how chipset plugins
work is in `docs/c-plugins.md`. The other chips of this board are the plugins
`i430lx`, `sio` and `i82091aa`. The drives themselves are MetaPC's
(`src/ide/ide.c`).

## Credits

A copy of `src/models/cmd640.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff cmd640`) runs
random PCI configuration space accesses on both, and compares every value read
and each time the IDE channels are turned on and off. `cmd640b_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts or
is reset. The PCI card the chip is comes from the C code (`chipset_pci_card`).
