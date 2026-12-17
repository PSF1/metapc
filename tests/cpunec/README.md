# Tests for the NEC V20/V30 core

The C plugin `plugins/cpu/nec` runs a CPU PCem has no C core for, so it cannot be checked against one
as the 808x plugin is. It is checked instead against tests captured from a real chip.

## The tests from a real chip: `data/`

`data/v20/` holds tests from the [SingleStepTests V20 suite](https://github.com/SingleStepTests/v20)
(v1 native mode, captured from a NEC V20 by Daniel Balsom): the first 200 tests of every opcode
file, 72,000 in all, NEC's own instructions (TEST1/CLR1/SET1/NOT1, ADD4S/SUB4S/CMP4S, ROL4/ROR4,
INS/EXT, REPC/REPNC) and the V20's undefined opcodes among them. The suite is © Daniel Balsom, under
the MIT licence (`data/v20/LICENSE`). The files here are a selection of its tests, changed as
described below; the original suite is at the link above.

[`make-tests.py`](make-tests.py) builds `data/` from the suite's binary files (`*.MOO.gz`, from
`v20/v1_native_binary`, with the `metadata.json` of `v20/v1_native`):

```
python3 tests/cpunec/make-tests.py path/to/v20/files 200
```

In the files it writes, the bus cycle (CYCL) and prefetch queue (QUEU) chunks are left out, to keep
them small: the core's clock counts are approximate. The final state gets an RMSK chunk with the
flags the instruction leaves undefined (from the suite's `metadata.json`), and an MMSK chunk (not
part of the MOO format; readers skip it) with the undefined flags a divide error pushes on the
stack.

The clock counts in `nec.c` were taken from the full suite's cycle chunks: for each instruction,
the most common count of the tests that start with a full prefetch queue, and for the repeated
ones (REP string instructions, shifts, ENTER, the BCD strings) a straight-line fit of the count
against the number of repetitions.

## Running them

`test-nec` (built with the other tests when C plugins are on) runs every test on the V20 and on
the V30 (the 8-bit and the 16-bit bus), and compares the registers (less the undefined flags) and
every memory byte the test lists.

```
tests/test-nec ../tests/cpunec/data              # all of them
tests/test-nec ../tests/cpunec/data --cpu V20 --only v20/0F20 -v
tests/test-nec scenarios                         # interrupts, HLT, REP, 8080 emulation mode
tests/test-nec fuzz 50                           # random code with interrupts: no core failure
tests/test-nec bench 300 8088 V20/8              # speed of a fixed program
tests/test-nec cpm PROGRAM.COM                   # an 8080 CP/M program in emulation mode
tests/test-nec probe80 PROBE80.COM --expect x86  # the 8080 flags (probe80/)
```

`--plugin DIR` runs another copy of the plugin (its folder). The scenarios check what single instructions
cannot show: the NEC detection by MUL and ZF, AAM 0, XLAT on D6, a REP string instruction
interrupted and resumed from its first prefix, REPC on CMPS/SCAS and on MOVS, HLT left on an
interrupt request with IF clear, the interrupt shadow of STI and MOV SS, the single-step trap, and
the 8080 emulation mode: BRKEM and RETEM, POPF unable to change MD before BRKEM, CALLN to a native
routine and IRET back, a hardware interrupt run in native mode, and a run of 8080 instructions.

## 8080 emulation mode

The suite has no tests for the 8080 emulation mode yet (its README plans them). The scenarios
above cover the mode switches; the 8080 instructions themselves can be checked with the classic
8080 test programs for CP/M, which `test-nec cpm` runs (BDOS functions 2 and 9 print; a jump to 0
ends the program). They are not part of MetaPC. With `#define AC_8080 1` in `nec.c` (the 8080's own
auxiliary carry after subtractions and ANA, and the 8080's DAA), the Microcosm TST8080, 8080PRE,
SuperSoft CPUTEST and the 8080 instruction exerciser 8080EXM all pass; with the default (`0`,
the V20's x86 AF and DAA), TST8080 and 8080PRE pass and only the tests that look at AC or DAA fail.
What a real V20 does there is not known yet: [`probe80/`](probe80/README.md) holds a DOS
program that records it on a real chip, and the checker that compares its file with both models.

`NEC_TRACE=N` prints the 8080 registers before each of the first N 8080 instructions of a `cpm`
run, to compare the core with another 8080 emulator line by line.
