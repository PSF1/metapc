# Intel 80186/80188 CPU core (C plugin)

This plugin adds the Intel 80186 and 80188 to MetaPC: the models "80186/8"
... "80186/16" in the 8086 CPU list and "80188/8" ... "80188/16" in the 8088
one, as two new CPU types (80186, 80188) that the rest of MetaPC sets up like
an 8086 and an 8088. PCem has no core for them; this one is built on PCem's
8088/8086 core (its prefetch queue and bus and timer bookkeeping) and follows
the 80186/80188 as Intel documents it and as the SingleStepTests suites
captured from real chips show it.

MetaPC compiles it with TinyCC (libtcc) when a machine with one of these CPUs
starts; nothing has to be built by hand. Edit `186.c` and restart the machine
to try a change. Set `enabled = 0` in `plugin.ini` to leave the plugin out
(the models are then not offered).

## Warnings

These are also written to the machine's log when the plugin loads.

- **Timings are approximate**: the clock counts are the Intel datasheet's
  (272430-002), put into the bus and prefetch model of PCem's 808x core.
  Programs run at about the right speed, not cycle for cycle as on the chip.
- **The integrated peripherals are not emulated** (DMA, timers, interrupt
  controller, chip selects): on a PC they would fight with the PC's own
  8237, 8253 and 8259. Only their register block (I/O FF00h-FFFFh after
  reset) is there and reads back what was written; the relocation register
  moves it within the I/O space and sets the ESC trap bit, which works.
  Moving the block into memory space is not supported.
- **Undocumented corners** (FE /2-/6, far CALL/JMP through a register,
  BOUND/LEA/LES/LDS with a register operand, D0-D3 /6) raise the invalid
  opcode exception.

`186.c` explains the instruction set and lists its sources.

## Credits

Built on `src/cpu/808x.c`, the 8088/8086 core of PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.
Contributors to src/cpu/808x.c: Michael J. Manley, Josep Maria Antolín Segura.

80186/80188 core and MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## Tests

`tests/cpu186` (`test-186`, see its README.md): the SingleStepTests 8086 and
V20 tests that hold for the 80186, run on the 80186 and the 80188;
scenarios (interrupted REP, HLT, interrupt shadows, traps, the peripheral
block); and random code with interrupts, which must never fail.

The plugin was translated from MetaPC's earlier Lua version of this core
(`plugins/lua/186.lua`, removed in December 2026) and behaves the same: on `test-186 fuzz 50` both run
exactly the same number of instructions.
