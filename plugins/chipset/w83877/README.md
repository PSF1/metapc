# Winbond W83877F and W83877TF Super I/O (C chipset plugin)

This plugin sets up the Super I/O (floppy controller, two serial ports and a
parallel port) of these machines in place of MetaPC's built-in code,
`src/models/w83877tf.c`:

| Chipset | Configuration ports | Machines |
|---|---|---|
| `w83877f` | 3F0h-3F1h | ASUS P/I-P55T2P4, ASUS P/I-P55TVP4 |
| `w83877tf` | 250h-252h | FIC VA-503+, unless its Super I/O is set to the FDC37C669 |

MetaPC compiles it with TinyCC (libtcc) when a machine with one of the chips
starts; nothing has to be built by hand. Edit `w83877.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chips do is described at the top of `w83877.c`. How chipset plugins
work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/w83877tf.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors;
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chips do: `tests/chipset` (`test-chipset diff w83877f` and
`w83877tf`) runs random port accesses on both and compares every value read
and every device change. `w83877f_init()` and `w83877tf_init()` are
`w83877_start()`, which MetaPC calls each time the machine starts or is reset.
