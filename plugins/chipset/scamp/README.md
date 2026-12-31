# VLSI SCAMP (C chipset plugin)

This plugin runs the VLSI SCAMP (VL82C311) chipset of the Commodore SL386SX-25
and the Samsung SPC-6033P in place of MetaPC's built-in code
(`src/models/scamp.c`). MetaPC compiles it with TinyCC (libtcc) when a machine
with it starts; nothing has to be built by hand. Edit `scamp.c` and restart
the machine to try a change. Set `enabled = 0` in `plugin.ini` to go back
to the built-in code.

The registers, and how the DRAMs are addressed, are described at the top of
`scamp.c`; how chipset plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/scamp.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `test-chipset diff scamp` (`tests/chipset`) runs
random programs of port accesses, on each amount of RAM the DRAMs make, mixed
with byte, word and long reads and writes through the memory mappings the
chipset has on, on both, and compares every value read, every memory state
and mapping change and the RAM at the end. `scamp_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts or
is reset.

It is shorter: the size and the rows of each kind of DRAM are in a table
(`dram[]`) in place of a `case` for each, the read and write handlers share the
function that finds the address in the RAM, and the shadow RAM areas are set in
loops.
