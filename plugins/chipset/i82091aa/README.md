# Intel 82091AA Super I/O (C chipset plugin)

This plugin sets up the 82091AA, the Advanced Integrated Peripheral (floppy
controller, two serial ports and a parallel port), of the Packard Bell PB520R
in place of MetaPC's built-in code (`src/models/82091aa.c`). MetaPC compiles it
with TinyCC (libtcc) when the machine starts; nothing has to be built by hand.
Edit `i82091aa.c` and restart the machine to try a change. Set `enabled = 0` in
`plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `i82091aa.c`. How chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/82091aa.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors;
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff i82091aa`)
runs random port accesses on both and compares every value read and every
device change. `aip_82091aa_init()` is `aip_82091aa_start()`, which MetaPC
calls each time the machine starts or is reset.
