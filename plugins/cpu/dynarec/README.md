# PCem's 386 dynamic recompiler (C plugin)

The code of the CPU plugins of the 386 to the P6. This plugin runs no CPU
itself: seven small plugins are built on it (`base = dynarec` in their
`plugin.ini`), each naming the CPUs it runs in place of MetaPC's built-in
core:

| Plugin | CPUs |
|---|---|
| `../386` | Intel and AMD 386SX, 386DX |
| `../486` | Intel and AMD 486SX, 486DX, DX2, DX4, Am5x86 |
| `../cyrix` | Cyrix 486SLC/DLC, Cx486S/DX, 5x86, 6x86, 6x86L, 6x86MX, MediaGX |
| `../winchip` | IDT WinChip, WinChip 2; VIA Cyrix III |
| `../pentium` | Intel Pentium, Pentium MMX (also two on the dual-processor Tyan S1564D) |
| `../k6` | AMD K6, K6-2, K6-III, K6-2+, K6-III+ |
| `../p6` | Intel Pentium Pro, Pentium II, Celeron (also two Pentium Pros on the dual-processor NexCom PEAK 6020) |

MetaPC compiles the plugin of a CPU, these files with it, with TinyCC
(libtcc) when a machine with that CPU starts; nothing has to be built by
hand. Edit the files and restart the machine to try a change. Set
`enabled = 0` in a family's `plugin.ini` to run that family on the built-in
core again, or here to do it for all seven. A family's plugin can also have
files of its own, which replace the files here with the same path (see
docs/c-plugins.md, "Plugins built on another").

The plugins always run their CPUs, as the built-in core would: on the
recompiler when the machine's "Dynamic recompiler" box is on (offered for
a CPU that supports it, always on for one that requires it), on the
interpreter (`cpu/386.c`) when it is off.

## Credits

A copy of PCem's 386-and-later dynamic recompiler and its interpreter:

- `cpu/386_dynarec.c`, `cpu/386_dynarec_ops.c`, `cpu/386.c`: `src/cpu/` in MetaPC
- `cpu/*.h`: the instruction headers (`includes/private/cpu/386_ops.h`,
  `x86_ops*.h`, `x87_ops*.h`)
- `codegen/`, `codegen/x86-64/`, `codegen/arm64/`: `src/codegen/` and
  `includes/private/codegen/` (without the timing models, which stay
  MetaPC's)

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.
Contributors to these files in MetaPC's git history: Sarah Walker, Michael J.
Manley, pghvlaans, Josep Maria Antolín Segura, zlx, driver1998.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C core

The plugin does what the C dynarec does. `tests/cpu386` (`test-386 cdiff`)
runs random programs on both and compares the whole CPU state after every
slice of emulated time.

The changes are only the ones a plugin needs:

- **MetaPC's variables.** What `src/cplugin/c-exports.h` lists is MetaPC's,
  and the plugin uses it rather than a copy of its own. MetaPC reads or sets
  some of it (the block counters, `cpu_block_end`, `cycles_main`,
  `recomp_page`, `codegen_flat_ds`/`codegen_flat_ss`,
  `codegen_in_recompile`, the timing model's `codegen_timing_*` hooks), so the
  copies no longer define those. Comments mark where they were.
- **`ireg_data`** (`codegen/codegen_reg.c`). The C core fills this table in
  where it defines it, from addresses in `cpu_state`. Here `cpu_state` is
  MetaPC's, and its address is known only once the plugin is loaded, so
  `codegen_reg_init_data()` fills it in from `codegen_init()`.
- **`#include <stdlib.h>`** in `codegen_backend_x86-64.c` and
  `codegen_allocator.c`. gcc knows `malloc` and `rand` without it. TinyCC
  would take `malloc` to return an `int` and cut the pointer to 32 bits.
- **`__clear_cache`** is declared in `codegen_allocator.c` (arm64): gcc and
  clang know it without a declaration, TinyCC does not. MetaPC gives it.
- **macOS arm64**: `metapc_cpu_init()` in `dynarec.c` makes the code memory
  writable around `codegen_init()`, which writes the backend's routines
  there, as MetaPC's `pc_init()` does for the built-in core.
- **`dynarec.c`** holds what MetaPC calls (`metapc_cpu_init`,
  `metapc_cpu_exec`, `metapc_cpu_reset`, and `metapc_cpu_run`, through which
  MetaPC's multiprocessor scheduler, `src/cpu/smp.c`, runs the other CPU's
  turns) and the plugin's own `ins`, `rmdat`, `tempc`, `output` and
  `timetolive`. `metapc_cpu_exec` runs the recompiler or, with the
  "Dynamic recompiler" box off, the interpreter.

The timing models (`codegen_timing_*.c`) are still MetaPC's: `cpu_set()`
picks the CPU's, as for the built-in core.

The x86-64 and arm64 backends are here, and each file is compiled only on
its host, so `plugin.ini` says `hosts = x86_64, arm64`: on other hosts
MetaPC leaves the plugin out, and those run the built-in core. TinyCC does
not optimize, so what runs between the recompiled blocks is, on x86-64, code
that the backend writes when the machine starts
(`codegen/x86-64/codegen_backend_x86-64_routines.c`, as in the C core): it
looks for what has to be done before the next block, finds that block and
goes to it, and works the guest's flags out. On arm64 the C of
`cpu/386_dynarec.c` and `cpu/x86_flags.h` still does it. `test-386 check
blocks` and `check flag-use` test both. The arm64
backend is checked on GitHub's ARM runners with the "C plugin diff" workflow
(`.github/workflows/cdiff.yml`), which runs `tools/cdiff-suite.sh`.
