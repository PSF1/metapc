# Intel 8088/8086 CPU core (C plugin)

This plugin runs the Intel 8088 and 8086 in place of MetaPC's built-in core.
MetaPC compiles it with TinyCC (libtcc) when a machine with one of these CPUs
starts; nothing has to be built by hand. Edit `808x.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in core.

## Credits

A copy of `src/cpu/808x.c`, the 8088/8086 core of PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.
Contributors to src/cpu/808x.c: Michael J. Manley, Josep Maria Antolín Segura.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C core

Nothing in what the CPU does: `tests/cpu808x` (`test-808x`) runs programs on
both and checks the same hashes, cycle for cycle. The changes (marked
"Plugin:" in `808x.c`) are only the ones a plugin needs:

- The core's internal state (`x808x`: the prefetch queue, the bus and timer
  bookkeeping), `easeg`, `oldss`, `is8086`, the NMI latch, `xt_cpu_multi`,
  `mod1add`/`mod1seg` and `znptable8` are MetaPC's, shared with the built-in
  core, so either one can take over from the other. MetaPC builds the tables
  when it resets the CPU.
- `ins`, MetaPC's instruction count, is `metapc_ins` to a plugin.
- `tempc`, `rmdat`, `output`, `slowrm` and `znptable16` are the plugin's own;
  `metapc_cpu_init()` builds `slowrm` and `znptable16`.
- `execx86()` is static; MetaPC calls `metapc_cpu_exec()`.
- Reset (`resetx86()`, `softresetx86()`), `dumpregs()` and
  `cpu808x_fpu_op()` are MetaPC's and not copied.
