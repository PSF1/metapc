# SMSC FDC37C669 Super I/O (C chipset plugin)

This plugin sets up the FDC37C669 (floppy controller, two serial ports and a
parallel port) in place of MetaPC's built-in code,
`src/models/fdc37c669.c`:

| Chipset | Configuration port | Machine |
|---|---|---|
| `fdc37c669` | 3F0h | FIC VA-503+, with this chip chosen as its Super I/O |
| `fdc37c669_370` | 370h (SYSOPT tied high) | Tyan S1564D Tomcat IV |

MetaPC compiles it with TinyCC (libtcc) when a machine with the chip starts;
nothing has to be built by hand. Edit `fdc37c669.c` and restart the machine
to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chip does is described at the top of `fdc37c669.c`. How chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/fdc37c669.c`, a port of 86Box's
`src/sio/sio_fdc37c669.c` to PCem's devices.

Original code (86Box, https://86box.net/, GNU GPL version 2 or later):
Copyright 2016-2024 Miran Grca.

Port and MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff
fdc37c669` and `fdc37c669_370`) runs random port accesses on both and
compares every value read and every device change. `fdc37c669_init_at()` is
`fdc37c669_start()`, which MetaPC calls each time the machine starts or is
reset.
