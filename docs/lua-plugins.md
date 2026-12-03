# Lua component plugins

A component plugin is a plain-text `.lua` file that provides one part of the emulated machine.
MetaPC runs it with [LuaJIT](https://luajit.org/), which compiles the hot code to machine code
while the emulator runs, and gives it direct access to the emulator's state through the
[LuaJIT FFI](https://luajit.org/ext_ffi.html).

The plugins that ship with MetaPC are [`plugins/lua/808x.lua`](../plugins/lua/808x.lua) (the
8088/8086 CPU, the reference example), [`plugins/lua/186.lua`](../plugins/lua/186.lua) (the
80186/80188, a CPU PCem has no C core for; see [below](#the-80186-and-80188)),
[`plugins/lua/nec.lua`](../plugins/lua/nec.lua) (the NEC V20/V30, with their 8080 emulation mode;
see [below](#the-nec-v20-and-v30)) and [`plugins/lua/k6.lua`](../plugins/lua/k6.lua) (the K6-2+, shipped switched off), and
[`plugins/lua/opti495.lua`](../plugins/lua/opti495.lua) (the OPTi 82C495 chipset of the AMI 386DX and
MR 386DX machines, the first chipset plugin) and [`plugins/lua/opti802g.lua`](../plugins/lua/opti802g.lua)
(the OPTi 82C802G, a chipset PCem has no C code for; see [below](#the-opti-82c802g)).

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

## The NEC V20 and V30

[`plugins/lua/nec.lua`](../plugins/lua/nec.lua) adds the NEC V20 and V30, the chips sold to
replace the 8088 and the 8086 in a PC. It defines the CPU types `V20` (set up like the 8088: 8-bit
bus) and `V30` (like the 8086: 16-bit bus), and adds the models `V20/8`, `V20/10`, `V20/12` and
`V20/16` to the 8088 machines' CPU list and `V30/8` ... `V30/16` to the 8086 machines'. The
Amstrad PC1512, which has a CPU list of its own (only its 8086 at 8 MHz), gets `V30/8`.

It runs the V20's native instruction set: the 8086's, the ones the 80186 added, and NEC's own (bit
instructions TEST1/CLR1/SET1/NOT1, the packed BCD strings ADD4S/SUB4S/CMP4S, ROL4/ROR4, the bit
fields INS/EXT, the REPC/REPNC prefixes), with the V20's own behaviour where it differs from Intel's:
no invalid opcode exception, shift counts not masked, no POP CS, D6 runs XLAT, AAD ignores its
immediate, AAM by 0 sets AH to FFh, MUL leaves ZF alone (CPU detection programs tell a NEC chip by
it), HLT is left on an interrupt request even with IF clear.

It also runs the **8080 emulation mode**: BRKEM starts 8080 code, which runs with the 8080's
registers in AL, CX, DX, BX and BP (A, BC, DE, HL, SP), its code in the CS segment and its data and
stack in the DS segment; CALLN calls a native routine, RETEM goes back to native mode, and
interrupts run their handlers in native mode and return to emulation. The mode flag (MD) is kept
write-protected until BRKEM, as NEC documents. A CP/M-80 emulator for the PC that uses the V20 (as
22NICE or V2080) can run on it.

**Warnings** (the plugin also writes them to the machine's log when it loads):

- **The timings are approximate.** The clock counts are those measured on a real V20 (the cycle
  counts in the SingleStepTests suite), applied through the prefetch queue and bus model of PCem's
  8088 core; the V30's are the V20's less what its 16-bit bus saves. The 8080 instructions take
  the 8080's clock counts.
- **The 8080 emulation mode is not yet checked against a real chip** (there are no captured tests
  for it yet). It follows NEC's manuals and the 8080. One open point: the auxiliary carry after
  8080 subtractions and ANA, and DAA, which are the V20's x86 ones by default (`AC_8080` at the
  top of `nec.lua` switches to the 8080's, with which the 8080 instruction exerciser passes).
- Forms the real chip hangs on or runs erratically (BOUND, LES, LDS and far CALL/JMP with a
  register operand, FE /2-/7, 8F with a reg field other than 0) run in a plausible way instead.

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
```

The NEC V20/V30 core is tested the same way, by `tests/cpunec` (see
[`tests/cpunec/README.md`](../tests/cpunec/README.md)): 72,000 tests captured from a real V20 (the
[SingleStepTests](https://github.com/SingleStepTests/v20) V20 suite, every opcode, NEC's own
among them) on both the V20 and the V30, scenarios (interrupts, HLT, REP prefixes, and the 8080
emulation mode), random code, and a runner for 8080 CP/M test programs:

```
tests/test-nec ../tests/cpunec/data              # the tests from a real chip
tests/test-nec scenarios                         # interrupts, HLT, REP, 8080 emulation mode
tests/test-nec fuzz 50                           # random code: the core never fails
tests/test-nec cpm TST8080.COM                   # an 8080 CP/M program, in emulation mode
``` `diff` reports the first step at which the cores part, and
`tests/test-808x trace INDEX --core c|lua` prints the state after every step of one program to find
the instruction.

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

- Keep FFI pointers and C functions in locals (`local R = S.regs`), and access the C state
  through them directly: a JIT-compiled field access is a single memory access. For a single
  field read often, keep a pointer to it (`field()` in `808x.lua`).
- Avoid short inner loops with a varying trip count inside the hot loop; write them out when they
  are bounded (see `FETCHADD` in `808x.lua`).
- Do not create functions (closures) in code that runs often.
- Use `bit.band`, `bit.bor` and friends for bit operations; numbers are doubles, so mask results to
  the width of the register they stand for.
