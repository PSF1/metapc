# Lua component plugins

A component plugin is a plain-text `.lua` file that provides one part of the emulated machine.
MetaPC runs it with [LuaJIT](https://luajit.org/), which compiles the hot code to machine code
while the emulator runs, and gives it direct access to the emulator's state through the
[LuaJIT FFI](https://luajit.org/ext_ffi.html).

The plugin that ships with MetaPC, [`plugins/lua/808x.lua`](../plugins/lua/808x.lua) (the
8088/8086 CPU), is the reference example.

## Where plugins are loaded from

At start MetaPC looks for `*.lua` files, in name order, in:

1. the `lua` folder of the user's plugin path (`~/.pcem/plugins/lua` by default),
2. the `plugins/lua` folder installed with MetaPC: `bin\plugins\lua` on Windows,
   `share/pcem/plugins/lua` on Linux, `MetaPC.app/Contents/Resources/plugins/lua` on macOS.

A plugin replaces any plugin with the same file name in a folder later in the list, so a copy of
`808x.lua` in the user's folder replaces the one that ships with MetaPC. The log of each machine
(`~/.pcem/logs/<machine>.log`) says which plugins were loaded, or why one was not, and which CPUs
run on which Lua core.

## What a plugin looks like

The file returns a table that describes the component:

```lua
return {
        name = "808x",                    -- shown in the log
        kind = "cpu",                     -- which part of the emulator it provides
        api = 1,                          -- version of the plugin API it was written for
        description = "Intel 8088/8086 CPU core",
        -- fields of its kind (see below)
        init = function(api)
                -- set up, then return what this kind of component returns
        end,
}
```

`init()` is called once, with the plugin API: a table holding the parts of the emulator the
component may use. Each part is a C structure, described to Lua by the part itself; get it with
`pcem.bind`:

```lua
local M = pcem.bind(api.machine)   -- a pcem_machine_t * the plugin uses through the FFI
```

`pcem.bind(part)` passes the part's C declarations to `ffi.cdef`, checks that the FFI lays the
types out exactly as the C compiler did (and raises an error if not), and returns the cast
pointer. Bind each part once. Parts only grow at the end, so a plugin keeps working with newer
versions of MetaPC; a plugin that needs a newer API than MetaPC has (`api` above) is not loaded.

Every plugin runs in a Lua state of its own and also gets a global `pcem` table with
`pcem.bind`, `pcem.log(text)`, which writes to the machine's log, and `pcem.version`.

If `init()` raises an error the plugin is not used. If a running plugin raises an error, MetaPC
logs it and falls back to its built-in C implementation.

## The parts of the API

### `api.machine`: the machine (`src/lua/lua-machine.c`)

What any component needs to talk to the rest of the PC, whatever it is: memory (`ram`, the
`readlookup2`/`writelookup2` page tables and the `readmem*`/`writemem*` functions), the I/O
ports (`inb` ... `outl`), the two interrupt controllers (`pic`, `pic2`, `pic_intpending`,
`picinterrupt()`), the NMI latch, and the clock (`tsc`, `timer_target`, `timer_process()`).

### `api.x86`: the x86 CPU state (`src/lua/lua-x86.c`)

`cpu_state`, the structure every x86 core in MetaPC works on (registers, flags, segments, FPU
and MMX registers), and the internals of the built-in C cores. A CPU plugin needs this part only
when it works on the same state as a built-in core, so that the two can take over from each
other at any point: that is what lets a Lua core replace a C core without the rest of the
emulator noticing. A core that keeps its own state can ignore it.

## Kinds of components

### `cpu`: a CPU core

A CPU plugin says which CPUs it runs, with either or both of:

```lua
implements = { "8088", "8086" },  -- built-in CPU types it runs instead of the C core
models = {                        -- new models it adds to the CPU lists
        { table = "8088", like = "8088/8", name = "V20/8", speed = 8000000 },
},
```

- `implements` lists CPU types by name (`8088`, `8086`, `286`, `386SX`, ... `K6-2+`, ...; the
  full list is in `src/cpu/cpu_plugins.c`). Every model of those types then runs on the plugin.
  When two plugins implement the same type the first one loaded keeps it.
- `models` adds models to the CPU tables that machines offer (named as in `src/cpu/cpu_tables.c`
  without the `cpus_` prefix: `8088`, `286`, `i486`, `K6_SS7`, ...). Each new model is a copy of
  the model named by `like` in the same table, with any of `speed` (Hz), `multi`, `pci_speed`,
  `cpuid_model` and `edx_reset` changed. It keeps the CPU type of the model it copies, which
  decides how the rest of the machine is set up for it, and always runs on the plugin that added
  it. It appears in the CPU list of every machine that offers the table, after the built-in
  models.

`init()` gets, besides the parts above, `api.cpu()`, which returns the name and the type of the
CPU the machine runs now. It returns the core: a table with a function `exec(cycles)`, or just
that function. MetaPC calls `exec` for every slice of emulated time instead of its C core: it runs
the CPU until it has used up `cycles` clock cycles, updating the emulator's state as it goes.

If `exec` raises an error the core is dropped and the CPUs it ran go back to the built-in C
cores. A core that shares the C core's state adds the slice's cycles to it before it starts
(`808x.lua` adds them to `cpu_state._cycles`), so the C core simply finishes the slice.
`lua_cpu = 0` in `pcem.cfg` runs every CPU on the built-in C cores.

## Testing a CPU plugin

`tests/cpu808x` runs both cores on 400 generated programs (about two million instructions) and
compares a hash of everything observable: registers, flags, cycle counts, memory and port
accesses, interrupts and RAM. After building, from the build folder:

```
ctest                                            # all the tests
tests/test-808x diff 0 400                       # Lua core against the C core, step by step
tests/test-808x check ../tests/cpu808x/golden-808x.txt --core lua
tests/test-808x bench 0 --core lua               # speed, in emulated MHz
tests/test-808x plugins ../tests/cpu808x/plugins # the CPU plugin API
```

`TEST_808X_PLUGIN=path/to/copy.lua` runs the tests on another copy of the plugin, which is the
quickest way to check a change. `diff` reports the first step at which the cores part, and
`tests/test-808x trace INDEX --core c|lua` prints the state after every step of one program to find
the instruction.

## Writing fast plugin code

LuaJIT compiles loops into traces of machine code. Code that keeps it on the fast path:

- Keep FFI pointers and C functions in locals (`local R = S.regs`), and access the C state
  through them directly: a JIT-compiled field access is a single memory access. For a single
  field read often, keep a pointer to it (`field()` in `808x.lua`).
- Avoid short inner loops with a varying trip count inside the hot loop; write them out when they
  are bounded (see `FETCHADD` in `808x.lua`).
- Do not create functions (closures) in code that runs often.
- Use `bit.band`, `bit.bor` and friends for bit operations; numbers are doubles, so mask results to
  the width of the register they stand for.
