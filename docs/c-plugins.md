# C Component Plugins

MetaPC can load components written in plain C. A plugin is source code that
MetaPC compiles with [TinyCC](https://repo.or.cz/tinycc.git) (libtcc) when a
machine first needs it. Anyone can read a plugin and change it without a
compiler or a rebuild of MetaPC: edit the files and start the machine again.

C plugins sit next to the Lua plugins ([lua-plugins.md](lua-plugins.md)) and
do not replace them. Both kinds are loaded. A CPU that a Lua core runs stays on
the Lua core. Why C, and the measurements behind it:
[c-plugins-research.md](c-plugins-research.md).

Only CPU cores (`kind = cpu`) exist so far. The one plugin is
[`plugins/c/k6`](../plugins/c/k6/README.md): the AMD K6-2 and K6-2+, a copy
of the 386 dynamic recompiler.

## Building

C plugins need libtcc. TinyCC is not packaged for MSYS2 (nor, at the commit
used, anywhere else), so build it once with `tools/build-tinycc.sh <prefix>`,
which builds the commit used (`79ba990` of the `mob` branch) and installs it
in `<prefix>`.

Then configure MetaPC with `-DPCEM_TINYCC=ON -DTINYCC_ROOT=<prefix>`. The
option is off by default. Without it, MetaPC has no C plugins and every CPU
runs on the built-in cores. Every release package (`.github/workflows/build.yml`)
is built with it.

The install step puts these next to the plugins (`bin/plugins/c` on Windows,
`share/pcem/plugins/c` elsewhere):

| Path | What it is |
|---|---|
| `<name>/` | each plugin |
| `include/private`, `include/public` | the plugin SDK: MetaPC's headers, as the build used them |
| `include/libc` | the C library headers plugins use on Linux and macOS |
| `tcc/` | TinyCC's own headers and run-time library |

On Windows, `libtcc.dll` goes next to `pcem.exe`. On Linux and macOS libtcc is
linked into MetaPC. In the macOS app the same tree is in
`MetaPC.app/Contents/Resources/plugins/c`.

### The C library

On Windows, plugins see TinyCC's own C library headers (MinGW's). On Linux
and macOS the system's headers are often not installed (they come with the
development tools), so plugins are compiled with `-nostdinc -nostdlib`
against the SDK's own, `includes/libc`: they declare only the C library
functions MetaPC gives plugins (the first part of
`includes/private/cplugin/c-exports.h`), with the constants that differ
between hosts (`fenv.h`, `sys/mman.h`, `unistd.h`). TinyCC's run-time
library (`libtcc1.a`) is linked in after the plugin's files and MetaPC's
functions, so it never brings in a copy of one of those. A plugin that needs
another C library function needs it added to both places.

TinyCC has no `__builtin___clear_cache`, and its run-time library has
`__clear_cache` on Linux only, so on arm64 hosts MetaPC gives plugins
`__clear_cache` too (it makes code a plugin has just written visible to the
processor). A plugin declares it itself, as gcc and clang know it without a
declaration.

The K6-2 plugin carries the dynarec's x86-64 and arm64 backends (each file
is compiled only on its host), so its `plugin.ini` says
`hosts = x86_64, arm64`. On arm64 it is checked on GitHub's runners only:
the "C plugin diff" workflow (`.github/workflows/cdiff.yml`, started by hand)
runs `tools/cdiff-suite.sh` on Linux aarch64, Windows arm64 and macOS arm64,
and on Linux x86_64 for comparison.

## Where plugins are found

1. `<plugin path>/c/<name>/`: the user's own. A plugin here replaces an
   installed one with the same name, so a changed copy can be tried without
   touching the installed one.
2. `plugins/c/<name>/` next to the executable, `../share/pcem/plugins/c/` on
   Linux, or the install prefix the build was made for.

A directory is a plugin if it holds a `plugin.ini`.

## A plugin

```ini
name = k6
kind = cpu
api = 1
enabled = 1
description = ...
implements = K6-2, K6-2+
hosts = x86_64, arm64
```

`implements` lists the CPU types the plugin runs in place of the built-in
core, by the names in `src/cpu/cpu_plugins.c`. Set `enabled = 0` to leave the
plugin out. `hosts` lists the host processors the plugin runs on (`x86_64`,
`arm64`); on any other it is left out. Without it, the plugin is tried on
every host.

Every `.c` file in the directory and its subdirectories is compiled, in name
order. Every directory of the plugin is on the include path, ahead of the
SDK. So a header the plugin has a copy of is the plugin's own, and every other
header is MetaPC's. MetaPC predefines what its own build defines and its
headers test (`RELEASE_BUILD`, `WIN32`/`WIN64`, ...), plus
`METAPC_C_PLUGIN=<API version>`.

A CPU plugin defines:

| Function | What MetaPC uses it for |
|---|---|
| `void metapc_cpu_exec(int cycles)` | Run the CPU for that many cycles, as `exec386_dynarec()` does. Required. |
| `int metapc_cpu_init(void)` | Called once the plugin is loaded. Non-zero refuses the plugin. |
| `void metapc_cpu_reset(void)` | The CPU was reset (`codegen_reset()`), or the core runs again after other cores ran. Forget translated code. |

## What a plugin can use

[`includes/private/cplugin/c-exports.h`](../includes/private/cplugin/c-exports.h)
lists what MetaPC gives plugins: functions, variables, and opcode tables.
Everything on the list is MetaPC's, and a plugin must not define it. A plugin
defines everything else itself.

- **Functions** are linked to MetaPC's own.
- **Variables** are reached through a pointer. Each name is a macro,
  `NAME` → `(*metapc_host_NAME)`, so a header's `extern cpu_state_t cpu_state;`
  declares the pointer, and MetaPC fills the pointer in after loading. So a
  plugin must not use a listed variable's name for anything else: a field, a
  local, or a parameter.
- **Opcode tables.** A plugin may have its own `ops_386`, `dynarec_ops_386`,
  and so on. While the plugin runs, any table pointer (`x86_opcodes`, ...)
  that points at MetaPC's table points at the plugin's table of the same name.

When the plugin is loaded, MetaPC checks that the plugin sees `cpu_state_t`,
`page_t`, `x86seg` and `CPU` laid out as MetaPC does. A stale SDK, or a copy
of a header that changed a structure, refuses the plugin.

If a plugin fails to compile or link, MetaPC drops it, logs why (the first
compiler messages included), and runs its CPUs on the built-in cores.

## Tests

`tests/cpu386` (`test-386`, built with `PCEM_TINYCC`):

- `test-386 hash WORKLOAD --core c --cplugin plugins/c/k6`: a workload on
  the plugin, the same hash as `--core dynarec`.
- `test-386 cdiff-run SEED FILE --core dynarec|c [--cplugin DIR]` runs one
  random program on one core and writes the state after every slice of
  emulated time (the whole CPU state, the cycle count included) and the RAM
  at the end; `test-386 cdiff-compare FILE1 FILE2` compares two runs. Each
  run is a process of its own, because the C cores keep state between runs
  in static variables. A run that crashes (random code can crash the C core
  itself) writes what it has: both crashing in the same slice is a match.
  A run that spends 10 s in one slice hangs and counts as a crash there (on
  ARM a division by zero does not trap, so such code can loop for ever).
  `tools/cdiff-suite.sh` runs a seed that differs again: when a core does
  not give the same result twice (random code can make it depend on the
  host's addresses, and on arm64 so does where a full block ends), the seed
  is undefined, not a difference.
  The test leaves out what the C dynarec does not define: 16-bit SHLD/SHRD
  m16,imm8 (issue #3) and NaNs (3DNow! with NaN operands, whose result
  depends on the C compiler). See `tests/cpu386/test_cdiff.c`.
