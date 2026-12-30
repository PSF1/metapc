# Winbond W83977TF Super I/O (C chipset plugin)

This plugin sets up the W83977TF (floppy controller, two serial ports and a
parallel port, as Plug and Play logical devices) of the Gigabyte GA-686BX
in place of MetaPC's built-in code (`src/models/w83977tf.c`). MetaPC compiles it
with TinyCC (libtcc) when the machine starts; nothing has to be built by hand.
Edit `w83977tf.c` and restart the machine to try a change. Set `enabled = 0` in
`plugin.ini` to go back to the built-in code.

What the chip does is described at the top of `w83977tf.c`. How chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/w83977tf.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors;
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff w83977tf`)
runs random port accesses on both and compares every value read and every
device change. `w83977tf_init()` is `w83977tf_start()`, which MetaPC calls each
time the machine starts or is reset.
