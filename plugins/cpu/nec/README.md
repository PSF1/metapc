# NEC V20/V30 CPU core (C plugin)

This plugin adds the NEC V20 (uPD70108) and V30 (uPD70116), the chips sold to
replace the 8088 and the 8086 in a PC or XT. PCem has no core for them. MetaPC
compiles the plugin with TinyCC (libtcc) when a machine with one of these CPUs
starts; nothing has to be built by hand. Edit `nec.c` and restart the machine
to try a change. Set `enabled = 0` in `plugin.ini` to leave the plugin out (the
V20 and V30 models are then not offered).

The plugin adds two CPU types, V20 (set up like an 8088: 8-bit bus, 4-byte
prefetch queue) and V30 (like an 8086: 16-bit bus, 6-byte queue), and these
models:

- `V20/8`, `V20/10`, `V20/12`, `V20/16` in the 8088 CPU list;
- `V30/8`, `V30/10`, `V30/12`, `V30/16` in the 8086 list;
- `V30/8` in the Amstrad PC1512's own list.

A machine's configuration names its CPU by its place in the list, so the
models in `plugin.ini` must stay in their order.

What runs: the 8086 instructions, the ones the 80186 added, and NEC's own
(TEST1, CLR1, SET1, NOT1, ADD4S, SUB4S, CMP4S, ROL4, ROR4, INS, EXT, REPC,
REPNC, BRKEM), with the V20's quirks (no invalid opcode exception, shift counts
not masked, AAM by 0, MUL leaving ZF alone, HLT left on an interrupt request
even with IF clear), and the 8080 emulation mode (BRKEM, CALLN, RETEM, the MD
flag). See the top of `nec.c` for the details.

## Credits

Built on the 80186/80188 plugin (`plugins/cpu/186`), itself built on
`src/cpu/808x.c`, the 8088/8086 core of PCem: the prefetch queue and the bus
and timer bookkeeping come from there.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.
Contributors to src/cpu/808x.c: Michael J. Manley, Josep Maria Antolín Segura.

V20/V30 core and MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## Warnings

These are also written to the machine's log when the plugin loads.

- **Timings are approximate.** The clock counts are those measured on a real
  V20 in the SingleStepTests suite (an instruction run from a full queue),
  put into the bus and prefetch model of 808x.c. The V30's are the V20's less
  4 clocks for each word that goes over its 16-bit bus. Programs run at about
  the right speed, not cycle for cycle. The 8080 instructions take the 8080's
  own clock counts.
- **The 8080 emulation mode is not checked against a real chip.** It follows
  NEC's manuals and the 8080's documented behaviour. By default the 8080 flags
  come from the V20's x86 ALU (AF after a subtraction is a borrow; DAA is the
  x86 one). `#define AC_8080 1` at the top of `nec.c` switches AF and DAA to
  the 8080's own. The V20's decoded microcode leans to the default: its 8080
  instructions use the same ALU operations as the native ones (issue #24).
- **Undocumented corners** that hang the real chip or run erratically on it
  (BOUND, LES, LDS and far CALL/JMP with a register operand, FE /2-/7, 8F with
  a reg field other than 0) run in a plausible way, not as on the chip.

## Sources

- NEC, "16-bit V Series Instructions" user's manual (U11301EJ5V0UM00), and the
  uPD70108 (V20) data sheet.
- The [SingleStepTests V20 suite](https://github.com/SingleStepTests/v20)
  (MIT licence, Daniel Balsom), captured from a NEC V20.
- Daniel Balsom, "Exploring the NEC V20 CPU" (MartyPC blog, 2024):
  https://martypc.blogspot.com/2024/05/exploring-nec-v20-cpu.html
- For the 8080 emulation mode, the classic 8080 CP/M test programs (TST8080,
  8080PRE, 8080EXM, CPUTEST, as gathered in https://github.com/superzazu/8080);
  they are not part of MetaPC.

## Tests

`tests/cpunec` (`test-nec`, built with the other tests when C plugins are on)
runs the core on tests from the SingleStepTests V20 suite, on the V20 and the
V30, and on scenarios (interrupts, HLT, interrupted REP, 8080 emulation mode),
random programs, a speed benchmark, and 8080 CP/M programs. See
`tests/cpunec/README.md`.
