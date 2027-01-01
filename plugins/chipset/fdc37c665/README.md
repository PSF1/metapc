# SMSC FDC37C665 Super I/O (C chipset plugin)

This plugin sets up the FDC37C665 (floppy controller, two serial ports and a parallel port) of the
Intel Premiere/PCI and NexCom PEAK 6020 in place of MetaPC's built-in code (`src/floppy/fdc37c665.c`).
MetaPC compiles it with TinyCC (libtcc) when the machine starts; nothing has to
be built by hand. Edit `fdc37c665.c` and restart the machine to try a change.
Set `enabled = 0` in `plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `fdc37c665.c`. How chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/floppy/fdc37c665.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors;
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff fdc37c665`)
runs random port accesses on both and compares every value read and every
device change. `fdc37c665_init()` is `fdc37c665_start()`, which MetaPC calls each
time the machine starts or is reset.
