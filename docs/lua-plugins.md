# Lua component plugins

A component plugin is a plain-text `.lua` file that provides one part of the emulated machine.
MetaPC runs it with [LuaJIT](https://luajit.org/), which compiles the hot code to machine code
while the emulator runs, and gives it direct access to the emulator's state through the
[LuaJIT FFI](https://luajit.org/ext_ffi.html).

The plugins that ship with MetaPC are [`plugins/lua/opti495.lua`](../plugins/lua/opti495.lua)
(the OPTi 82C495 chipset of the AMI 386DX and MR 386DX machines, the first chipset plugin) and
[`plugins/lua/opti802g.lua`](../plugins/lua/opti802g.lua) (the OPTi 82C802G, a chipset PCem has no
C code for; see [below](#the-opti-82c802g)).

CPU cores are not Lua plugins: they are C plugins, compiled by MetaPC with TinyCC (see
[c-plugins.md](c-plugins.md)). Lua CPU cores were tried first (the 8088/8086, 80186/80188 and
NEC V20/V30 ran as Lua plugins until December 2026) and replaced by C ones, which are faster and
can be copies of MetaPC's own C code.

## Where plugins are loaded from

At start MetaPC looks for `*.lua` files, in name order, in:

1. the `lua` folder of the user's plugin path (`~/.pcem/plugins/lua` by default),
2. the `plugins/lua` folder installed with MetaPC: `bin\plugins\lua` on Windows,
   `share/pcem/plugins/lua` on Linux, `MetaPC.app/Contents/Resources/plugins/lua` on macOS.

A plugin replaces any plugin with the same file name in a folder later in the list, so a copy of
`opti495.lua` in the user's folder replaces the one that ships with MetaPC. The log of each machine
(`~/.pcem/logs/<machine>.log`) says which plugins were loaded, or why one was not, and which
chipsets run on which plugin.

## What a plugin looks like

The file returns a table that describes the component:

```lua
return {
        name = "opti495",                 -- shown in the log
        kind = "chipset",                 -- which part of the emulator it provides
        api = 1,                          -- version of the plugin API it was written for
        description = "OPTi 82C495 chipset",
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

### `api.board`: what the chipset controls (`src/lua/lua-board.c`)

Given to chipset plugins. `mem_set_mem_state(base, size, state)` says where reads and writes of a
memory range go: the RAM (`INTERNAL`), the bus, where the ROMs and cards are (`EXTERNAL`), or
nowhere (`WRITE_DISABLED`); `state` is one `READ_` value plus one `WRITE_` value from the table
`api.mem_state` (`api.mem_state.READ_INTERNAL + api.mem_state.WRITE_DISABLED`), and `base` and
`size` are multiples of 16 KB. `flushmmucache()` and `flushmmucache_nopc()` make the CPU forget the
address translations it has cached after the memory map changes. `cpu_cache_int_enabled` and
`cpu_cache_ext_enabled` switch the CPU's internal and external (board) caches; call
`cpu_update_waitstates()` after changing them. `mem_a20_alt` is the A20 gate the chipset controls
(bit 1 of port 92h on most chipsets; call `mem_a20_recalc()` after changing it), and
`softresetx86()` followed by `cpu_set_edx()` resets the CPU, as the keyboard controller does (bit 0
of port 92h).

`mem_window(index, base, size, ram_offset, ram_size)` is for chipsets that decode DRAM banks: it
shows the RAM from `ram_offset` on at the physical range `[base, base + size)`, repeated every
`ram_size` bytes, or nothing there (reads all ones, writes lost) if `ram_size` is 0; a `size` of 0
takes window `index` (0 to 15) out. This is what a board does when a bank is decoded bigger than the
memory in it, as BIOSes do to size the memory. Windows work above 1 MB only, all values are
multiples of 16 KB, and the accesses are made in C (`src/lua/lua-memwin.c`), so a window costs
nothing per access; where no window is, the RAM is MetaPC's usual one. A machine start takes every
window out. `mem_size` is the machine's RAM, in KB.

### `api.io`: I/O ports handled by Lua functions (`src/lua/lua-io.c`)

Given to chipset plugins. `api.io.sethandler(base, size, handlers)` makes the ports `base` to
`base + size - 1` call Lua functions when the emulated software reads or writes them:

```lua
local h = api.io.sethandler(0x22, 1, {
        inb = function(port) return value end,    -- any of inb, inw, inl,
        outb = function(port, value) end,         -- outb, outw, outl
})
api.io.removehandler(h)
```

A read handler that returns no number reads all ones (FFh). Word and doubleword accesses to ports
with only byte handlers become byte accesses, as for the C handlers. If a handler raises an error,
the error goes to the log and the plugin's ports do nothing from then on.

## Kinds of components

### `chipset`: a motherboard chipset

A chipset plugin stands in for the C code of one or more chipsets:

```lua
implements = { "opti495" },
```

The names are those in `chipset_names` in `src/lua/lua-chipset.c`: the chipsets whose C code asks
for a plugin when the machine starts (`opti495`), and the chipsets with no C code at all, which only
a plugin provides (`opti802g`). When two plugins implement the same
chipset the first one loaded keeps it.

`init()` gets `api.machine`, `api.board`, `api.mem_state` and `api.io`, and returns the chipset: a
table with a function `start(name)`, or just that function. MetaPC calls `start` every time a
machine with one of those chipsets starts or is reset, in place of the chipset's C code, with the
chipset's name. All the ports of the machine before have been taken out by then: `start` sets the
chipset's ports again and puts the chipset in its state after a reset. Keep the chipset's
registers in the plugin's own variables (`opti495.lua` keeps them in a Lua table).

If `start` raises an error the chipset is set up by its C code, and stays on it. If a port handler
raises an error while the machine runs, the plugin's ports do nothing from then on, and the next
start goes to the C code. `lua_chipset = 0` in `pcem.cfg` runs every chipset on its C code.

Chipset plugins are called only when the emulated software programs the chipset, a few hundred
times while the BIOS starts, so being written in Lua does not slow the machine down.

## The OPTi 82C802G

[`plugins/lua/opti802g.lua`](../plugins/lua/opti802g.lua) is a chipset PCem has no C code for: a
port of 86Box's emulation of the OPTi 82C802G "GREEN PC" (`src/chipset/opti895.c` and
`src/port_92.c` in 86Box, GPL version 2 or later), with its credits. MetaPC adds no machine for it.
It is the hardware for the 486 boards with this chipset that the board search finds on The Retro
Web, such as the IBM PS/ValuePoint 433DX/Sp: the search runs them on "OPTi 82C802G board", a 486 AT
with this chipset and nothing else, with the board's own BIOS. That hardware is not in the list of
machines and has no ROM set (`MODEL_BOARD_ONLY` in `model.h`), and it does not start without the
plugin. The board's built-in video, if it has any, is not emulated: choose a video card.

The plugin does what 86Box's code does, except that the power management raises no SMI (MetaPC
cannot show SMRAM at another address in SMM, as the chipset does), register 25h does not change
the ISA bus clock, and the fast reset of port 92h resets the CPU at once. The comments at the start
of the plugin give the details.

The plugin also decodes the DRAM banks of register 24h, which 86Box only stores. The board has up
to eight banks of 1, 4 or 16 MB, and a BIOS sizes them by decoding eight 16 MB banks and seeing
where each one repeats; on MetaPC's RAM, one block with no banks, it would always find one 16 MB
bank (the IBM BIOS then reports error 164 with less RAM). The plugin splits the RAM into the banks
a board could have (8 MB is two 4 MB banks) and, while register 24h decodes other banks, shows them
through RAM windows (`mem_window` above). The values of register 24h come from the IBM
PS/ValuePoint BIOS's own table, as no datasheet was at hand.

The IBM PS/ValuePoint 433DX/Sp BIOS (LDJT80A) boots on it with a generic VGA card (with the S3
Vision864 card its error screens stay black), an IDE hard disk (the board always has one: without
it, the BIOS waits about 90 seconds) and a PS/2 mouse (without it, error 8603). With a new CMOS it
reports errors 161/162 until its configuration utility (Enter at the error screen) saves once.

## Testing a chipset plugin

`tests/chipset` runs 500 random programs of port accesses (with machine resets among them) on a
chipset, once on C code and once on the plugin, and compares everything the chipset does: each
value read, each memory state it sets and each change to the caches. The OPTi 82C495 plugin is
compared with MetaPC's C code, the OPTi 82C802G plugin with 86Box's, which the test builds
unchanged from a copy in `tests/chipset/86box` (see its README). It also checks the 82C802G's port
92h and its DRAM banks (the IBM BIOS's memory sizing, for 2 to 128 MB), and how MetaPC deals with
broken plugins (`tests/chipset/plugins`). From the build folder:

```
tests/test-chipset diff opti495 500                           # the plugin against the C code
tests/test-chipset diff opti802g 500                          # the plugin against 86Box's C code
tests/test-chipset diff opti802g 500 --plugin path/to/copy.lua
tests/test-chipset port92
tests/test-chipset banks -v
tests/test-chipset load ../tests/chipset/plugins/start-fails.lua --expect c -v
```

## Writing fast plugin code

LuaJIT compiles loops into traces of machine code. Code that keeps it on the fast path:

- Keep FFI pointers and C functions in locals (`local M = pcem.bind(api.machine)`), and access
  the C state through them directly: a JIT-compiled field access is a single memory access.
- Avoid short inner loops with a varying trip count inside the hot loop; write them out when they
  are bounded.
- Do not create functions (closures) in code that runs often.
- Use `bit.band`, `bit.bor` and friends for bit operations; numbers are doubles, so mask results to
  the width of the register they stand for.
