# Free BIOSes shipped with MetaPC

MetaPC ships these BIOS images ready to use: no machine needs ROMs MetaPC may
not distribute to run with them. They are installed with MetaPC's other files
(`bin/bios` on Windows, `share/pcem/bios` on Linux, `Contents/Resources/bios`
in the macOS bundle):

- the system BIOSes go in that folder, and the configuration dialog offers
  them in the BIOS list of every machine (of a machine made from a real
  board, those of its BIOS chip's size);
- the video BIOS goes in its `video` folder, for the "VGA (free BIOS)" card.

Each one keeps its own licence (all of them allow it to be shipped), and its
corresponding source is in the `bios` folder of MetaPC's source code, next
to the image built from it. The packages install this text and the licence
texts (`COPYING.LESSER`: LGPL 2.1; `LICENSE`: GPL 3) in `bios/licenses`.

| Image | What it is | For | Licence |
|---|---|---|---|
| `bochs/bochs-legacy-2.8-metapc.bin` (64 KB) | The Bochs 2.8 legacy BIOS (`rombios.c` built with `-DLEGACY`), patched for MetaPC | 386 and later AT machines | LGPL 2.1 or later |
| `vgabios/vgabios-metapc.bin` (32 KB) | The LGPL VGABios 0.9a of Bochs, built for plain VGA and patched for MetaPC | the "VGA (free BIOS)" card | LGPL 2.1 or later |
| `glabios/GLABIOS_0.4.2_8X.ROM` (8 KB) | GLaBIOS 0.4.2, XT 5160 build, 8088 | IBM XT and clones | GPL 3 |
| `glabios/GLABIOS_0.4.2_8T.ROM` (8 KB) | GLaBIOS 0.4.2, Turbo XT build, 8088 | Turbo XT clones | GPL 3 |
| `glabios/GLABIOS_0.4.2_8P.ROM` (8 KB) | GLaBIOS 0.4.2, PC 5150 build, 8088 (cassette) | IBM PC 5150 | GPL 3 |
| `glabios/GLABIOS_0.4.2_VX.ROM` (8 KB) | GLaBIOS 0.4.2, XT 5160 build, NEC V20 only | XT machines with a V20 | GPL 3 |
| `8088_bios/bios-xt.bin` (16 KB) | Sergey Kiselev's 8088 BIOS 1.0.1, IBM XT build | IBM XT and clones | GPL 3 |

These images are separate programs that MetaPC loads into the emulated
machine, the way it loads a disk image: MetaPC's GPL 2 does not cover them,
and theirs do not cover MetaPC.

## Bochs legacy BIOS (`bochs/`)

From the Bochs 2.8 source release (`bochs-2.8.tar.gz`, `bios/`): `rombios.c`,
`rombios.h`, `apmbios.S` and `biossums.c`, Copyright 2001-2023 The Bochs
Project, LGPL 2.1 or later (`COPYING.LESSER`). It is the BIOS Bochs builds as
`BIOS-bochs-legacy`: 64 KB, no PCI, no ACPI, and its code needs a 386.

MetaPC's changes (`rombios-metapc.patch`, already applied to `rombios.c`)
make it run on real AT hardware, which MetaPC emulates and Bochs does not
quite:

- The diskette services seek to the cylinder before they read, write or
  format a track. A real floppy controller reads the track its heads are on
  and reports a wrong cylinder; Bochs's own controller moves the heads by
  itself, so the original BIOS never seeks.
- POST programs PIT counter 1 for the DRAM refresh request (mode 2, count 18:
  15 us), as an AT BIOS does. Port 61h bit 4 toggles with it, and DOS
  programs time short delays on it.
- POST puts the diskette controller in reset (DOR = 0), as an AT BIOS does.
  The original BIOS resets the controller only when DOR bit 2 is clear, and
  Ctrl+Alt+Del jumps to POST even in the middle of a diskette operation: the
  controller kept that operation's result and the boot hung.
- POST programs PIT counter 2 as a square wave (mode 3, count 0533h, about
  900 Hz), as a BIOS that beeps leaves it. The original BIOS never programs
  it, so its output stayed low and programs that drive the speaker with port
  61h bit 1 alone (the gate, bit 0, off) were silent: the ZX Spectrum
  emulators of the time, for example.
- The diskette services find the data rate of the disk (READ ID at each rate
  of the drive) and set it in port 3F7h, with two steps a cylinder for a 40
  track disk in a 1.2 MB drive. The original BIOS never sets the rate,
  because Bochs's controller reads any disk at any rate: on MetaPC only 1.2
  and 1.44 MB disks were read.
- The ATA driver waits for the drive to finish a write before it looks at the
  status. The original BIOS found it still busy and said that the write had
  failed.

The BIOS has no SETUP: like in Bochs, it reads the drive types, the memory
size and the boot order from the CMOS (0x10 diskette types, 0x12 hard disk
types, 0x15-0x18 and 0x30-0x31 memory, 0x3D boot devices: 1 diskette, 2 hard
disk, 3 CD-ROM). A machine using it needs those bytes set, the first time,
for example with the MCP server's `write_cmos`.

## VGABios (`vgabios/`)

From the LGPL VGABios repository (github.com/bochs-emu/VGABIOS, tag
`v0_9a`, `vgabios/`): `vgabios.c`, `vgabios.h`, `vgafonts.h`,
`vgatables.h`, `vbe.h` and `biossums.c`, Copyright 2001-2024 the LGPL
VGABios developers Team, LGPL 2.1 or later (`COPYING.LESSER`).

It is built without the VBE extension (`-DVBE`) and the PCI header
(`-DPCIBIOS`) that `VGABIOS-lgpl-latest.bin` has: VBE drives Bochs's own
display device, which a VGA does not have, and the smaller build fits the
32 KB a VGA card maps at C0000h. MetaPC's changes (`vgabios-metapc.patch`,
already applied):

- Text modes 0-3 come in 200 lines (8x8 font, 8-dot characters, double
  scanned) when a program asks for them with INT 10h AH=12h BL=30h AL=00h,
  and the choice stays for later mode sets, as on IBM's VGA. The original
  had no 200-line parameters and always set 400 lines.

## GLaBIOS (`glabios/`)

GLaBIOS 0.4.2 (github.com/640-KB/GLaBIOS), Copyright 2022-2026 640KB and
contributors, GPL 3 (`LICENSE`). The ROMs are the release builds of tag
`v0.4.2`, unchanged; `src/` is the source of that tag (`GLABIOS.ASM`, built
with MASM: `MAKE.BAT`, with the architecture and CPU of each build given as
`ARCH_TYPE` and `CPU_TYPE`, the two letters of the file name, and the
`gla2rom` tool).

## Sergey Kiselev's 8088 BIOS (`8088_bios/`)

8088 BIOS 1.0.1 (github.com/skiselev/8088_bios), Copyright 2010-2025 Sergey
Kiselev and contributors, GPL 3 (`LICENSE`, upstream `README-upstream.md`).
`bios-xt.bin` is the IBM XT build of tag `v1.0.1`, unchanged; `src/` and
`CMakeLists.txt` are the source of that tag (built with NASM).

## Building

The Bochs BIOS and the VGABios are built with dev86 (`bcc-cc1`, `as86`) and
gcc as the C preprocessor: `bochs/build.sh` and `vgabios/build.sh` rebuild
the images here, the same bytes. dev86 built for 64-bit Windows needs some
care: its `as86` and `bcc-cc1` keep pointers in `long` variables (32 bits on
Windows), so they must be linked to run below 4 GB
(`-Wl,--disable-high-entropy-va -Wl,--disable-dynamicbase`), and `bcc-cc1`
must get LF line ends (it reads its input in text mode).

GLaBIOS and the 8088 BIOS are shipped as their authors released them; see
their own build instructions.
