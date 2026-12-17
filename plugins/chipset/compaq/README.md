# Compaq Deskpro 386 memory remapping (C chipset plugin)

This plugin sets up the memory remapping of the Compaq Deskpro 386 in place
of MetaPC's built-in code (`src/models/compaq.c`). MetaPC compiles it with
TinyCC (libtcc) when a machine with it starts; nothing has to be built by
hand. Edit `compaq.c` and restart the machine to try a change. Set
`enabled = 0` in `plugin.ini` to go back to the built-in code.

What it does is described at the top of `compaq.c`; how chipset plugins work
is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/compaq.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `tests/chipset` (`test-chipset diff compaq`) runs
random byte, word and long reads and writes through the mapping on both and
compares every value read, every lookup noted, every RAM write and the RAM
at the end. `compaq_init()` is `metapc_chipset_start()`, which MetaPC calls
each time the machine starts or is reset. The memory handlers are
`static`: nothing else in MetaPC calls them.
