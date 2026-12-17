# PROBE80: the flags of the V20/V30 8080 emulation mode

How a real NEC V20 or V30 sets the auxiliary carry (AC) and runs DAA in its 8080 emulation mode
is not documented, and no test results from a real chip are known (issue #24). `plugins/cpu/nec`
can do either: with `#define AC_8080 0` (the default) the 8080 instructions take the flags of
the V20's own x86 ALU, with `1` the 8080's. `PROBE80.COM` is a DOS program that records what a
real chip does, so that the question can be settled.

The V20's decoded microcode ([dbalsom/x86_microcode](https://github.com/dbalsom/x86_microcode/tree/main/v20),
`v20_disassembly.txt` lines 380-39E against 000 and 010) leans to the x86 model: the 8080 ALU
instructions, INR, DCR and DAA use the same ALU operations (`XI`, `INC`, `DEC`, `ADJD`) and the
same flag write as the native ones, and none of the ALU operations is 8080-only. Whether the
wired flag logic looks at the mode flag the microcode cannot show, so a real chip is still needed.

## Running it on a real chip

Copy `PROBE80.COM` to a PC with a NEC V20 or V30, under DOS, to a writable disk with about
700 KB free, and run it:

```
A:\>PROBE80
PROBE80: the flags of a NEC V20/V30 in 8080 emulation mode, to PROBE80.BIN
............................
Done.
```

It refuses to run on anything but a NEC V-series chip (it tells them apart by opcode D6). It
takes a few seconds per dot on a 4.77 MHz machine. Then compare the file it wrote with the two
models:

```
tests/test-nec probe80 PROBE80.BIN
```

Every pass (one 8080 instruction with given flags in) says which model it matches: `x86`,
`8080`, `both` (the models agree there), or `neither`, with the first input that differs. The
file from a real chip is then worth keeping here as the reference, with the chip it came from
(V20 or V30, its marking).

## What it runs

The program enters the 8080 emulation mode with BRKEM (through vector 61h, put back when it
ends), runs the probe and comes back with RETEM, once per pass, and writes the results after
each. The probe sets A and the flags with POP PSW, runs the instruction under test and keeps the
flags (PUSH PSW), and A for the one-operand instructions:

- ADD, ADC, SUB, SBB, ANA, XRA, ORA, CMP B over every A and B (ADC and SBB with the carry
  clear and set; the logical ones with AC and the carry set, to see whether they clear them),
- INR A and DCR A over every A, with the flags clear and with AC and the carry set,
- DAA over every A with each combination of AC and the carry.

`make-probe80.py` builds `PROBE80.COM` (it assembles the program by hand, so no assembler is
needed) and describes the file format; the passes are listed in the file's header, so the
checker does not depend on the script. `test-nec probe80 PROBE80.COM` runs it on the core
itself, with the few DOS functions it uses, and the `cpunec-probe80` test checks that the core
matches the model `AC_8080` selects.
