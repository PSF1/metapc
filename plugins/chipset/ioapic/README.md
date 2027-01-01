# Intel 82093AA I/O APIC (C chipset plugin)

This plugin sets up the I/O APIC of the Tyan S1564D and NexCom PEAK 6020 in place of
MetaPC's built-in code (`src/models/ioapic.c`). MetaPC compiles it with TinyCC
(libtcc) when a machine with it starts; nothing has to be built by hand. Edit
`ioapic.c` and restart the machine to try a change. Set `enabled = 0` in
`plugin.ini` to go back to the built-in code.

What it does is described at the top of `ioapic.c`; how chipset plugins work is
in `docs/c-plugins.md`.

## Credits

A copy of `src/models/ioapic.c`, MetaPC's own code (PCem has none for it).

Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `tests/chipset` (`test-chipset diff ioapic`) runs random
programs on both, with inputs that change and two CPUs that take and end the
interrupts, and compares every value read and everything the CPUs get.
`tests/machine/smp_machines.py` has it send the PIT's interrupt to the second CPU.

- `ioapic_init()` is `metapc_chipset_start()`; the address and the ID come from
  the C code (`chipset_ioapic_base`, `chipset_ioapic_id`).
- The functions the rest of MetaPC calls are given in `ioapic_plugin`
  (`ioapic.h`): the C code's functions of the same purpose call them. The local
  APICs may be on their own plugin (`apic`) or on their C code.
