# VIA Apollo MVP3 (C chipset plugin)

This plugin sets up the Apollo MVP3 chipset of the FIC VA-503+ machine in place of
MetaPC's built-in code (`src/models/mvp3.c`). MetaPC compiles it with TinyCC (libtcc) when a machine with this
chipset starts; nothing has to be built by hand. Edit `mvp3.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chipset does is described at the top of `mvp3.c`; how chipset
plugins work is in `docs/c-plugins.md`. The Super I/O chip of this board is the
plugin `w83877`, or `fdc37c669` if the machine is set to that chip.

## Credits

A copy of `src/models/mvp3.c`, from PCem, with MetaPC's AGP.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
mvp3`) runs random PCI configuration space accesses to the host bridge and
the PCI-to-AGP bridge, and System Management Mode entries and exits, on both
and compares every value read, every memory state set, and what the AGP bus,
the aperture and its table are set to. `mvp3_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts or
is reset. The shadow RAM registers 61h and 62h set their four areas through
one function (`mvp3_shadow()`) in place of eight copies of the same lines.
