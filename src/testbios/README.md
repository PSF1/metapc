# MetaPC test BIOS

`metapc-test-bios.bin` is a 64 KB system ROM written for MetaPC (GPL v2,
source in `testbios.S`). Any machine can boot it as its BIOS: it checks the
CPU the machine runs on, showing each step on the screen. It is not a PC
BIOS: it offers no BIOS services and boots no disk. It exists so CPU cores,
the C plugins among them, can be tested in a whole emulated machine without
ROMs MetaPC may not ship.

MetaPC installs it with its other files (`bin/bios` on Windows,
`share/pcem/bios` on Linux, `Contents/Resources/bios` in the macOS bundle),
and the configuration dialog offers it in the BIOS list of every machine.
The screen needs no ROM either: without IBM's character ROM (`mda.rom`), CGA
and MDA cards draw MetaPC's own font (`src/video/vid_metapc_font.c`).

## What it checks

- The CPU class: 8086/8088, 80186/V20 (it runs 186 instructions), 80286, 386
  or later, CPUID (vendor, features), an FPU, MMX, 3DNow!.
- The timer: IRQ 0 from the PIT through the PIC (one PIC on an XT, two on
  an AT), and HLT woken by it.
- 8086 instructions: arithmetic, logic, shifts and rotates, multiply and
  divide, BCD, conversions, strings, far pointers, calls and software
  interrupts, flags through the stack, every conditional jump, loops and
  self-modifying code. Every CPU runs this part.
- On 186 and later: PUSHA/POPA, ENTER/LEAVE, IMUL with an immediate,
  shifts by an immediate, PUSH immediate, BOUND.
- On 386 and later, with the internal cache turned on first (CR0.CD and NW
  clear: MetaPC's recompiler only interprets while it is off): 32-bit code
  in real mode (double shifts, bit scans and tests, SETcc, 32-bit divides
  and addressing), the FPU (arithmetic, square root, rounding modes, FIST
  of a number that does not fit, FPREM, BCD), MMX and 3DNow! when CPUID
  says so, and protected mode with paging: integer work on paged memory,
  one page seen at two linear addresses, a remapped page after a CR3
  reload, self-modifying code, #DE, #UD, #GP and #PF (error codes, CR2),
  the timer interrupt through the IDT, and back to real mode.

Each part hashes what it computed: registers, memory and only the flags the
instructions define, so every correct CPU of a class gives the same hash.
The hashes MetaPC's built-in cores give are in `testbios.S` (`expect_*`):
the screen shows OK or FAIL for each part, and `ALL TESTS PASSED` at the
end. The 8086 part gives the same hash on the 8088, the 80188, the V20 and
the K6-2; the 186 part the same on the 80188, the V20 and the K6-2.

## Programs run once done

When its checks are done the BIOS waits, interrupts off, for a test to put
a program in RAM: the far pointer at 0000:07F0 and 1 in the word at
0000:07F4. It calls the program with DS = SS = 0 and sets the word to 2
when it returns; then it waits for the next one. The program may unmask
IRQ 0: the PIT still ticks at 1 kHz and the BIOS's routine counts the ticks
at 0000:060E. `tests/machine/audio_inputs.py` runs its recording driver
this way, `tests/machine/agp_machines.py` its 32-bit register accesses
(`mmio32.S`).

## Results in memory

At 0000:0600 (what `tests/machine/cplugin_machines.py` reads):

| Offset | Size | |
|---|---|---|
| 0 | 4 | `MPCT` |
| 4 | 2 | version (1) |
| 6 | 2 | status: 0 running, 1 passed, 2 failed |
| 8 | 2 | CPU class: 0 8086, 1 186, 2 286, 3 386 or later |
| 10 | 2 | failures |
| 12 | 2 | last POST code (also sent to port 80h) |
| 14 | 2 | timer ticks seen |
| 16 | 2 | unexpected interrupts |
| 20 | 4 each | hashes: 8086, 186, 386, FPU, MMX, 3DNow!, protected mode |
| 48 | 12 | CPUID vendor |
| 60 | 4 | CPUID features (EDX) |
| 64 | 4 | CPUID extended features (EDX) |

For finding where two cores part: every value hashed goes to a log at
6000:0000 (the first 32767), so the logs of two machines can be compared
value by value; 05F0h holds the last POST code and 05F1h the one before the
last reset, as a reset clears the results.

## Building

`make-testbios.sh` assembles `testbios.S` with GNU as and objcopy into
`metapc-test-bios.bin`, which is committed. `.arch` directives keep each
part to its CPU's instructions (the 8086 part assembles as `.arch i8086`).
When a change to the code changes a hash on purpose, run the machine test
and put the built-in cores' new hashes in `expect_*`.
