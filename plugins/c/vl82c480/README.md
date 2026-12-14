# VLSI VL82C480 (C chipset plugin)

This plugin sets up the VL82C480 chipset of the IBM PS/1 model 2133 in
place of MetaPC's built-in code (`src/models/vl82c480.c`). MetaPC compiles
it with TinyCC (libtcc) when a machine with this chipset starts; nothing has
to be built by hand. Edit `vl82c480.c` and restart the machine to try a
change. Set `enabled = 0` in `plugin.ini` to go back to the built-in code.

What the chipset does is described at the top of `vl82c480.c`; how chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/vl82c480.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
vl82c480`) runs random port accesses on both and compares every value read
every memory state set, the A20 gate and the CPU resets. The shadow
registers set their four blocks through one function (`shadow_64k()`) in
place of four copies of the same lines. `vl82c480_init()` is `metapc_chipset_start()`,
which MetaPC calls each time the machine starts or is reset.
