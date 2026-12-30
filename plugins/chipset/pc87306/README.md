# National PC87306 Super I/O (C chipset plugin)

This plugin sets up the PC87306 (floppy controller, two serial ports, a
parallel port and two general purpose ports) of the Intel Advanced/EV, Intel
Advanced/ZP, Packard Bell PB570 and Itautec Infoway Multimidia in place of
MetaPC's built-in code (`src/models/pc87306.c`). MetaPC compiles it with
TinyCC (libtcc) when one of those machines starts; nothing has to be built by
hand. Edit `pc87306.c` and restart the machine to try a change. Set
`enabled = 0` in `plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `pc87306.c`. How chipset
plugins work is in `docs/c-plugins.md`. The rest of the chipset of these
boards, the Intel 430FX, is the plugin `i430fx`.

## Credits

A copy of `src/models/pc87306.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors;
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff pc87306`)
runs random port accesses on both and compares every value read and every
device change. `pc87306_init()` is `pc87306_start()`, which MetaPC calls each
time the machine starts or is reset.
