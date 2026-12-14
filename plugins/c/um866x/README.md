# UMC UM8669F, UM8881F and UM8886F (C chipset plugin)

This plugin sets up UMC chips in place of MetaPC's built-in code:

| Chipset | What it is | Machine | Built-in code |
|---|---|---|---|
| `um8669f` | UM8669F Super I/O | Award 430VX PCI | `src/models/um8669f.c` |
| `um8881f` | UM8881F host to PCI bridge and UM8886F PCI to ISA bridge | none yet | `src/models/um8881f.c` |

MetaPC compiles it with TinyCC (libtcc) when a machine with one of these
chips starts; nothing has to be built by hand. Edit the `.c` files and
restart the machine to try a change. Set `enabled = 0` in `plugin.ini` to go
back to the built-in code.

`um866x.c` has `metapc_chipset_start()`, which MetaPC calls with the name of
the chip; each chip is in a file of its own, with what it does described at
the top. How chipset plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/um8669f.c` and `um8881f.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chips do: `tests/chipset` (`test-chipset diff um8669f`
and `um8881f`) runs random port and PCI configuration accesses on both and
compares every value read and every device and cache change. Each chip's
`*_init()` is its `*_start()`, which MetaPC calls each time the machine
starts or is reset. The commented-out shadow RAM code of `um8881f.c` is
left out.
