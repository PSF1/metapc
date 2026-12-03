# C Plugins Compiled at Run Time: Research Notes

Notes from the 2026-12-03 study on what should replace, or sit next to, Lua as the language of CPU
plugins. Nothing here is implemented yet: these are the findings, the numbers measured and the
problems a real implementation has to solve.

## The requirement

A plugin must stay **plain text** that anyone can read and change without a compiler and without
rebuilding MetaPC. It is compiled when the machine starts.

Lua meets that, but the K6-2 core in Lua (`plugins/lua/k6.lua`, disabled) ran the Windows 95 desktop
at about 5% of real time: LuaJIT did not manage to compile the operating system's code.

## Options looked at

| Option | Plain text | Result |
|---|---|---|
| Lua (LuaJIT) | yes | ~5% on the Windows 95 desktop (K6-2) |
| WebAssembly (wasmtime) | no: a plugin is written in C or Rust and built to a binary `.wasm` (WAT text exists but is assembly-like) | rejected for this reason |
| **C compiled with TinyCC (libtcc) when the machine starts** | **yes** | **chosen for further work** |

### wasmtime smoke test

`tests/wasmtime-smoke/smoke.c` and `.github/workflows/wasmtime-smoke.yml` (wasmtime v51.0.0) passed on
all five release platforms (run 47054579959). Measured there:

| Platform | wasm/C speed (LCG loop) | Cost per generated module |
|---|---|---|
| Linux x86_64 | 0.98 | 0.20 ms |
| Linux aarch64 | 1.31 | 0.43 ms |
| Windows x64 | 1.00 | 0.40 ms |
| Windows arm64 | 1.31 | 0.48 ms |
| macOS arm64 (plain / ad-hoc / hardened runtime) | 0.91 / 0.91 / 0.96 | 0.97 / 0.46 / 0.39 ms |

Compiled wasm code runs at about native speed, but compiling one module per guest block costs
0.2-1 ms, far too much for a dynarec. wasm was dropped because plugins would not be plain text.

## The C approach

A C plugin can be almost a copy of the C core, with its credits header. libtcc compiles it in
memory when the machine starts and MetaPC calls into it. Because the result is the same C, the
plugin can keep the dynarec as the core does: the dynarec writes the machine code of each block
itself, so blocks are the same whichever compiler built the translator.

TinyCC: <https://repo.or.cz/tinycc.git>, branch `mob` (commit 79ba990 was used), LGPL 2.1, built with
MSYS2 UCRT64 (`./configure && make && make install`). It is not packaged in MSYS2.

## Benchmarks

Machine `mcpk6` copies: FIC VA-503+, K6-2/300, 256 MB, Windows 95, a fresh copy of the disk image per
run, unlimited speed, on the Windows x64 development laptop. Time is taken inside MetaPC: the
harness adds up the cycles given to the CPU and logs the real time when the emulated time is
reached.

### Booting Windows 95 (first 90 s of emulated time)

| Core | Real time | Speed |
|---|---|---|
| Dynarec, gcc (core) | 71.4 s | **126.0%** |
| Dynarec, TinyCC (plugin) | 111.7 s | **80.6%** |
| Interpreter, gcc `-O2` + LTO (core, `cpu_use_dynarec = 0`) | 136.3 s | **66.0%** |
| Interpreter, TinyCC (plugin) | 299.5 s | **30.0%** |
| `k6.lua` (earlier measurement, desktop) | - | ~5% |

### Windows 95 desktop (60 s measured after 90 s of boot)

| Core | Real time | Speed |
|---|---|---|
| Dynarec, gcc (core) | 54.0 s | **111.1%** |
| Dynarec, TinyCC (plugin) | 81.8 s | **73.3%** |

The final screen was the same with both cores (desktop, the Windows 95 welcome dialog, taskbar).
No double or triple faults in the log. `tests/cpu386` was **not** run against the TinyCC cores.

TinyCC compiles the whole dynarec (`386_dynarec.c`, `386_dynarec_ops.c`, `src/codegen` and its
x86-64 backend) in about 0.7 s.

### Reading the numbers

- With TinyCC the dynarec keeps about two thirds of the native speed, both while booting and on the
  desktop. It is faster than the gcc interpreter and about 15 times faster than `k6.lua`.
- The interpreter loses more (45% of native): all of its work is code built by TinyCC.
- Where the dynarec's remaining time goes was not profiled. Likely candidates: instructions the
  dynarec runs through the interpreter functions, block lookup and dispatch, and the extra pointer
  load on every access to a host variable (see below).
- The K6-2 is marked `CPU_REQUIRES_DYNAREC` in `src/cpu/cpu_tables.c`, but only the user interface
  enforces it: with `cpu_use_dynarec = 0` in the configuration the interpreter boots Windows 95.

## How the benchmark harness worked

The harness (`src/cpu/tcc_bench.c`, a hook in `src/pc.c` and `src/codegen/codegen_block.c`) was
temporary and was never committed. What it did:

1. Compile the sources to ELF objects with `tcc -c` and read their symbol tables (a short Python
   ELF reader) to list what the plugin needs from MetaPC: functions and variables, told apart by the
   symbol type TinyCC records.
2. Generate a table of host addresses (compiled into MetaPC, including the real headers so that
   every symbol has its real type: with LTO, gcc rejects a function declared as a variable).
3. At the first `exec` call: `tcc_new`, the same include paths and defines as the gcc build, one
   `tcc_compile_string` per source file, `tcc_add_symbol` for host functions, `tcc_relocate`, then
   fill in the pointers to host variables.
4. Point MetaPC's opcode table pointers (`x86_opcodes*`, `x86_dynarec_opcodes*`, 42 in all) at the
   plugin's tables of the same name before each `exec` call, then call the plugin's
   `exec386_dynarec` (or `exec386`).
5. `METAPC_BENCH_MS` / `METAPC_BENCH_SKIP_MS`: run at unlimited speed, time the given stretch of
   emulated time, save a screenshot (`mcp_capture_frame`, `mcp_png_encode`) and exit.

## Problems a real implementation must solve

These all showed up in the experiment; each was worked around there.

1. **Host variables on Windows x64.** `tcc_add_symbol` turns every symbol into a DLL import (the
   host may be out of reach of a 32-bit offset), and variables then need `__declspec(dllimport)` on
   every declaration. The harness instead reached each host variable through a pointer: compiling
   with `-Dcpu_state=(*tcc_p_cpu_state)` keeps the headers valid C
   (`extern cpu_state_t (*tcc_p_cpu_state);`), and the pointers were filled in after relocation.
   That costs one extra load per access. A clean design should give the plugin the addresses it
   needs through the bridge, for example a pointer to `cpu_state` passed once.
2. **Names shared by a global and a field, local or parameter.** `ins` (also `codeblock_t.ins`),
   `rmdat` (a parameter of `fetch_ea_*_long`) and `tempc` (a local in `OP_ARITH`) broke under the
   macro above. The harness let the plugin keep its own copies (MetaPC only reads `ins` for
   statistics).
3. **Static tables built from host addresses** are not constant for TinyCC. `ireg_data` in
   `src/codegen/codegen_reg.c` holds `&cpu_state` fields: the harness built it against a local
   shadow of `cpu_state` and moved the pointers onto the real one after relocation.
4. **Missing declarations.** `src/codegen/x86-64/codegen_backend_x86-64.c` calls `malloc` without
   `<stdlib.h>`; TinyCC then truncates the pointer to 32 bits. gcc gets it right only because it
   knows `malloc` as a built-in.
5. **`WIN32` / `WIN64`.** MinGW gcc defines them, TinyCC only defines `_WIN32` / `_WIN64`. The
   x86-64 backend chooses the calling convention with `#if WIN64`, so without them the plugin's
   dynarec emitted System V calls (arguments in RDI/RSI) and crashed in `loadseg`. The allocator in
   `codegen_allocator.c` checks them too.
6. **Host calls into the dynarec.** MetaPC calls `codegen_init`, `codegen_reset` (from `resetx86`
   in `src/cpu/808x.c` and from `386_dynarec.c`), `codegen_flush` (empty) and `codegen_close`. With
   the dynarec in a plugin these must reach the plugin's copy, which owns the blocks, hash tables,
   code memory and the `static` state. Variables the host reads or writes (`recomp_page`,
   `codegen_in_recompile`, `cycles_main`, the `codegen_timing_*` hooks, the `cpu_recomp_*` counters,
   `cpu_block_end`, ...) must be the host's.
7. **Libraries.** Math functions and `fesetround` were taken from MetaPC's own C runtime
   (`tcc_add_symbol`); Windows API calls (`VirtualAlloc`) resolve through TinyCC's import handling.

## Platforms

Only Windows x64 was tested. The priority is **Linux x86_64**: if TinyCC runs well there, the ARM
platforms (Linux aarch64, Windows arm64, macOS arm64) are a lesser concern. On Linux,
`tcc_add_symbol` defines an absolute symbol instead of an import, so problem 1 takes a different
form there.

## Next steps

1. Repeat the dynarec benchmark on Linux x86_64.
2. Run `tests/cpu386` against the TinyCC-built core.
3. Design the C plugin bridge (how a plugin gets host addresses and how host calls reach it), based
   on the problems above, so plugins can be near copies of the C core.
4. Optionally, profile the TinyCC dynarec to see where the remaining third goes.
