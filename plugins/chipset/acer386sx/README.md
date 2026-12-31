# Acer 386SX (C chipset plugin)

This plugin runs the chipset of the Acer 386SX25/N, and the board's ports
that turn its serial, parallel and video parts on and off, in place of
MetaPC's built-in code (`src/models/acer386sx.c`). MetaPC compiles it with
TinyCC (libtcc) when a machine with it starts; nothing has to be built by
hand. Edit `acer386sx.c` and restart the machine to try a change. Set
`enabled = 0` in `plugin.ini` to go back to the built-in code.

The registers are described at the top of `acer386sx.c`; how chipset plugins
work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/acer386sx.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `test-chipset diff acer386sx` (`tests/chipset`) runs
random programs of port accesses on both, half of them with a Cyrix CPU, and
compares every value read, every memory state set and every device turned on
or off. `acer386sx_init()` is `metapc_chipset_start()`, which MetaPC calls
each time the machine starts or is reset. The shadow RAM of registers 0Ah and
0Bh is set by one function in place of a `case` for each value.

The video chip on the board (an Oak OTI-067) stays in MetaPC: the plugin turns
it on and off with `acer386sx_video_enable()`.
