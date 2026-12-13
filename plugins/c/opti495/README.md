# OPTi 82C495 system controller (C chipset plugin)

This plugin sets up the OPTi 82C495 chipset of the AMI 386DX and MR 386DX
machines in place of MetaPC's built-in code (`src/models/opti495.c`).
MetaPC compiles it with TinyCC (libtcc) when a machine with this chipset
starts; nothing has to be built by hand. Edit `opti495.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

It is the smallest chipset plugin: start from it to write another one. What
the chipset does is described at the top of `opti495.c`; how chipset plugins
work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/opti495.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
opti495`) runs random port accesses on both and compares every value read,
memory state and cache change. `opti495_init()` is `metapc_chipset_start()`,
which MetaPC calls each time the machine starts or is reset.
