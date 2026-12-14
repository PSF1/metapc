# ACC Micro 2036, 2168 and 3221 (C chipset plugin)

This plugin sets up the ACC Micro chipsets of two Packard Bell machines in
place of MetaPC's built-in code:

| Chipset | What it is | Machine | Built-in code |
|---|---|---|---|
| `acc2036` | ACC 2036 system controller | Packard Bell Legend 300SX | `src/models/acc2036.c` |
| `acc2168` | ACC 2168 system controller | Packard Bell PB410A | `src/models/acc2168.c` |
| `acc3221` | ACC 3221 Super I/O | Packard Bell PB410A | `src/models/acc3221.c` |

MetaPC compiles it with TinyCC (libtcc) when a machine with one of these
chips starts; nothing has to be built by hand. Edit the `.c` files and
restart the machine to try a change. Set `enabled = 0` in `plugin.ini` to go
back to the built-in code.

`acc.c` has `metapc_chipset_start()`, which MetaPC calls with the name of the
chip; each chip is in a file of its own, with what it does described at the
top. How chipset plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/acc2036.c`, `acc2168.c` and `acc3221.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipsets do: `tests/chipset` (`test-chipset diff
acc2036`, `acc2168`, `acc3221`, and `pb410a` for the last two together)
runs random port accesses on both and compares every value read, memory
state, A20 and CPU reset, memory remapping and device change. Each chip's
`*_init()` is its `*_start()`, which MetaPC calls each time the machine
starts or is reset.
