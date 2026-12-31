# Intel 82378IB SIO (C chipset plugin)

This plugin sets up the System I/O chip, the PCI-to-ISA bridge of the Intel
Premiere/PCI and Packard Bell PB520R machines, in place of MetaPC's built-in
code (`src/models/sio.c`). MetaPC compiles it with TinyCC (libtcc) when a machine
with this chip starts; nothing has to be built by hand. Edit `sio.c` and restart
the machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chip does is described at the top of `sio.c`; how chipset plugins work
is in `docs/c-plugins.md`. The other chips of these boards are the plugins
`i430lx`, and `fdc37c665` (Premiere/PCI) or `i82091aa` (PB520R).

## Credits

A copy of `src/models/sio.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff sio`) runs
random PCI configuration space accesses and APM port accesses on both, and
compares every value read, the interrupt routing and the system management
interrupts asked for. `sio_init()` is `metapc_chipset_start()`, which MetaPC calls
each time the machine starts or is reset. The PCI card the chip is comes from
the C code (`chipset_pci_card`), which also sets the slots' interrupts. The four
PCI interrupts are routed by the same lines, with a table, in place of four copies.
