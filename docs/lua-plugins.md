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

Only the first plugin of each kind is used, so a plugin in the user's folder replaces the one
that ships with MetaPC. The log of each machine (`~/.pcem/logs/<machine>.log`) says which plugin
was loaded, or why one was not.

## What a plugin looks like

The file returns a table that describes the component:

```lua
return {
        name = "808x",                    -- shown in the log
        kind = "cpu808x",                 -- which part of the emulator it provides
        description = "Intel 8088/8086 CPU core",
        init = function(bridge, cdef, layout)
                -- set up, then return what this kind of component returns
        end,
}
```

`init()` is called once, with:

- `bridge`: a pointer to a C structure with pointers to the state and functions the component
  may use. Cast it with `ffi.cast("<kind>_bridge_t *", bridge)`.
- `cdef`: the C declarations of that structure and the types it uses, to pass to `ffi.cdef()`.
- `layout`: a table of the sizes and field offsets of those types as the C compiler laid them
  out (`["x86seg"] = 28`, `["x86seg.seg"] = 14`...). Check it against `ffi.sizeof` and
  `ffi.offsetof` and refuse to run on a mismatch; `808x.lua` shows how.

Every plugin runs in a Lua state of its own and also gets a global `pcem` table with
`pcem.log(text)`, which writes to the machine's log, and `pcem.version`.

If `init()` raises an error the plugin is not used. If a running plugin raises an error, MetaPC
logs it and falls back to its built-in C implementation.

## Kinds of components

### `cpu808x`: the 8088/8086 CPU

`init()` returns a function `exec(cycles)` that MetaPC calls instead of its C core's
`execx86(cycles)`: it runs the CPU until it has used up `cycles` clock cycles, updating the
emulator's state as it goes. The bridge (`src/lua/lua-cpu808x.c`) gives it the registers, the
core's internal state (`cpu808x_t`, shared with `src/cpu/808x.c`), the PIC, the timer, the memory
lookup tables, and the memory, port, segment and 8087 functions.

Because the state is shared, the Lua core and the C core can take over from each other at any
point. `cpu808x_lua = 0` in `pcem.cfg` selects the C core.

## Testing a CPU plugin

`tests/cpu808x` runs both cores on 400 generated programs (about two million instructions) and
compares a hash of everything observable: registers, flags, cycle counts, memory and port
accesses, interrupts and RAM. After building, from the build folder:

```
ctest                                            # all the tests
tests/test-808x diff 0 400                       # Lua core against the C core, step by step
tests/test-808x check ../tests/cpu808x/golden-808x.txt --core lua
tests/test-808x bench 0 --core lua               # speed, in emulated MHz
```

`TEST_808X_PLUGIN=path/to/copy.lua` runs the tests on another copy of the plugin, which is the
quickest way to check a change. `diff` reports the first step at which the cores part, and
`tests/test-808x trace INDEX --core c|lua` prints the state after every step of one program to find
the instruction.

## Writing fast plugin code

LuaJIT compiles loops into traces of machine code. Code that keeps it on the fast path:

- Keep FFI pointers and C functions in locals (`local R = B.regs`), and access the C state
  through them directly: a JIT-compiled field access is a single memory access.
- Avoid short inner loops with a varying trip count inside the hot loop; write them out when they
  are bounded (see `FETCHADD` in `808x.lua`).
- Do not create functions (closures) in code that runs often.
- Use `bit.band`, `bit.bor` and friends for bit operations; numbers are doubles, so mask results to
  the width of the register they stand for.
