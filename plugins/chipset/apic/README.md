# Local APICs of the Pentium and Pentium Pro (C chipset plugin)

This plugin sets up the local APICs of the Tyan S1564D's two Pentiums and the
NexCom PEAK 6020's two Pentium Pros in place of MetaPC's built-in code (`src/cpu/apic.c`). MetaPC compiles it with TinyCC
(libtcc) when a machine with it starts; nothing has to be built by hand. Edit
`apic.c` and restart the machine to try a change. Set `enabled = 0` in
`plugin.ini` to go back to the built-in code.

What it does is described at the top of `apic.c`; how chipset plugins work is
in `docs/c-plugins.md`.

## Credits

A copy of `src/cpu/apic.c`, MetaPC's own code (PCem has none for it).

Copyright (C) 2026, 2027 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what it does: `tests/chipset` (`test-chipset diff apic`) runs random
programs on both, with two CPUs that reach their registers, take interrupts and
NMIs and have a time of their own, and compares every value read, the
interrupts taken, the timers, what is sent to the other CPU, and when the I/O
lock is held. `tests/machine/smp_machines.py` runs the two CPUs at the same time.

- `apic_init()` is `metapc_chipset_start()`; the number of CPUs comes from the
  C code (`chipset_apic_cpus`).
- The functions the rest of MetaPC calls are given in `apic_plugin` (`apic.h`):
  the C code's functions of the same purpose call them. The I/O APIC may be on
  its own plugin (`ioapic`) or on its C code.
- `cpu_apic_version` (`cpu_irq.h`) says whose APIC it is: a Pentium Pro's has a fifth
  local vector (340h). `cpu_apic_off[]` is set while a CPU has its APIC off in its APIC base
  register (MSR 1Bh, which the C code keeps): its registers are not there and nothing
  reaches it. `test-chipset apic-p6` checks both.
- The CPU asks for an interrupt after a block of code only while
  `cpu_apic_waiting[]` (`cpu_irq.h`) says that its APIC has something of its own
  (a vector in its IRR, an NMI from the other CPU), or a pin of the board is up:
  what sets an IRR bit or `nmi_pending` sets it after them, and what clears them
  works it out again, both with the I/O lock held. An APIC plugin that never
  touches it is always asked.
- `highest_bit()` is written without a loop, as TinyCC does not optimise. It reads the same
  words in the same order, each once, as another CPU's thread may clear them in a
  reset (`test-chipset apic-reset-race`; `apic-wake-race`: nothing sent is lost). `test-chipset apic-cost` says how long the question
  takes on the C code and on the plugin.
