# SiS 496/497 (C chipset plugin)

This plugin runs the SiS 496/497 chipset of the "Award SiS 496/497" 486
board in place of MetaPC's built-in code (`src/devices/sis496.c`). MetaPC
compiles it with TinyCC (libtcc) when a machine with it starts; nothing has to
be built by hand. Edit `sis496.c` and restart the machine to try a change. Set
`enabled = 0` in `plugin.ini` to go back to the built-in code.

The registers are described at the top of `sis496.c`; how chipset plugins
work is in `docs/c-plugins.md`.

## Credits

A copy of `src/devices/sis496.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `test-chipset diff sis496` (`tests/chipset`) runs
random PCI configuration space accesses on both and compares every value
read, every memory state and every PCI interrupt set. `sis496_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts or
is reset. The registers are a variable of the plugin in place of memory it
allocates, and C0h-C3h share the lines that set a PCI interrupt.
