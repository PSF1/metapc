# Dell System 200 (C chipset plugin)

This plugin runs the chipset registers of the Dell System 200 in place of
MetaPC's built-in code (`src/models/dells200.c`). MetaPC compiles it with
TinyCC (libtcc) when a machine with them starts; nothing has to be built by
hand. Edit `dells200.c` and restart the machine to try a change. Set
`enabled = 0` in `plugin.ini` to go back to the built-in code.

The registers are described at the top of `dells200.c`; how chipset plugins
work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/dells200.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `test-chipset diff dells200` (`tests/chipset`) runs
random programs of port accesses on both and compares every value read,
every change to the RAM's mappings and the A20 gate.
`dells200_chipset_init()` is `metapc_chipset_start()`, which MetaPC calls each
time the machine starts or is reset.
