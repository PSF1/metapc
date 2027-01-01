# The x87 against a real CPU

`x87.txt.gz` holds 37,445 tests of single x87 instructions, each with what a real CPU did:

- CPU: 12th Gen Intel Core i7-1260P, on 2027-01-01, in a virtual machine of the Windows Hypervisor Platform. The
  instructions ran on the chip itself; nothing in the results comes from an emulator.
- Made by `test-386 x87-capture FILE --core hardware` (`../test_hardware.c` and `../test_x87.c`), on x86-64 Windows with
  that feature on. It is MetaPC's own data, under MetaPC's licence (GPL v2).

It is a current chip, not a 486 or a Pentium. What a program sees of an x87 is the same since the 387, but the
transcendental instructions are more exact since the Pentium, and how far FPREM goes in one step is each chip's choice.

## Running them

```
test-386 x87 tests/cpu386/data/x87.txt.gz --core interp --cpu "Pentium:Pentium 75" --known tests/cpu386/data/known-x87.txt
```

ctest does it on both C cores and the Pentium plugin (`cpu386-*-x87`). `--all` shows every difference, and
`--list-failures` writes them as `known-x87.txt` wants them.

## The format

A line for each test:

```
NAME CODE CW MASK ULPS REGS [ST...] MEMORY > CW SW AX FULL [ST...] MEMORY
```

- `NAME`: the instruction; `CODE`: its bytes in hexadecimal, run at 10000h with a flat 32-bit code segment. An operand
  in memory is at 101000h.
- Before: the control word; the condition codes (bits of the status word) the instruction defines, which are compared;
  how many units in the last place a result may be apart; how many registers are in use, and them as doubles in
  hexadecimal, ST(0) first; the operand in memory, or `-`. The condition codes all start at 1.
- After: the control and status words, AX, a bit for each register in use (bit 0 is ST(0)), those registers as sign and
  exponent, a colon, and significand, and the operand in memory.

The chip worked with 53 bits of precision (the control words say so), as MetaPC keeps the registers as doubles.

## What is not compared

- The exception flags of the status word, which MetaPC does not keep.
- The last instruction's pointers in FNSTENV and FNSAVE, and the reserved upper half of the control, status and tag
  words there.
- Rounding of the arithmetic, FSQRT and FST m32 when the control word asks for another than to the nearest: MetaPC
  always rounds those to the nearest. Such a result may be the next number; the last line says how many were.

The differences known are in `known-x87.txt`, with their reasons.
