# Tests for the 80186/80188 core

The C plugin `plugins/cpu/186` runs a CPU PCem has no C core for, so it cannot be checked against
one as the 808x and K6-2 plugins are. It is checked instead against tests captured from real chips.

## The tests from real chips: `data/`

There is no published test suite for the 80186 yet, so `data/` holds the parts of two
hardware-generated suites by Daniel Balsom that hold for the 80186:

- `data/8086/`: from the [SingleStepTests 8086 suite](https://github.com/SingleStepTests/8086)
  (v1, captured from an Intel P80C86A-2), every instruction the 80186 runs the same way as the
  8086. 200 tests per opcode file, 59,600 in all.
- `data/v20/`: from the [SingleStepTests V20 suite](https://github.com/SingleStepTests/v20) (v1
  native mode, captured from a NEC V20), the instructions the 80186 added and the V20 has too:
  PUSHA, POPA, BOUND, PUSH imm, IMUL imm, INS, OUTS, shifts and rotates by an immediate, ENTER and
  LEAVE. 200 tests per opcode file, 5,400 in all.

Both suites are © Daniel Balsom, under the MIT licence (`data/8086/LICENSE`, `data/v20/LICENSE`).
The files here are a selection of their tests, changed as described below; the original suites
are at the links above.

[`make-tests.py`](make-tests.py) builds `data/` from the suites' binary files (`*.MOO.gz`, from
`8086/v1_binary` and `v20/v1_native_binary`, with the `metadata.json` of `8086/v1` and
`v20/v1_native`):

```
python3 tests/cpu186/make-tests.py path/to/8086/files path/to/v20/files 200
```

It leaves out what does not hold for the 80186, each time for a reason Intel documents (80186/80188
Hardware Reference Manual, appendix A) or one the V20 suite documents:

- 8086 opcodes the 80186 runs differently: 0F (POP CS; invalid on the 80186), 60-6F (aliases of
  the conditional jumps; 80186 instructions or invalid opcodes), C0, C1, C8, C9 (aliases of RET
  and RETF; 80186 instructions), F1 and FF /7 (aliases; invalid opcodes), and D0-D3 /6 (SETMO,
  undocumented);
- shift counts of 32 or more (the 80186 masks them to 5 bits);
- a REP prefix on MUL/IMUL/DIV/IDIV (an 8086 microcode quirk);
- word accesses at offset FFFFh (the 8086 wraps to offset 0, the 80186 goes on to 10000h);
- IDIV quotients of 80h and 8000h (a divide error on the 8086 only);
- port accesses to FF00h-FFFFh (the 80186's peripheral control block);
- V20 tests with the REPC/REPNC prefixes (V20 only).

In the files it writes, the bus cycle (CYCL) and prefetch queue (QUEU) chunks are left out: the
80186's cycles are not the 8086's or the V20's. The final state gets an RMSK chunk with the flags
the instruction leaves undefined (from the suites' `metadata.json`), and an MMSK chunk (not part of
the MOO format; readers skip it) with the undefined flags an exception pushes on the stack.

## Running them

`test-186` (built with the other tests when C plugins are on, `PCEM_TINYCC`) runs every test on the 80186 and
on the 80188, and compares the registers (less the undefined flags) and every memory byte the test
lists. Cycle counts are not compared: the core's are approximate (from Intel's data sheet).

```
tests/test-186 ../tests/cpu186/data              # all of them
tests/test-186 ../tests/cpu186/data --cpu 80188 --only 8086/F6 -v
tests/test-186 scenarios                         # interrupts, HLT, traps, the peripheral block
tests/test-186 fuzz 50                           # random code with interrupts: no core failure
tests/test-186 bench 300 8088 80188/16           # speed of a fixed program (any C plugin, with --plugin)
```

`--plugin DIR` runs another copy of the plugin (a directory with its `plugin.ini`), as
`bench 300 8088 8088/16 --plugin plugins/cpu/808x` runs the 8088 plugin. The scenarios check what single instructions
cannot show: a REP string instruction interrupted and resumed from its first prefix, HLT woken by
an interrupt, the interrupt shadow of STI and MOV SS, the single-step trap, the return addresses
of the exceptions, the peripheral control block (read back, relocation, ESC trap), and that the
80188's 8-bit bus makes it slower than the 80186.
