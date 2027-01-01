# What a real CPU does, on a floppy

A bootable floppy that runs instructions on the PC it boots on and writes what the CPU did back to the floppy. MetaPC's
CPUs are then compared with it. It is for real PCs: a 486 and a K6-2 to start with (issue #36). No DOS is needed.

| Group | Tests | What is kept |
|---|---|---|
| CPU | | CR0, whether there is an x87 and CPUID, every CPUID leaf, and some MSRs (only read) |
| Integer | 10,454 | every register, EFLAGS (the undefined flags too), the memory written and the exception |
| MMX and 3DNow! | 6,606 | the same and MM0; 1,500 numbers each for PFRCP and PFRSQRT, which a K6-2 gets from a table |
| x87 | 37,445 | the tests of `../cpu386/data/x87.txt.gz`, which are of a current CPU |
| Time | 91 | how long instructions take, by the PIT and, if there is one, the TSC |
| Opcodes | 404 | which opcodes of the 0F page the CPU has |

Groups that the CPU cannot run are left out: a 486SX has no x87, MMX or 3DNow!.

## Running it on a real PC

It needs a 386 or later with a 1.44 MB drive A: (or a Gotek), 640 KB and a VGA or monochrome card. It does not touch the hard
disk: the only drive it reads and writes is the one it booted from. It was tried on MetaPC only, until somebody runs it on a PC.

1. Make the image: `python tests/chip/chip.py image chip.img`
2. Real floppy: write the image to it with a tool that copies raw images, and leave it **without write protection**.
   Gotek: copy the image to the USB stick, as the firmware wants it, and check that the image is not read only.
3. In the BIOS Setup: drive A: is 1.44 MB 3.5", it boots from A:, and the CPU's caches are on, as they usually are. If
   the Setup shows the CPU's speed or its multiplier, write it down.
4. Boot. Each dot is a track written. At the end it says `ALL DONE`; it takes minutes, most of them for the x87.
5. Turn the PC off and read the floppy back into an image, or copy the image from the USB stick.

If it stops for more than five minutes without a new dot, take note of what the screen says (in the Opcodes the last line
is the instruction's bytes) and turn the PC off and on: the next time it leaves that group out and goes on with the
rest. What was done before is kept. To start again from nothing, write the image again.

Besides the image, what is useful to know: the CPU as its markings say (the `SX` number of an Intel one), the board, its
chipset, and the bus speed.

## Reading the results

```
test-386 chip chip.img --core interp --cpu i486:i486SX/33
test-386 chip chip.img --core interp --cpu "K6_SS7:K6-2/400" --fpu builtin --manufacturer 1
test-386 chip-x87 chip.img k6-2.txt
test-386 x87 k6-2.txt --core interp --cpu "K6_SS7:K6-2/400" --fpu builtin
```

`chip` shows what the chip is and how long its instructions take, and then runs the integer, MMX, 3DNow! and opcode tests on
a core of MetaPC and says what is different, with a summary for each instruction; `--all` shows every difference. `chip-x87`
writes the x87's tests in the format of `../cpu386/data/x87.txt.gz` (see its README.md). Times are in nanoseconds, and in the
CPU's clocks if it has a TSC; if not, in times of a NOP.

## How it is made

`chip.S` has the boot sector, the way from protected mode to the BIOS and back, and the routine that runs one case;
`chip.c` the rest. The cases are not on the floppy: `cases.h` and `../cpu386/x87_cases.h` make them, always the same, in the
floppy's program and in `test-386`. So a change in them makes the results captured before worthless: then `CASES_VERSION`
goes up. `make-chip.sh` compiles it all into `chip.bin`, which is committed: run it after a change.

The test of the floppy is to run it on MetaPC, where it has to bring back what `test-386` gives on the same core:

```
python tests/chip/chip.py metapc build/dist/bin/pcem.exe build/tests/test-386.exe
```

The differences known there are in `known-metapc.txt`.
