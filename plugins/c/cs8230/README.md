# Chips and Technologies CS8230 (C chipset plugin)

This plugin sets up the CS8230 chipset of the ECS 386/32 and Samsung
SPC-6000A machines in place of MetaPC's built-in code
(`src/models/cs8230.c`). MetaPC compiles it with TinyCC (libtcc) when a
machine with this chipset starts; nothing has to be built by hand. Edit
`cs8230.c` and restart the machine to try a change. Set `enabled = 0` in
`plugin.ini` to go back to the built-in code.

What the chipset does is described at the top of `cs8230.c`; how chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/cs8230.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
cs8230`) runs random port accesses on both, with several amounts of RAM,
and compares every value read, memory state, cache flush and where the RAM
above 640 KB is mapped. `cs8230_init()` is `metapc_chipset_start()`, which
MetaPC calls each time the machine starts or is reset.
