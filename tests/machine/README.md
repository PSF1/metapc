# C CPU plugins in emulated machines

`cplugin_machines.py` boots whole machines on the C CPU plugins and on
MetaPC's built-in cores and compares them. It needs no ROM: each machine
boots the MetaPC test BIOS (`src/testbios`) as its custom BIOS and shows its
screen in MetaPC's own font.

```
python tests/machine/cplugin_machines.py build/dist/bin/pcem.exe
python tests/machine/cplugin_machines.py build/dist/bin/pcem.exe --only k6 --keep
```

The executable must be an installed MetaPC (`ninja -C build install`), so it
finds its C plugins, their SDK and TinyCC's files. Each machine runs from a
folder of its own (a temporary one, or `--work DIR`): its configuration,
log, NVR and screen. The script drives it through the MCP server
(`--mcp --mcp-paused`) at unlimited speed, so a window opens for a few
seconds per machine.

GitHub Actions (`.github/workflows/build.yml`) runs it after every build on
Linux (under Xvfb) and Windows, x86-64 and ARM64, and on macOS ARM64, on the
package just made (AppImage, zip), unpacked, not on the build tree: it is the
release check, so a package that cannot start is neither uploaded nor
published. MetaPC gets 2 minutes to answer each request, then it is killed
(a missing library can stop it on a message box). When it fails, the
machines' folders are kept as an artifact.

| Machine | CPU | Core | Compared with |
|---|---|---|---|
| `ref-8088` | IBM XT, 8088/8 | built-in | the BIOS's own expected hashes |
| `ref-NAME` | as `NAME` below | built-in dynarec | the same |
| `386` | AMI 386DX, i386DX/33, 387 | plugin 386 | `ref-386`, every part it has |
| `cx486dlc` | AMI 386DX, Cx486DLC/33, 387 | plugin cyrix | `ref-cx486dlc`, the same |
| `486` | AMI 486, i486DX2/66 | plugin 486 | `ref-486`, the same |
| `am486` | AMI 486, Am486DX4/120 | plugin 486 | `ref-am486`, the same |
| `cx5x86` | AMI 486, Cx5x86/133 | plugin cyrix | `ref-cx5x86`, the same |
| `pentium` | FIC VA-503+, Pentium MMX 233 | plugin pentium | `ref-pentium`, the same |
| `k6` | FIC VA-503+, K6-2/300 | plugin k6 | `ref-k6`, the same |
| `winchip` | FIC VA-503+, WinChip 2/240 | plugin winchip | `ref-winchip`, the same |
| `6x86` | FIC VA-503+, 6x86MX-PR233 | plugin cyrix | `ref-6x86`, the same |
| `pentiumpro` | Intel VS440FX, Pentium Pro 200 | plugin p6 | `ref-pentiumpro`, the same |
| `pentium2` | Gigabyte GA-686BX, Pentium II/450 | plugin p6 | `ref-pentium2`, the same |
| `cyrix3` | Gigabyte GA-686BX, Cyrix III/500 | plugin winchip | `ref-cyrix3`, the same |
| `8088` | IBM XT, 8088/8 | plugin 808x | `ref-8088` |
| `80188` | IBM XT, 80188/8 | plugin 186 | 8086 part: `ref-8088`; 186 part: `ref-k6` |
| `v20` | IBM XT, V20/8 | plugin nec | the same |
| `486-nodynarec` | as `486`, "Dynamic recompiler" off | plugin 486 | `ref-486`, the same |

A plugin runs its CPU whatever the machine's settings: `486-nodynarec` has
the recompiler box off and must still run on the 486 plugin, which then
interprets, as the built-in core would.

The test BIOS turns the 486's internal cache on (CR0.CD and NW clear) before
its 386 parts, so the recompiler runs them compiled: while the cache is off
it only interprets.

The built-in core runs a reference machine because the test puts a
`plugin.ini` with `enabled = 0` in that machine's own plugin folder, which
turns the installed plugin of that name off. The script also checks the log
to confirm the plugin was compiled and no other CPU plugin was, or that no
CPU plugin was (chipset plugins may run on any of them). A machine fails
when its CPU is not the one asked for, the BIOS does not finish, reports a
failure (unexpected interrupts included), or a hash differs.

The first runs found these bugs, all fixed in the built-in cores and in
the plugins' copies:

- `trap`, a local in the 808x plugin, was also the name of one of MetaPC's
  variables (`c-exports.h`), which crashed every machine with an 8088.
- 808x: RCL/RCR word by CL left the wrong CF; IDIV r8 took AX as unsigned;
  IMUL r8 set CF/OF whenever AH was not 0; AAM/AAD set SF/ZF/PF from AX;
  ADC/SBB left the carry in out of AF.
- 386 cores: AAM/AAD set SF/ZF/PF from AX; ADC's AF was wrong when the
  second operand's low nibble was F and a carry came in.

To find where two machines part, compare the BIOS's hash logs (see
`src/testbios/README.md`).

# The cassette recorder through the sound cards' inputs

`audio_inputs.py` checks that what plays on the cassette recorder reaches
each input a machine has: it boots the test BIOS with one card and the
recorder plugged into one input (`[Audio connections]`), plays a WAV it
makes (a 440 Hz square wave), programs the card's recording through its
ports as a driver would, and reads what came in.

```
python tests/machine/audio_inputs.py build/dist/bin/pcem.exe
python tests/machine/audio_inputs.py build/dist/bin/pcem.exe --only wss-line gus-line --keep
```

| Case | Card | Input | Recorded through |
|---|---|---|---|
| `sb16-line` | Sound Blaster 16 | line in | DSP 24h, DMA 1 |
| `sbpro-line` | Sound Blaster Pro 2 | line in (mixer 0Ch) | DSP 24h, DMA 1 |
| `sb2-mic` | Sound Blaster 2.0 | microphone | DSP 24h, DMA 1 |
| `sb16-unplugged` | Sound Blaster 16 | none: silence | DSP 24h, DMA 1 |
| `wss-line` | Windows Sound System (AD1848) | line in | capture, DMA 1 |
| `gus-line` | Gravis UltraSound | line in | sampling (49h), DMA 1 |
| `es1371-line` | Ensoniq AudioPCI | line in (AC97 1Ah) | ADC frame in memory |
| `ps1-mic` | IBM PS/1 audio card | microphone | the ADC port, 200h |
| `lpt-cable` | cassette interface on parallel port 1, set as old machines did (`lpt1_device`) | D4 | the data port, 378h |
| `lpt2-cable` | cassette interface on parallel port 2 (`[Parallel ports] port2`) | D4 | the data port, 278h |
| `lpt2-cable-port1-quiet` | the same: port 1 has none of the tape | D4 | the data port, 378h: no wave |

A recording passes when it holds a wave of some size at 440 Hz (within 3%),
measured at the rate the card was given; the unplugged one when it is
silent. The PS/1 and the cable are read a few at a time through their
ports, so there the test only asks the value to follow the tape.

What drivers lean on besides the samples, driven through the ports:

| Case | Card | Checks |
|---|---|---|
| `wss-count` | AD1848, mode 1 | the count (I14/I15) counts captured samples: status, IRQ 7, acknowledgement |
| `cs4231-mode2` | Aztech card's CS4231, mode 2 | capture's own format (I28) and count (I30/I31), I24 says capture's interrupt |
| `gus-dma-end` | Gravis UltraSound | the end of a record DMA block: 2X6 bit 7, 49h bit 6, cleared by reading 49h |
| `gus-dma16-stereo` | Gravis UltraSound | stereo on a 16-bit DMA channel (5) |
| `es1371-count-frame` | Ensoniq AudioPCI | the sample count interrupt; the ADC frame goes round, nothing written past it |
| `ps1-irq` | IBM PS/1 audio card | ADC data ready (202h bit 4), IRQ 7, cleared by reading 200h |

And a recording driver run in the machine, as the drivers of the time
record: `audio-drivers.S`, assembled by `make-audio-drivers.sh` into
`audio-drivers.bin` (committed, so the test needs no assembler). The test
BIOS calls it once done (`PROG_PTR`/`PROG_GO`, see `src/testbios/testbios.S`).
It puts an interrupt routine on the card's IRQ, records into a DMA buffer of
two 4 KB halves, acknowledges each interrupt the card's own way and copies
the half just filled while the card fills the other. The test asks for
every block, one interrupt each, none the card did not claim, in the time
the rate gives (within 10%), and a wave that goes on unbroken (a block
lost, doubled or out of order breaks the square wave's half periods).

| Case | Card | The driver |
|---|---|---|
| `drv-sb16`, `drv-sbpro`, `drv-sb2-mic` | Sound Blaster 16, Pro 2, 2.0 | DSP 2Ch (8-bit autoinit input), block size 48h, IRQ 7, acknowledged at 2xEh |
| `drv-wss` | AD1848 | capture, autoinit DMA, the count in I14/I15, IRQ 7, status acknowledged |
| `drv-cs4231` | CS4231, mode 2 | I28, I30/I31, IRQ 10, I24 bit 5 checked in the routine |
| `drv-gus` | Gravis UltraSound | one DMA block at a time (not autoinit), IRQ 5 at its end, 49h read, sampling started again on the other half |
| `drv-es1371` | Ensoniq AudioPCI | the ADC frame as the buffer, its count interrupt polled (status bit 0) and acknowledged through 21h |
| `drv-ps1` | IBM PS/1 audio card | IRQ 7 for every sample, read from 200h |
| `drv-sb16-direct`, `drv-sb2-direct` | Sound Blaster 16, 2.0 | direct input (DSP 20h), a sample at a time from the timer interrupt, the PIT at 8008 Hz |

A recording selector set to another input records none of the tape:
`sb16-select-mic` (SB16 3Dh/3Eh on the microphone, the tape on line in) and
`sbpro-select-cd` (SB Pro 0Ch on the CD).

## Missing ROMs

`missing_roms.py` starts a machine whose BIOS is not there, one whose video
card's BIOS is not there, and one that lacks both: MetaPC must say which one is
missing, start with another motherboard or video card for that session, leave
the machine's configuration as it was and exit with 0. With no ROM at all it
must say so and exit. The question that a user
answers (start it with the other one or not) is not shown to an MCP client, so
the answer "Do not start" is not tested.

```
python tests/machine/missing_roms.py build/dist/bin/pcem.exe
python tests/machine/missing_roms.py build/dist/bin/pcem.exe --work DIR
```

GitHub Actions runs it after `machine_paths.py`, on the package.

## The CD drive on the cards' CD connectors

The cd-* cases put a CD image the test makes in the machine's CD drive (an
audio track: a 1 kHz sine, the right channel at half the left's size), start
it with ATAPI commands (REQUEST SENSE for the new disc's unit attention, then
PLAY AUDIO MSF) and listen to the machine through the MCP server's
`read_sound` (what it sends to its speakers):

| Case | Card | Checks |
|---|---|---|
| `cd-sb16-heard` | SB16 | the CD at its CD volume (36h/37h); 1/500 of it at the lowest (-62 dB) |
| `cd-sb16-switch` | SB16 | silent with the CD's output switch (3Ch) off |
| `cd-sbpro-heard` | SB Pro 2 | the CD at its CD volume (28h); 1/50 of it at the lowest (-46 dB) |
| `cd-es1371-heard` | Ensoniq AudioPCI | the CD at the AC97 CD volume (12h); silent muted |
| `cd-disconnected` | SB16 | the drive not connected (`cdrom =` in `[Audio connections]`): silent |
| `cd-no-card` | none | no card takes the CD: the machine mixes it itself |
| `cd-no-card-not-mixed` | none | the same with `cdrom_direct_audio = 0`: silent |
| `cd-sb16-record`, `cd-sbpro-record` | SB16, SB Pro 2 | the CD recorded through the CD input (3Dh/3Eh, 0Ch) |
| `cd-es1371-record` | Ensoniq AudioPCI | recorded with the AC97 record select on the CD (1Ah) |
| `cd-cs4231-record` | Aztech card's CS4231 | recorded through its line input (I18/I19), the card's CD connector |

The whole run takes a few minutes; GitHub Actions runs it after
`cplugin_machines.py`.

# The motherboard's ports

`board_ports.py` boots the test BIOS and talks to the board's ports as a
driver would:

```
python tests/machine/board_ports.py build/dist/bin/pcem.exe
```

| Case | Checks |
|---|---|
| `serial-mouse-port1` | the serial mouse, plugged into serial port 1 as machines always had it, answers "M" at 3F8h when RTS rises; 2F8h hears nothing |
| `serial-mouse-port2` | the same with `mouse_port = serial2`: the mouse at 2F8h, nothing at 3F8h |
| `serial-mouse-missing-port` | `mouse_port = serial2` on a board with one serial port (Zenith SupersPort): the mouse goes to its port, 3F8h |
| `parallel-2ports` | the board's two parallel ports keep what is written to them at 378h and 278h; nothing answers at 3BCh |
| `gameport-ps1` | a board with a game port of its own (PS/1 2011): the joystick on it, at 201h |
| `gameport-sb16`, `-sbpro`, `-sb1` | a Sound Blaster has its own game port at 200h; `joystick_port = sound` plugs the joystick into it |
| `gameport-sb16-jumper-off` | the card's "Game port" setting off: no game port in the machine |
| `gameport-gus`, `-sb16-gus` | the Gravis UltraSound's game port at 201h, next to a Sound Blaster's (`joystick_port = gus`) |
| `gameport-no-card` | `joystick_port = sound` with no sound card, on a board without a game port: none |
| `es1371-control-dword` | a 32-bit write to the AudioPCI's control register (00h) lands, as Windows drivers write it |
| `gameport-es1371` | the AudioPCI's game port follows its driver: off at power up, then at 200h, 208h, 218h, off again |
| `gameport-ps2` | a board without a game port (PS/2 Model 30-286): none at all, and no card added for it |
| `migrated-joystick` | a machine from before (no `joystick_port`) on a board without a game port: a multi-I/O card with only its game port on; the board's serial and parallel ports stay |
| `migrated-joystick-sb16` | the same with a Sound Blaster: the joystick goes to its game port |
| `trw-no-ports` | a board of The Retro Web that lists no ports: no serial, parallel or game port answers |
| `trw-ports-listed` | one that lists one serial and one parallel port: 3F8h and 378h only |
| `multiio-card` | a multi-I/O card on a board without ports: the mouse on its serial port A at 3F8h, port B at 2F8h, its parallel port at 378h, its game port |
| `multiio-jumpers` | its jumpers: serial port A off, the parallel port at 278h, no game port |
| `multiio-after-board` | its ports after the board's own (one serial, one parallel) |

The Tandy 1000s, the other boards with a game port of their own, are not
here: they stop under the test BIOS (a crash of their own, before these
changes).

Where the joystick is plugged in is read from the MCP `status` ("Game ports:"
line): with no joystick on the host every game port reads FFh, so reading
one cannot tell.

# The slots of a backplane

`board_slots.py` uses the settings dialog, through the MCP server's `ui_*`
tools, on a board that plugs into a passive backplane (NexCom PEAK 6020):

```
python tests/machine/board_slots.py build/dist/bin/pcem.exe
```

| Case | Checks |
|---|---|
| `backplane` | the lists of ISA and PCI slots; with 6 and 2, the tree has those, each card keeps its slot among those of its bus, and the configuration saved has them, without restarting the machine |
| `saved` | a machine opens with the slots its configuration has |
| `trw-old` | a machine made from The Retro Web when the card's connector was taken for a PCI slot has the backplane's |
| `trw-old-saved` | another such machine, its slots chosen since, keeps them without the board's page |
| `trw-sbc` | a card for an ISA backplane has no list of PCI slots |
| `own-slots` | a board with slots of its own has no lists |

GitHub Actions runs it on the Windows package.

# The machine's files

`machine_paths.py` checks that a machine's configuration keeps its files
relative to the data folder, so that the folder can be moved: the machine
boots the test BIOS from its own folder in the data folder, named by a
relative path; floppy A: is named by an absolute path to an old place of the
data folder (`Q:/old place/.pcem/...`), and the machine finds it where it is
now; after a floppy goes into B:, the configuration saved names the three
files relative to the data folder.

```
python tests/machine/machine_paths.py build/dist/bin/pcem.exe
python tests/machine/machine_paths.py build/dist/bin/pcem.exe --work DIR
```

GitHub Actions runs it after `board_ports.py`, on the package.

# The window's keys

`window_keys.py` (Windows only) checks that the machine's window does not use
the keys typed in it as a dialog does, since they are the machine's: with the
focus on each kind of control, letters must not make Windows beep; Space must
not press the Pause button and Tab must not move the focus. Alt+F4 must still
ask to close the window. It counts the
beeps by replacing, in the MetaPC it started, the system call that makes them,
so nothing sounds; on ARM64 it does not count them and checks the rest.

```
python tests/machine/window_keys.py build/dist/bin/pcem.exe
```

GitHub Actions runs it after `machine_paths.py`, on the Windows packages.

# AGP

`agp_machines.py` checks AGP on the boards with an AGP slot (Gigabyte
GA-686BX, i440BX; FIC VA-503+, VIA MVP3), with a card in the slot: a
Voodoo3 2000 on both boards, an S3 ViRGE/GX2 on the GA-686BX. The card's
BIOS does not run (the test gives it a ROM of zeros, made in the machine's
own folder), so the test sets the card up as a BIOS would, then does what an
AGP driver does and checks the hardware:

- the PCI-to-AGP bridge (bus 0, device 1), the card alone on the bus behind
  it once the bridge has a bus number, the AGP capabilities of the host
  bridge and of the card;
- the aperture: its BAR the size of the aperture, a pattern written through
  it landing in the scattered RAM pages the remapping table names, read back
  through it, and following the table when two entries swap (the unbind and
  rebind of `testgart.c`, the old test of Linux's agpgart); on the i440BX, a
  page with no valid entry reads FFh;
- the card's AGP transfers (`agpMoveCMD`) from the aperture into its frame
  buffer, in one row and in rows with strides, and `agpInit0` with no
  requests outstanding;
- the card's command FIFO in AGP memory: a move packet (type 6), a jump into
  AGP memory (JMP AGP) and another move, run once the driver bumps the write
  pointer (`cmdBump0`);
- the ViRGE/GX2's identity (PCI ID, CR2D/CR2E, CR30, CR36 for 4 MB), its
  capability list (power management at DCh, then AGP 1.0, 1x), its 64 KB ROM
  BAR and its linear frame buffer.

The Voodoo3 takes only 32-bit accesses to these registers, and the MCP
server writes memory a byte at a time: `mmio32.bin` (`mmio32.S`, assembled
by `make-mmio32.sh`) makes them from inside the machine, run by the test
BIOS once its checks are done.

```
python tests/machine/agp_machines.py build/dist/bin/pcem.exe
python tests/machine/agp_machines.py build/dist/bin/pcem.exe --only ga686bx-gx2 --keep
```

Its first runs found two bugs: the test BIOS did not start on the GA-686BX
(a 64 KB image in a 256 KB flash chip, whose top was empty; images smaller
than the ROM area now repeat through it), and the command FIFO read AGP
memory through the CPU's memory paths from its own thread, which filled in
the CPU's page lookups with whatever address the CPU was using: the CPU then
read RAM in place of the card's registers. It now reads RAM directly
(`agp_dma_readl`).

GitHub Actions runs it after `machine_paths.py`, on the package.

# Two processors

`smp_machines.py` boots the test BIOS on the Tyan S1564D (i430HX, two
Socket 7, an 82093AA I/O APIC; the NexCom PEAK 6020 below) with two Pentium 200s, then with one, on
the Pentium's C plugin (`plugins/cpu/pentium`): the two CPUs taking turns
on one host thread (`s1564d-2`, the board's `threads = 0`), and each on
its own host thread (`s1564d-2-threads`, the default); then with two on
the built-in dynarec (`s1564d-2-builtin`, the plugin turned off as above),
which always takes turns. The local APICs and the I/O APIC run on their
C plugins (`plugins/chipset/apic` and `ioapic`); four more cases have two CPUs
with both on the built-in code (`s1564d-2-c-apics`, taking turns, and
`s1564d-2-threads-c-apics`), or one of them (`s1564d-2-threads-c-apic`,
`s1564d-2-threads-c-ioapic`). The `peak6020-` cases do the same with two
Pentium Pro 200s on the NexCom PEAK 6020 (i440FX, two Socket 8) and the
plugin `plugins/cpu/p6`: their APICs have a fifth local vector, CPUID gives
no type 2, and the APIC base register (MSR 1Bh) says which one is the
bootstrap processor. `--plugin DIR` runs a changed copy of one of the
two plugins, to see that the test finds the change. Once
the BIOS is done, `smp.bin` (`smp.S`, assembled by `make-smp.sh`) runs on
the first CPU and does what a multiprocessor operating system does at
start: INIT and STARTUP IPIs to wake the second CPU, then interrupts
between the CPUs (physical and logical destinations, lowest priority, all
but self, self, NMI, and an SMI, whose handler must be where a reset puts
SMBASE), the PIT routed through the I/O APIC to the second
CPU, and the first CPU's APIC timer. It checks CPUID (the APIC bit, type 2
on the second CPU), the APIC and I/O APIC IDs and versions, that the second
CPU runs while the first spins, and that each interrupt reached the CPU it
was meant for. Both CPUs then add to shared counters at the same time,
100000 times each: with LOCK INC, with a LOCK CMPXCHG loop, and inside
spinlocks taken with XCHG, with LOCK DEC and with LOCK BTS, the last two
freed with a plain MOV as Linux and Windows NT do; the sums must come out
exact, and no spinlock may be lost. They do it again with the TLB dropped
before each locked instruction, and with the counters in a page with code,
which locked instructions then change: the changed code must run. The second
CPU also changes code that the first has run until it was translated, 200
times, and the first must run each change. And each CPU publishes a counter (data,
then a flag) while it reads the other's (flag, then data): x86 never lets
the data read be behind the flag, which a host that reorders memory
accesses (Arm) would break. On threads the CPUs must have seen 100000 or
more changes of each other's flag, or they hardly ran at the same time.
The MCP status names both CPUs and how busy each is:
the second spins at the end (busy), then halts (idle). With one processor, no
second CPU answers, and the ESR reports the INIT to it as a send accept
error.

```
python tests/machine/smp_machines.py build/dist/bin/pcem.exe
python tests/machine/smp_machines.py build/dist/bin/pcem.exe --only s1564d-2 --keep
```

On the board's own Award BIOS (1.02), FreeBSD 8.4 finds both CPUs in the
BIOS's MP table and starts the second one ("SMP: AP CPU #1 Launched!").

GitHub Actions runs it after `agp_machines.py`, on the package.

# Watching ports through the MCP server

`port_watch.py` checks the MCP tools `watch_ports`, `read_port_log` and
`unwatch_ports`. Each machine boots the test BIOS; then a program of the
test's own (`PROG_PTR`/`PROG_GO`) goes three times round a loop that writes
known values to port 2F0h (8, 16 and, from the 386 on, 32 bits wide), reads
it back and writes to 2E0h, which is not watched. The test watches
2F0h-2F3h and asks for every access in order, with its instruction's CS:IP,
direction, width and value, numbered in a row, in emulated time going
forward; nothing of 2E0h, and nothing of the MCP's own `read_port`.

| Case | CPU | Checks |
|---|---|---|
| `8088` | IBM XT, 8088 (plugin 808x) | the 16-bit OUT as two 8-bit ones, as its 8-bit bus makes it |
| `386` | AMI 386DX, plugin 386 | one access per instruction, also where no device answers it |
| `486` | AMI 486, plugin 486 | the same, the loop run compiled |
| `486-builtin` | the same, plugin off | on the built-in dynarec |
| `486-nodynarec` | the same, "Dynamic recompiler" off | on the plugin's interpreter |
| `386-small-log` | as `386`, `log_size` 5 | the first 5 kept, the rest counted as dropped |
| `486-full-log` | 486, a log of 262144, filled | asked for all of it at once, no answer over 2 MB, and the calls together give every access |

```
python tests/machine/port_watch.py build/dist/bin/pcem.exe
python tests/machine/port_watch.py build/dist/bin/pcem.exe --only 486 --keep
```

GitHub Actions runs it after `smp_machines.py`, on the package.

# Stopping a machine

`stop_machine.py` stops machines at bad moments, through the MCP server:
MetaPC must exit with 0, and soon (8 s at most).

| Case | What it does |
|---|---|
| `start` | 20 stops as soon as the machine answers, from 0 to 180 ms later, while its window may still be being made |
| `dialogs` | a stop with a dialog open: the question of closing the machine, the custom resolution, a new disc image; and with one of the system's own: the question of restarting the machine, over the settings dialog, a message box, a file dialog |
| `paging` | a stop with the guest's paging on; in a build that is not Release, `rram.dmp` must follow its page tables |

Before, on Windows, the first waited 10 s and could end with a corrupted heap
(exit code C0000374h), and the second always did. The third crashed (C0000005h) in the builds that are not
Release: they wrote the dump with the memory already unmapped.
With a dialog of the system's own open, MetaPC waited for its answer and did
not stop.

```
python tests/machine/stop_machine.py build/dist/bin/pcem.exe
python tests/machine/stop_machine.py build/dist/bin/pcem.exe --only start --runs 40 --jobs 4
```

GitHub Actions runs it on the Windows packages, after `window_keys.py`.

# A boot through the MCP server

`tests/mcp/boot_test.py` boots an AMI 386 on the free Bochs BIOS
(`bios/bochs`) and the "VGA (free BIOS)" card, with no drives, and drives it
through the MCP server as an agent would: the boot ends on "No bootable
device"; `read_text_screen` follows the CRTC start address and cursor, moved
behind the BIOS's back; `read_cmos` and `write_cmos` clear the BIOS's fast boot bit (CMOS
3Fh bit 0); after a hard `reset` it offers its boot menu, F12 (`send_keys`)
opens it, then `read_text_screen` and `stop`, and MetaPC exits with 0.

```
python tests/mcp/boot_test.py build/dist/bin/pcem.exe
python tests/mcp/boot_test.py build/dist/bin/pcem.exe --work DIR
```

GitHub Actions runs it after `port_watch.py`, on the package.

# The chipset plugins on real boots

`chipset_machines.py` boots a board for each C chipset plugin
(`plugins/chipset`) on the test BIOS, twice at once: on the plugin, and on
MetaPC's built-in C code for that chipset (the plugin turned off by a
`plugin.ini` with `enabled = 0` in that machine's own folder, as above).
The log must say that the plugin set the chipset up ("Chipset X set up by
C plugin Y"), only in the first machine; the test BIOS must pass on both,
with the same hashes.

Then, with the machines paused, the test drives the chipset as a BIOS does,
through `write_port` and `read_port`: each register it walks gets 00h, FFh,
55h, AAh and each bit alone, then its value from before. After each write it
reads the register back and probes memory with `read_memory` and
`write_memory`: low RAM, each 32 KB of C0000h-FFFFFh, RAM above 1 MB, the
top of RAM and past it, the BIOS at the top of the address space, and the
chipset's own areas. A probe is what a read gives, then what it gives after
a write (FFh, or 00h where it read FFh: a flash chip takes FFh as its read
array command), so it sees shadow RAM, banks, remapping and the A20 gate.
Some cases also read ports where the chipset moves the board's serial ports
and floppy controller, or set several registers at once (`steps`), as a
BIOS sets shadow RAM on and says how it is read and written. Every value
read on the plugin must be what the built-in code gives (the machine's
`walk.txt` lists them).

| Case | Board | Chipset (plugin) | Also |
|---|---|---|---|
| `neat` | AMI 286 clone | NEAT (`neat`) | |
| `scat` | Award 286 clone | SCAT (`scat`) | DRAM set for 4 MB before the BIOS runs |
| `scatsx` | KMX-C-02 | SCATsx (`scat`) | the same |
| `scamp`, `scamp-sl386sx25` | Samsung SPC-6033P, Commodore SL386SX-25 | SCAMP (`scamp`) | DRAM set for 4 MB before the BIOS runs; shadow RAM, EMS, the RAM repeated by a wrong DRAM setting and the fast A20 gate checked outright |
| `acer386sx` | Acer 386SX25/N | Acer 386SX (`acer386sx`) | BIOS shadow copy, its registers closed and opened, the serial and parallel ports and the video turned off and on, checked outright |
| `sis496` | Award SiS 496/497 | SiS 496/497 (`sis496`) | PCI; shadow RAM steps, BIOS shadow copy checked outright |
| `dells200` | Dell System 200 | Dell System 200 (`dells200`) | the RAM above 256 KB turned off and on checked outright |
| `headland` | AMI 386SX clone | Headland HT18 (`headland`) | its 22h/23h registers |
| `wd76c10` | Amstrad MegaPC | WD76C10 (`wd76c10`) | serial ports, floppy controller |
| `acc2036` | Packard Bell Legend 300SX | ACC 2036 (`acc`) | shadow RAM steps |
| `compaq` | Compaq Deskpro 386 | Compaq (`compaq`) | the RAM it maps at FA0000h |
| `opti495` | AMI 386DX clone | OPTi 82C495 (`opti495`) | BIOS shadow copy checked outright |
| `cs8230` | ECS 386/32 | CS8230 (`cs8230`) | |
| `ali1429` | AMI 486 clone | ALi M1429 (`ali1429`) | unlocked first |
| `sl82c460` | Elonex PC-425X | SL82C460 (`sl82c460`) | |
| `vl82c480` | IBM PS/1 2133 | VL82C480 (`vl82c480`) | |
| `pb410a` | Packard Bell PB410A | ACC 2168 + 3221 (`acc`) | shadow RAM steps |
| `suntac286`, `suntac286-ems` | Suntac ST62C00x board | Suntac ST62C00x (`suntac286`) | no built-in code: extended memory, or the 88 EMS pages of 2 MB, checked outright |
| `opti802g` | OPTi 82C802G board | OPTi 82C802G (`opti802g`) | no built-in code: shadow RAM, write protection, scratch registers, A20 checked outright |
| `i430fx` | Intel Advanced/ZP | i430FX (`i430fx`) | PCI; PAM shadow checked outright |
| `i430hx`, `i430hx-s1564d` | ASUS P/I-P55T2P4, Tyan S1564D | i430HX (`i430hx`) | PCI; PAM shadow checked outright |
| `i430vx`, `i430vx-p55va`, `i430vx-p55tvp4` | Shuttle HOT-557, Epox P55-VA, ASUS P/I-P55TVP4 | i430VX (`i430vx`) | PCI; PAM shadow checked outright |
| `i440fx`, `i440fx-peak6020` | Intel VS440FX, NexCom PEAK 6020 | i440FX (`i440fx`) | PCI; PAM shadow checked outright; the second, the 128 bytes of CMOS too |
| `i440bx` | Gigabyte GA-686BX | i440BX (`i440bx`) | PCI, the AGP bridge too; PAM shadow and the AGP side turned off and on checked outright |
| `mvp3` | FIC VA-503+ | Apollo MVP3 (`mvp3`) | PCI, the AGP bridge too; shadow RAM and SMRAM checked outright |
| `piix`, `piix-p55t2p4`, `piix-s1564d` | Intel Advanced/ZP, ASUS P/I-P55T2P4, Tyan S1564D | PIIX and PIIX3 (`piix`) | PCI, functions 0 and 1; sectors of an IDE disk read and written through the bus master, the APM ports and a hard reset through CF9h checked outright |
| `piix4` | Gigabyte GA-686BX | PIIX4 (`piix`) | the same, and function 3; the speed of the power management timer |
| `vt82c586b` | FIC VA-503+ | VT82C586B (`vt82c586b`) | PCI, its four functions; sectors of an IDE disk read and written through the bus master, the power management timer and command, and a CPU reset checked outright |
| `sio`, `sio-pb520r` | Intel Premiere/PCI, Packard Bell PB520R | 82378IB SIO (`sio`) | PCI (mechanism 2); the APM ports and what they ask for checked outright |
| `cmd640` | Packard Bell PB520R | CMD640B (`cmd640`) | PCI (mechanism 2); the IDE channels turned on and off, a sector of a disk read, checked outright |
| `apic` | Tyan S1564D | local APICs (`apic`) | the registers of the first CPU's, a byte at a time, and interrupts sent to it; the version, a waiting interrupt and the timer's speed checked outright |
| `ioapic` | Tyan S1564D | 82093AA (`ioapic`) | its registers, read only: they take 32 bits at once, which `smp_machines.py` writes; their values after a reset checked outright |
| `i430lx`, `i430lx-pb520r` | Intel Premiere/PCI, Packard Bell PB520R | i430LX (`i430lx`) | PCI (mechanism 2); PAM shadow, SMRAM and its lock, a hard reset through CF9h |
| `um8669f` | Shuttle HOT-557 | UM8669F (`um866x`) | Plug and Play: serial port 1 moved to 2E8h and back |
| `fdc37c669` | FIC VA-503+ | FDC37C669 (`fdc37c669`) | at 3F0h: serial port 1 moved to 2E8h and back, floppy controller off and on |
| `fdc37c669_370` | Tyan S1564D | FDC37C669 (`fdc37c669`) | the same, at 370h |
| `fdc37c665` | Intel Premiere/PCI | FDC37C665 (`fdc37c665`) | serial port 1 and the parallel port moved and back, its registers closed |
| `pc87306` | Intel Advanced/ZP | PC87306 (`pc87306`) | serial port 1, the parallel port and general purpose port 1 moved and back, floppy controller off and on |
| `pc87307` | Intel VS440FX | PC87307 (`pc87307`) | logical devices: serial port 1 and the parallel port moved and back, floppy controller off and on |
| `w83877f` | ASUS P55T2P4 | W83877F (`w83877`) | at 3F0h: serial port 1, the parallel port and the configuration ports moved and back, floppy controller off and on |
| `w83877tf` | FIC VA-503+ | W83877TF (`w83877`) | the same, at 250h |
| `w83977tf` | Gigabyte GA-686BX | W83977TF (`w83977tf`) | logical devices, as `pc87307`, behind a key at 3F0h |
| `fdc37c932fr` | Epox P55-VA | FDC37C932FR (`fdc37c932fr`) | logical devices, as `pc87307`, behind a key at 3F0h |
| `i82091aa` | Packard Bell PB520R | 82091AA (`i82091aa`) | serial port 1 and the parallel port moved and back, floppy controller off and on, the second register of each serial port |
| `f82c710-pc5086` | Amstrad PC5086 | F82C710 (`f82c710`) | serial port 1 and the parallel port moved, floppy controller off and on, its registers closed, a PS/2 mouse that answers a command |
| `f82c710-super286tr` | Hyundai Super-286TR | F82C710 (`f82c710`), SCAT | the same, without the mouse |
| `intel-batman`, `intel-batman-pb520r` | Intel Premiere/PCI, Packard Bell PB520R | its board registers (`intel_board`) | the timer at 78h, the settings and the CPU reset of port 92h checked outright |
| `intel-endeavor`, `intel-endeavor-pb570`, `intel-zappa`, `intel-zappa-p100`, `intel-zappa-p120`, `intel-zappa-infowaym` | Intel Advanced/EV, Packard Bell PB570, Intel Advanced/ZP (three CPUs), Itautec Infoway Multimidia | their board registers (`intel_board`) | the switches at 79h, with a CPU of each speed |
| `ami386dx-bochs` | AMI 386DX clone | OPTi 82C495 | the free Bochs BIOS to "No bootable device", on both |

The UM8881F (also in `um866x`) is on no board yet, so it has no case here;
`test-chipset` covers it.

```
python tests/machine/chipset_machines.py build/dist/bin/pcem.exe
python tests/machine/chipset_machines.py build/dist/bin/pcem.exe --only opti495 --keep
python tests/machine/chipset_machines.py build/dist/bin/pcem.exe --only scat scatsx --plugin COPY/scat
```

`--plugin DIR` runs a copy of a plugin (a folder named as in `plugins/chipset`) in
place of the installed one: a copy changed on purpose shows whether the test
reaches the code. Changes to the shadow RAM of each plugin, the NEAT's
registers, the WD76C10's serial port, the UM8669F's and the Compaq's
remapping were all found; they needed the each-bit values, the steps and
the SCAT's DRAM setting above.

A paused machine used to answer each MCP call at the next millisecond sleep
of its emulation thread (2 ms a call on Windows); it now waits for the call
(`mcp_emu_idle()`), 0.7 ms a call, which brought this test from 12 to under
4 minutes.

GitHub Actions runs it after `tests/mcp/boot_test.py`, on the package.

# Machines that boot from their disks

`boot_disks.py` boots machines from a floppy or a hard disk image and uses
the disk. `boot-disks.bin` (`boot-disks.S`, assembled by
`make-boot-disks.sh`) is a boot sector and a small program at the start of an
image full of known data. It reads the disk through the BIOS (its checksum
must be the image's), writes a sector and reads it back (the image file must
have it, and nothing else changed, once the machine stops), asks the BIOS for
a cylinder that does not exist and the IDE controller itself for the last
sector and those after it (ERR and "ID not found"), and reads a sector of a
CD image by ATAPI.

| Machine | Disk |
|---|---|
| `360`, `720`, `1200`, `1440`, `2880` | a floppy of that size in the drive made for it |
| `360-in-1200`, `720-in-1440` | a double density disk in a high density drive |
| `ide` | an IDE hard disk (615/4/17), and a CD image on the second channel |

They use the free Bochs BIOS and VGA BIOS, so they need no ROM, and GitHub
Actions runs them on the package. With `--roms`, the boards of `BOARDS` boot
the same program from an IDE disk on their own BIOS:

```
python tests/machine/boot_disks.py build/dist/bin/pcem.exe
python tests/machine/boot_disks.py build/dist/bin/pcem.exe --only 1440 ide
python tests/machine/boot_disks.py build/dist/bin/pcem.exe --roms ~/.pcem/roms --nvr DIR
```

`--nvr DIR` has NVRAM files as MetaPC names them (`NAME.BOARD.nvr`); they are
copied, never written. `award286` only boots with one that its Setup has
saved. The AMI boards that need that too (`ami386`, `ami386dx`, `ami486`) do
not: the script loads the BIOS defaults in their Setup and writes them to the
CMOS.

# The video cards that have no test

The unit tests cover what the SVGA cards share: `test-svga-render` compares
the lines drawn from known VRAM in text modes and at every colour depth. A
machine test needs a card that starts, and a card needs its video BIOS: only
"VGA (free BIOS)" has one that MetaPC may ship. No machine test on GitHub can
reach the registers, blitters and overlays of the others, whose BIOSes are
copyrighted:

- ATI: VGA Edge-16, EGA Wonder 800+, VGA Charger, Mach64 GX and VT2
- Cirrus Logic: AVGA2 / GD5402, GD5428, GD5429, GD5430, GD5434
- S3: Trio32 and Trio64 (Bahamas 64, 9FX, Phoenix), ViRGE, ViRGE/DX, ViRGE/GX2
- 3Dfx: Banshee and Voodoo 3 (the Voodoo and Voodoo 2 have no BIOS)
- Matrox: Millennium and Mystique
- Trident: TVGA8900D, TVGA9000B, TGUI9400CXi, TGUI9440
- Tseng: ET4000AX, ET4000/W32p; Oak: OTI-037, OTI-067; Paradise: PVGA1A
- IBM: EGA and VGA; and the video of the boards that have it built in, which
  is in the board's own BIOS

The CGA family, MDA and Hercules have no BIOS, but their text needs a dump of
the card's character ROM.

# Cards on C plugins

`card_machines.py` boots an IBM XT with a Creative Music System on its C plugin
(`plugins/card/cms`), on the built-in C code, and with a copy of the plugin that
does not compile (the card must work on the built-in code). It programs the card
through its ports and compares every value read and every sample the machine
plays, before and after a power cycle; the detection ports, and the pitch and side
of a tone, are checked outright. `--plugin DIR` runs a changed copy of the plugin,
which the test must notice.

```
python tests/machine/card_machines.py build/dist/bin/pcem.exe
```

GitHub Actions runs it on the package.

## CPU test programs of other people (optional)

`external_cpu_tests.py` runs corsac-cputest (MIT licence) and test386.asm (GPL version 3) on MetaPC's CPUs. MetaPC has no copy
of them: the script says where to get them. No automatic test runs it.

```
python tests/machine/external_cpu_tests.py build/dist/bin/pcem.exe --cputest cputest.img --test386 test386.bin
```
