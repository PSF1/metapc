# Chips and Technologies NEAT (C chipset plugin)

This plugin sets up the NEAT chipset of the AMI 286 clone and DTK 386SX
clone machines in place of MetaPC's built-in code (`src/models/neat.c`).
MetaPC compiles it with TinyCC (libtcc) when a machine with this chipset
starts; nothing has to be built by hand. Edit `neat.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chipset does is described at the top of `neat.c`; how chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/neat.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
neat`) runs random port accesses on both and compares every value read.
`neat_init()` is `metapc_chipset_start()`, which MetaPC calls each time the
machine starts or is reset. `neat_readems()` and `neat_writeems()` of the C
code are left out: nothing calls them.
