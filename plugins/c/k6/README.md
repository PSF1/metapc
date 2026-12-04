# AMD K6-2 CPU core (C plugin)

This plugin runs the AMD K6-2 and K6-2+ in place of MetaPC's built-in core.
MetaPC compiles it with TinyCC (libtcc) when a machine with one of these CPUs
starts; nothing has to be built by hand. Edit the files and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in core.

## Credits

A copy of PCem's 386-and-later dynamic recompiler:

- `cpu/386_dynarec.c`, `cpu/386_dynarec_ops.c`: `src/cpu/` in MetaPC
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
- **macOS arm64**: `metapc_cpu_init()` in `k6.c` makes the code memory
  writable around `codegen_init()`, which writes the backend's routines
  there, as MetaPC's `pc_init()` does for the built-in core.
- **`k6.c`** holds what MetaPC calls (`metapc_cpu_init`, `metapc_cpu_exec`,
  `metapc_cpu_reset`) and the plugin's own `ins`, `rmdat` and `tempc`.

The timing model (`codegen_timing_k6.c`) is still MetaPC's: `cpu_set()`
picks it, as for the built-in core.

The x86-64 and arm64 backends are here, and each file is compiled only on
its host, so `plugin.ini` says `hosts = x86_64, arm64`: on other hosts
MetaPC leaves the plugin out, and those run the built-in core. The arm64
backend is checked on GitHub's ARM runners with the "C plugin diff" workflow
(`.github/workflows/cdiff.yml`), which runs `tools/cdiff-suite.sh`.
