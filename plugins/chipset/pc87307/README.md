# National PC87307 Super I/O (C chipset plugin)

This plugin sets up the PC87307 (floppy controller, two serial ports and a
parallel port, as Plug and Play logical devices) of the Intel VS440FX in
place of MetaPC's built-in code (`src/models/pc87307.c`). MetaPC compiles it
with TinyCC (libtcc) when the machine starts; nothing has to be built by hand.
Edit `pc87307.c` and restart the machine to try a change. Set `enabled = 0` in
`plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `pc87307.c`. How chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/pc87307.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors;
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff pc87307`)
runs random port accesses on both and compares every value read and every
device change. `pc87307_init()` is `pc87307_start()`, which MetaPC calls each
time the machine starts or is reset.
