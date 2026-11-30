# Lua component plugins

A component plugin is a plain-text `.lua` file that provides one part of the emulated machine.
MetaPC runs it with [LuaJIT](https://luajit.org/), which compiles the hot code to machine code
while the emulator runs, and gives it direct access to the emulator's state through the
[LuaJIT FFI](https://luajit.org/ext_ffi.html).

The plugins that ship with MetaPC are [`plugins/lua/808x.lua`](../plugins/lua/808x.lua) (the
8088/8086 CPU, the reference example), [`plugins/lua/186.lua`](../plugins/lua/186.lua) (the
80186/80188, a CPU PCem has no C core for; see [below](#the-80186-and-80188)) and
[`plugins/lua/k6.lua`](../plugins/lua/k6.lua) (the K6-2+, shipped switched off).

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
        api = 2,                          -- version of the plugin API it was written for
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

A CPU plugin says which CPUs it runs, with any of:

```lua
types = {                         -- new CPU types it defines (API version 2)
        { name = "80188", like = "8088" },
},
implements = { "8088", "80188" }, -- CPU types it runs instead of the C core
models = {                        -- new models it adds to the CPU lists
        { table = "8088", like = "8088/8", name = "V20/8", speed = 8000000 },
        { table = "8088", like = "8088/8", name = "80188/8", type = "80188" },
},
```

- `types` defines CPU types MetaPC has no C core for. Each one is set up by the rest of MetaPC
  exactly like the built-in type named by `like` (bus width, clock, which C structures exist):
  its models keep `like` as their type in the CPU tables, so C code never sees the new type, and
  only plugins do (in `implements`, in a model's `type` and in `api.cpu()`). The new types are
  numbered after the built-in ones. Defining a type that already exists with the same `like`
  gives the same type, so a plugin can be loaded again.
- `implements` lists CPU types by name (`8088`, `8086`, `286`, `386SX`, ... `K6-2+`, ...; the
  full list is in `src/cpu/cpu_plugins.c`), or types defined in `types`. Every model of those
  types then runs on the plugin. When two plugins implement the same type the first one loaded
  keeps it.
- `models` adds models to the CPU tables that machines offer (named as in `src/cpu/cpu_tables.c`
  without the `cpus_` prefix: `8088`, `286`, `i486`, `K6_SS7`, ...). Each new model is a copy of
  the model named by `like` in the same table, with any of `speed` (Hz), `multi`, `pci_speed`,
  `cpuid_model` and `edx_reset` changed. It keeps the CPU type of the model it copies, which
  decides how the rest of the machine is set up for it, and always runs on the plugin that added
  it; with `type` it is of that type for the plugins (the type must be set up like the type of
  the model it copies). It appears in the CPU list of every machine that offers the table, after
  the built-in models.

Machine configurations store the position of the CPU in its table. If the plugin that added a
model is taken out (or set to `enabled = false`), a machine configured with that model starts
with the first CPU of its table instead, and its log says so.

`init()` gets, besides the parts above, `api.cpu()`, which returns the name and the type of the
CPU the machine runs now. It returns the core: a table with a function `exec(cycles)`, or just
that function. MetaPC calls `exec` for every slice of emulated time instead of its C core: it runs
the CPU until it has used up `cycles` clock cycles, updating the emulator's state as it goes.

If `exec` raises an error the core is dropped and the CPUs it ran go back to the built-in C
cores. A core that shares the C core's state adds the slice's cycles to it before it starts
(`808x.lua` adds them to `cpu_state._cycles`), so the C core simply finishes the slice.
`lua_cpu = 0` in `pcem.cfg` runs every CPU on the built-in C cores.

## The 80186 and 80188

[`plugins/lua/186.lua`](../plugins/lua/186.lua) adds a CPU PCem never had: the Intel 80186 and
80188, as if put in a PC/XT or 8086 machine in place of its 8086/8088. It defines the CPU types
`80186` (set up like the 8086: 16-bit bus) and `80188` (like the 8088: 8-bit bus), and adds the
models `80186/8`, `80186/10`, `80186/12` and `80186/16` to the 8086 machines' CPU list and
`80188/8` ... `80188/16` to the 8088 machines'. The instruction set is the NMOS 80186's, with the
differences from the 8086 that Intel documents (new instructions, shift counts masked to 5 bits,
invalid opcode exception, and so on).

**Warnings** (the plugin also writes them to the machine's log when it loads):

- **The timings are approximate.** PCem has no 80186 core to copy, so the clock counts are those
  of Intel's data sheet (80186/80188, 272430-002), applied through the prefetch queue and bus
  model of PCem's 8088 core. Software runs at about the speed of the real chip, not cycle for
  cycle like it.
- **The integrated peripherals are not emulated.** The two DMA channels, three timers,
  interrupt controller and chip-select/wait-state logic of the chip do nothing: in a PC they
  would fight the PC's own 8237, 8253 and 8259, which MetaPC emulates and PC software uses. Only
  their register block is there (256 bytes of I/O ports, at FF00h-FFFFh after reset), as the real
  chip takes those ports: its registers read back what was written. The relocation register
  (FFFEh) moves the block within the I/O space and switches the ESC trap (ESC opcodes then raise
  interrupt 7); moving the block into memory space is not supported.
- Forms Intel leaves undefined (FE /2-/6, far CALL/JMP through a register, BOUND, LEA, LES and
  LDS with a register operand, D0-D3 /6) raise the invalid opcode exception.

It is tested on tests taken from real chips (see below), not against a C core.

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
quickest way to check a change.

The 80186/80188 core has no C core to be compared with. `tests/cpu186` runs it instead on 65,000
single-instruction tests captured from real chips (from the SingleStepTests suites for the 8086
and the NEC V20, the parts that hold for the 80186; see
[`tests/cpu186/README.md`](../tests/cpu186/README.md)), on both the 80186 and the 80188, plus
scenarios the single instructions cannot show (interrupts, HLT, traps, the peripheral block) and
random code run for a long time:

```
tests/test-186 ../tests/cpu186/data              # the tests from real chips
tests/test-186 scenarios                         # interrupts, HLT, traps, timing sanity
tests/test-186 fuzz 50                           # random code: the core never fails
tests/test-186 ../tests/cpu186/data --plugin path/to/copy.lua --only 8086/F6 -v
``` `diff` reports the first step at which the cores part, and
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
