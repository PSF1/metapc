# Headland HT18 chipset (C chipset plugin)

This plugin runs the Headland HT18 in place of MetaPC's built-in code
(`src/models/headland.c`). MetaPC compiles it with TinyCC (libtcc) when a machine
with it starts; nothing has to be built by hand. Edit `headland.c` and restart
the machine to try a change. Set `enabled = 0` in `plugin.ini` to go back
to the built-in code.

The registers are described at the top of `headland.c`; how chipset plugins work
is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/headland.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `test-chipset diff headland` (`tests/chipset`) run random programs of
port accesses mixed with byte, word and long reads and writes through the
memory mappings the chipset has on, on both, and compare every value read,
every memory state and mapping change and the RAM at the end.
`headland_init()` is `metapc_chipset_start()`, which MetaPC calls each time the machine
starts or is reset. The functions are `static`: nothing else in MetaPC
calls them.
