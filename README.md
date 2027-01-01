# MetaPC
[![Test coverage](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/PSF1/metapc/badges/coverage.json)](https://github.com/PSF1/metapc/actions/workflows/coverage.yml?query=branch%3Adev)
[![Tests on Linux x86_64](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/PSF1/metapc/badges/tests-linux-x86_64.json)](https://github.com/PSF1/metapc/actions/workflows/build.yml?query=branch%3Adev)
[![Tests on Linux aarch64](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/PSF1/metapc/badges/tests-linux-aarch64.json)](https://github.com/PSF1/metapc/actions/workflows/build.yml?query=branch%3Adev)
[![Tests on Windows x64](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/PSF1/metapc/badges/tests-windows-x64.json)](https://github.com/PSF1/metapc/actions/workflows/build.yml?query=branch%3Adev)
[![Tests on Windows arm64](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/PSF1/metapc/badges/tests-windows-arm64.json)](https://github.com/PSF1/metapc/actions/workflows/build.yml?query=branch%3Adev)
[![Tests on macOS arm64](https://img.shields.io/endpoint?url=https://raw.githubusercontent.com/PSF1/metapc/badges/tests-macos-arm64.json)](https://github.com/PSF1/metapc/actions/workflows/build.yml?query=branch%3Adev)

The badges show the state of the `dev` branch: every change is built and tested on each of these
systems, so you can see at a glance whether MetaPC works on yours. Coverage is how much of the code
those tests run: the higher it is, the harder it is for a bug to slip in unnoticed.

MetaPC is a fork of [PCem](https://pcem-emulator.co.uk/), the IBM PC emulator.

Copyright (C) 2026, 2027 Pedro A. Pelaez for the MetaPC changes. PCem is
Copyright (C) 2007-2020 Sarah Walker and Contributors and Copyright (C) 2021-2026 Michael Manley,
Sarah Walker and Contributors.

MetaPC is an independent project and is not affiliated with or endorsed by the PCem project.

![Alley Cat running in MetaPC with the green phosphor filter and the CRT effect](docs/screenshots/alley-cat-green-crt.png)

## Try It
Download the newest beta for Linux, Windows or macOS from the
[releases page](https://github.com/PSF1/metapc/releases), no account needed: it is the first entry,
marked **Pre-release**. It runs without installing and without ROM files of your own. See
[Downloads](#downloads) for each system.

## Community
There is a [Telegram group in Spanish](https://t.me/+USSvjStpGsQwOWE0) to talk about MetaPC: questions,
problems and the machines you run on it.

## Videos
Click a picture to watch the video on YouTube.

Installing Windows 1.01 | Installing Windows 95
:---: | :---:
[![Installing Windows 1.01 in MetaPC](https://img.youtube.com/vi/OlFzADseqWg/hqdefault.jpg)](https://youtu.be/OlFzADseqWg) | [![Installing Windows 95 in MetaPC](https://img.youtube.com/vi/0zu9cc0y4DQ/hqdefault.jpg)](https://youtu.be/0zu9cc0y4DQ)

## What's New in MetaPC
MetaPC keeps PCem's emulation core and adds a new interface and several features on top of it.

### Machine Manager
![The MetaPC machine manager](docs/screenshots/machine-manager.png)

The configuration selection dialog is replaced by a machine manager in the style of VirtualBox:
- A list of machines with their state (powered off, starting, running) and a details pane that
  summarises each machine's hardware.
- New, Settings, Start, Stop, Clone, Rename and Delete commands, plus the host network settings.
- **New** and **Settings** open the machine settings (see below), where the machine's name is the
  first field. New machines start from default settings, not from those of the machine shown last.
- The manager stays open while machines run. Each machine runs in its own process, so several
  machines can run at once, and a machine that is already running cannot be started twice.
- **Stop** force-stops a machine that no longer responds, after asking first (its unsaved state is lost).
- **Clone** gives the copy its own copy of everything; **Rename** and **Delete** take the machine's own
  files along.
- **Export** saves a powered off machine to a `.metapc` file (a zip): its configuration, CMOS and flash,
  the ROM files it uses, and the disk images, CD image and custom BIOS you choose to take along, with the
  floppies, CDs and tapes of its software package.
  **Import** puts it on another computer, in its own folder, running the same firmware it was exported
  with. Files made by a newer MetaPC, or for a motherboard the build does not have, are refused.

### Machine Settings, Built Around the Motherboard
The settings show the machine as a tree, with the settings of the item chosen beside it:
- **Machine**, holding its **Motherboard**. Under the board are the devices built into it that have
  settings (video, floppy controller, IDE controller), its parallel, serial and game ports and its
  expansion slots, each with the card in it. The cassette recorder and the mouse, outside the case,
  sit next to the machine.
- Every port the board has takes a device of its own: a parallel port the cassette interface, a DAC or
  the Disney Sound Source; a serial port the serial mouse; the game port the gamepad or joysticks.
  Ports go by connector and address, "Parallel port 2 (278h)", "Serial port 2 (2F8h)": the LPT and
  COM numbers are the ones the BIOS gives the ports it finds when it starts. Machines from before,
  with a device on LPT1 and the mouse on COM1, keep them on port 1.
- Sound cards with a game port have it too, under the card: the Sound Blasters at 200h and the Gravis
  UltraSound at 201h, each behind its jumper (the card's "Game port" setting), and the AudioPCI's,
  which its driver turns on at 200h-218h. The joystick is plugged into one of the machine's game ports,
  the board's or a card's.
- Most motherboards had no game port of their own (the Tandy 1000s and the PS/1s did): it came on a
  card. Ports a board lacks come from a **multi-I/O card** (ISA), with two serial ports, a parallel port
  and a game port, each behind a jumper; its ports go after the board's own. A board found on The Retro
  Web has the serial, parallel and game ports its "I/O ports" table lists; when it lists none (most 286
  and 386 boards), a multi-I/O card goes in for them. Machines from before whose joystick was on the
  board's game port keep it: on the sound card's, or on a multi-I/O card with only its game port on.
- The board shows its keyboard connector, XT or AT (5-pin DIN), PS/2, or a machine's own (PCjr, Tandy
  1000, Amstrad, Olivetti M24), and its **PS/2 mouse port** when it has one, where a PS/2 mouse is
  connected as a serial mouse is on a serial port. A board found on The Retro Web has the ones its "I/O
  ports" table lists ("XT Keyboard", "AT Keyboard", "PS/2 keyboard", "PS/2 mouse");
  the others, those of the emulated board. A new machine whose board has a PS/2 mouse port gets a PS/2
  mouse (the IBM PS/1 and PS/2 BIOSes report error 8602 without one).
- A new machine has no motherboard: choose one MetaPC emulates, or search a real one on The Retro Web
  (below).
- Every item of the tree has an icon: slots show their bus, cards their kind, drives whether they hold
  a disk or a CD.
- The board sets the slots: their number and type (8 and 16-bit ISA, EISA, VLB, PCI, AGP, MCA) come
  from the real board, from The Retro Web, or for generic clones a usual layout for that kind of board.
- Some boards have no slots of their own: a single board computer (the NexCom PEAK 6020) plugs into a
  passive backplane, and an LPX or NLX board takes a riser card. The motherboard's settings then have
  **ISA slots** and **PCI slots**, next to the CPU and the memory, to choose how many there are: up to 16
  ISA ones, and as many PCI ones as the emulated board has. MetaPC knows such boards of The Retro Web by
  their form factor and their connector (PICMG, PISA, NLX, or a single ISA or PCI one).
- Choosing a slot lists the cards that fit it, to put one in or swap it. A card's own item has its
  settings and moves it to another free slot it fits. A 16-bit ISA card fits an 8-bit slot on an AT
  board, unless it is known not to work there.
- Cards sold for more than one bus (a Cirrus Logic GD5430 in VLB and PCI versions, a Mach64 GX in ISA,
  VLB and PCI ones) work as the version for their slot: in a PCI slot the card is a PCI device; in a
  VLB slot, even on a PCI board, it is the VLB card, unseen on the PCI bus; in an ISA slot it reports
  ISA and runs at ISA speed.
- MetaPC emulates one card of each kind (video, sound, storage, network, and each add-on card): putting
  in another asks to take the first one out. Drives are set up under their controller.
- Where each card sits, and the bus of its slot (`video_bus = vlb`...), is saved in the machine's
  `[Slots]` section, with the slots chosen for a backplane (`backplane = isa16,isa16,pci`); older machines get their cards placed in free slots when first opened, and until
  then keep the bus MetaPC gave cards before (PCI on a PCI board, else VLB with a 486, else ISA).

### Machines from Real Motherboards
**Search The Retro Web**, in the motherboard's settings, starts a machine from a motherboard
catalogued on [The Retro Web](https://theretroweb.com):
- Search by model or part number (without the manufacturer, for example `P55T2P4`).
- Picking a board shows its chipset, Super I/O and other chips, CPU socket, bus speeds, RAM, slots and
  ports, a gallery of its photos and drawings (each credited to its author, with its licence; click
  one to see it full size), and whether MetaPC can emulate it:
  - **Can be emulated**: MetaPC already emulates that very board. Its own ROM set, one of the board's
    BIOS files or a BIOS file of your own can be used.
  - **Can be emulated (experimental)**: MetaPC emulates its chipset, so the board's BIOS runs on a
    MetaPC model with the same chipset (preferring one with the same Super I/O). Warnings say what may
    not work, such as a different Super I/O or onboard video, sound or SCSI that is not emulated.
  - **Cannot be emulated**: the reason, usually a chipset MetaPC does not emulate yet.
- **Use this board** downloads the chosen BIOS, takes it out of its zip (joining the even and odd
  halves of BIOSes that come as two chips) and checks its size and start-up code before using it.
  **Custom** takes a BIOS file from your computer instead (an image or a zip, such as those on The
  Retro Web), for boards whose BIOS the site does not have.
- The settings then keep to the board: they offer only the CPUs for the board's bus speeds, memory up
  to the board's maximum, and the board's own slots for cards. These limits are saved with the machine
  and still apply in **Settings**.
- Some MetaPC models can swap a chip for the one the real board has, as the board's BIOS only works
  with its own: the **Super I/O** (on the FIC VA-503+: Winbond W83877TF or SMSC FDC37C669) is set
  from The Retro Web's data, and the **BIOS flash chip** (SST 39SF010 or Atmel AT29C010A) is chosen in
  the motherboard's settings. A BIOS that says "Unknown Flash Type" needs the other flash chip.
- The machine window's title names the real board (for example "Soyo SY-5EMM"), not the MetaPC model
  it runs on.

### BIOS of Your Choice
The motherboard's settings have a **BIOS** list:
- **Default** is the model's own ROM set.
- Images in your BIOS library (the `bios` folder of the data directory) can be picked for any machine.
  For a machine made from a real board, only images of the size its hardware takes are listed.
- The free BIOSes MetaPC ships are listed too, so a machine can run without ROMs MetaPC cannot
  distribute: the Bochs legacy BIOS for 386 and later AT machines, GLaBIOS and Sergey Kiselev's 8088
  BIOS for PCs and XTs. The **VGA (free BIOS)** video card is a VGA with the LGPL VGABios. See
  `bios/README.md` for what each is, its licence and its source.
- For a machine made from a board on The Retro Web, the board's own BIOS files are listed again, marked
  **[compatible]** when MetaPC emulates the board's chipset, or **[other hardware: may not start]**. A
  file not downloaded yet is downloaded when chosen.
- **Custom** asks for a BIOS file, an image or a zip file such as those on The Retro Web. A zip is
  searched for the image, joining the even and odd halves of BIOSes that come as two chips. The image
  is checked and copied into the BIOS library.
- Images of 8, 16, 32, 64, 128 and 256 KB are loaded; those under 64 KB at the top of the BIOS segment,
  as on an XT or AT. The BIOS must suit the model's chipset and Super I/O, or it may not start.
- **ROM files on this computer, one per chip** is for machines whose ROM files are not installed (every
  machine is listed, and says so). MetaPC finds out which chips the machine reads (BIOS even and odd
  bytes, character set, video BIOS...) and asks for a file for each, checking its size. A machine that
  takes its BIOS in more than one way (the IBM XT's single image or its two chips) lets you choose. The
  files are copied into the machine's own ROM folder.
- The chosen BIOS only applies to that model: choosing another model goes back to its default. A flash
  BIOS keeps its settings in the machine's own NVR files, a file for each image.
- What a flash BIOS holds (its code, and the Plug and Play settings the BIOS and Windows write) belongs to
  one machine, not to all those with the same motherboard. When the BIOS of a machine is another version, it
  starts with a clean flash. Older versions of MetaPC kept one `flash.bin` per motherboard in the ROM
  folder: it is still read, but no longer written, by machines that have no flash of their own.

MetaPC includes none of The Retro Web's data. It only contacts the site when you search or pick a
board, waits at least 5 seconds between requests as the site's `robots.txt` asks, and identifies itself
as MetaPC. Boards you look at are cached for 30 days, and downloaded BIOS files and images are kept,
in the `trw` folder of the data directory. Board images load one at a time after anything you asked for. Board data comes from The Retro Web under
[CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/), credited in the search window, the
cache files and the machine's details. BIOS images belong to their makers, and board images to the
authors, under the licences The Retro Web lists for each.

### Machine Window
![A machine running Alley Cat, with its dockable panels](docs/screenshots/machine-window.png)

- The emulated screen can be drawn inside a monitor frame, surrounded by dockable panels that can
  be moved, floated or hidden from the **Panels** menu:
  - **Machine**: model, CPU, memory, video and sound cards, state, speed and a speed graph.
  - **Controls**: pause/resume, reset, Ctrl+Alt+Del, screenshot, fullscreen, shut down, speed and turbo.
  - One panel per floppy drive, CD-ROM, ZIP drive and the hard disks, with activity LEDs, load/eject,
    a menu with the machine's own discs and the recently used images, and drag and drop. The machine's
    own discs are the floppy and CD images added on the **Files** page of its settings: the software
    package that goes with it, also into its `.metapc` file. Tapes can be added too, for the
    menu of the cassette recorder. The hard disks panel shows each disk's geometry
    (for example `C 306 H 4 S 17`) with a **Copy** button, for BIOSes that need it typed in.
- The panel layout and the window position are saved per machine. Fullscreen hides the panels.
- **Volume**: a slider in the status bar, next to the drive icons, sets the machine's own volume, and
  the speaker beside it mutes and unmutes it. It is saved per machine.
- **Screen filters**: a button on the monitor frame switches between colour (no filter), black and
  white, green phosphor and amber phosphor.
- **CRT effect**: a second button adds scanlines, a slightly softer picture and darker edges. It
  offers a preset for each era of monitors, since later monitors had finer dot pitches and fainter
  scanlines: early (MDA, CGA), EGA / first VGA, VGA (386 and 486) and late SVGA (Pentium). It can
  be combined with any screen filter. Both settings are saved per machine.

### Emulation Speed
- **System > Emulation speed** runs the whole machine (CPU, timers, clock, video) at 1x, 2x, 4x, 8x
  or unlimited speed.
- **Turbo** (Ctrl+Alt+Home) runs at unlimited speed until it is pressed again. Sound is muted
  while the machine runs faster than real time.

### Drive Sounds
A new **Drive sounds** device (Sound tab) plays the noises of the drives. They are synthesised, not
recorded samples:
- Floppy drives: motor, disk friction, head steps, head load and disk insertion, with 5.25" and
  3.5" profiles.
- Hard disks: spin-up, spindle hum and seeks, from old stepper motor MFM drives to 7200 RPM drives.
  The profile is chosen from the controller and the disk size.
- CD/DVD drives: spin-up/spin-down, seeks, tray and audio playback, chosen from the drive model and speed.
- Each kind of drive has its own volume slider, from 0 to 200 %.

### Host CD/DVD Drives
- The host's optical drives are listed with their vendor and model, and the list is refreshed when
  a drive is plugged in or removed (also from **CD-ROM > Refresh host drives**).
- The selected drive is found again at start even if its drive letter changed.
- A new **PCemDVD (DVD-ROM)** drive model, and support for DVD images larger than 4 GB.

### CompactFlash Cards as Hard Disks
- A card in a USB reader (or another removable disk of the host) can be used as a hard disk in place
  of an image file: the card button next to **New** in the hard disk settings lists the cards found.
  The emulated machine reads and writes the card directly, so it can be partitioned, formatted and
  set up in the emulator and then moved to a real machine.
- The card gets the geometry it reports to a BIOS set to auto-detect (16 heads and 63 sectors on cards
  over 504 MB). The **Hard disks** panel of the machine window shows it (for example `C 4066 H 16 S 63`)
  with a **Copy** button, to enter the same values in the BIOS of the real machine.
- On Windows, writing to a card needs administrator rights. MetaPC does not need to run as
  administrator: a machine that uses a card asks for permission (the Windows UAC prompt) when it
  starts, and only that machine's process gets it. If the prompt is declined, the machine starts
  anyway and reports that it cannot open the card.
- If the Windows user is not an administrator, the prompt asks for another account's password and the
  machine runs as that account. It still uses the user's own data folder (ROMs, settings, CMOS), and
  if that account cannot read the folder it says so before the emulator starts.
- The machine manager still shows a machine running with administrator rights as running, and **Stop**
  asks for permission to force-stop it when needed.
- On Linux the card is opened as `/dev/sdX` or `/dev/mmcblkN` (the user needs read and write access to the device, for
  example through the `disk` group). A card that is mounted is refused: unmount it first. Cards are
  not supported on macOS yet.
- The disk that holds the operating system and fixed internal disks are never offered, and are refused
  even if they are typed in by hand.

### Component Plugins
Parts of the emulated machine can be plugins: plain-text source files that ship next to MetaPC, so
anyone can read them, change them and start new ones from them without rebuilding MetaPC. A plugin
in the user's plugin path (`~/.pcem/plugins`) replaces the one that ships with MetaPC.

**CPU cores are C plugins** (`plugins/cpu`): plain C that MetaPC compiles with
[TinyCC](https://repo.or.cz/tinycc.git) when a machine first needs it, in a few tens of
milliseconds. Every release package ships them. See [docs/c-plugins.md](docs/c-plugins.md).
- **The 8088/8086** (`plugins/cpu/808x`): a copy of PCem's C core that runs every XT-class machine
  (IBM PC/XT, Turbo XT clones, Amstrad, Tandy...). It behaves exactly like the built-in core, cycle
  for cycle: the tests run both on about two million random instructions and compare every
  register, flag, memory and port access and cycle.
- **Every CPU from the 386 to the P6**: the 386, 486, Cyrix (486SLC/DLC to 6x86MX), WinChip and
  Cyrix III, Pentium and Pentium MMX, AMD K6 family and Pentium Pro/II/Celeron plugins
  (`plugins/cpu/386`, `486`, `cyrix`, `winchip`, `pentium`, `k6`, `p6`). They share one copy of the
  386 dynamic recompiler with its x86-64 and arm64 backends (`plugins/cpu/dynarec`): each is a
  `plugin.ini` that builds on it (`base = dynarec`) and names its CPUs, so a family can be switched
  off alone. Both Pentiums of the dual-processor Tyan S1564D run on the Pentium plugin, and both Pentium Pros of
  the NexCom PEAK 6020 on the P6 plugin. A plugin
  always runs its CPUs; with the "Dynamic recompiler" box off it interprets, as the built-in core.
  They run Windows 95 about a third slower than the built-in core.
- The built-in C cores are still there. They take over if no plugin is found, a plugin is switched
  off (`enabled = 0` in its `plugin.ini`) or it does not compile.
- Any CPU can be a plugin: a CPU plugin says which CPU types it runs, can define new CPU types and
  can add new CPU models to the lists machines offer, all from its `plugin.ini`.
- **New CPUs: the Intel 80186 and 80188** (`plugins/cpu/186`), which PCem never had. The 8086
  machines offer the 80186 at 8, 10, 12 and 16 MHz, the 8088 machines the 80188, as a chip put in
  place of the 8086/8088. It runs the 80186 instruction set and is tested on 65,000 tests captured
  from real chips (the parts of the [SingleStepTests](https://github.com/SingleStepTests) 8086 and
  V20 suites that hold for the 80186). Two limits, also written to the machine's log: its clock
  counts are approximate (from Intel's data sheet), and the chip's integrated peripherals (timers,
  DMA, interrupt controller) are not emulated, as in a PC they would clash with the PC's own.
- **New CPUs: the NEC V20 and V30** (`plugins/cpu/nec`), the chips sold to replace the 8088
  and 8086. The 8088 machines offer the V20 at 8, 10, 12 and 16 MHz, the 8086 machines the V30
  (the Amstrad PC1512 at its own 8 MHz).
  It runs NEC's whole native instruction set (with the 80186 instructions and NEC's own: bit,
  BCD string and bit field instructions) and the **8080 emulation mode** (BRKEM, CALLN, RETEM), so
  CP/M-80 emulators that need a V20 work. It passes all 72,000 tests captured from a real V20 (the
  [SingleStepTests](https://github.com/SingleStepTests/v20) V20 suite), on both chips, and its clock
  counts were measured from that suite. The 8080 mode passes the classic 8080 test programs for
  CP/M (TST8080, 8080PRE, SuperSoft CPUTEST and the 8080EXM instruction exerciser) with the 8080's
  own auxiliary carry and DAA (`AC_8080` set to 1 in `nec.c`); by default it uses the V20's x86
  ones, since no tests from a real V20 in 8080 mode exist yet to say which the chip does. Its
  sources are listed in the plugin's header.

**Chipsets are C plugins** too (`plugins/chipset`): the OPTi 82C495, the ACC Micro 2036, 2168 and
3221, the ALi M1429, the Chips and Technologies CS8230 and NEAT, the Symphony Labs SL82C460, the VLSI VL82C480, the Western Digital WD76C10, the UMC UM8669F and UM8881F, the SMSC FDC37C665, FDC37C669 and FDC37C932FR, the National PC87306 and PC87307, the Winbond W83877F, W83877TF and W83977TF, the Intel 82091AA, the C&T F82C710, the memory remapping of the Compaq Deskpro 386, the Intel 430LX, 430FX, 430HX, 430VX, 440FX and 440BX, the VIA Apollo MVP3, the VLSI SCAMP, the chipset of the Acer 386SX, the SiS 496/497, the registers of the Dell System 200, those of the Intel Premiere/PCI, Advanced/EV and Advanced/ZP boards, the C&T SCAT and SCATsx, the Headland HT18, the Intel SIO, PIIX, PIIX3 and PIIX4 and the VIA VT82C586B south bridges, the local APICs and the Intel 82093AA I/O APIC of the dual-processor Tyan S1564D, the CMD640B IDE controller, and two chipsets PCem has no C code for, the OPTi 82C802G and the Suntac ST62C00x (286 boards such as the Protek Suntac 286). See [docs/c-plugins.md](docs/c-plugins.md#chipset-plugins).

**Expansion cards can be C plugins** (`plugins/card`): the Creative Music System / Game Blaster is the
first. See [docs/c-plugins.md](docs/c-plugins.md#card-plugins).

### Machines Driven by an AI Agent (MCP)
MetaPC has a built-in [MCP](https://modelcontextprotocol.io) server, so an agent such as Claude Code
can use an emulated PC as its user would: look at the screen, type, move and click the mouse, change
floppies and CDs. It can also look inside: memory, CPU registers, I/O ports, the CMOS.
- `pcem --mcp` is the launcher: an MCP client keeps it configured, lists the machines, starts one
  (with its window, so you can watch) and drives it.
- `pcem --config machine.cfg --mcp` drives that machine over stdin/stdout, and `--mcp-port N` over
  `http://127.0.0.1:N/mcp` (local connections only).
- Waits are in emulated time (`wait_for_text`, `run_for`), and a machine can start paused, so a run
  can be repeated exactly.
- `stop` shuts the machine down cleanly: the CMOS and the disk images are saved.
- The agent can also use the machine's own windows on the host: its menus, the settings dialog,
  message boxes and file dialogs (`ui_windows`, `ui_tree`, `ui_act`, `ui_screenshot`).
- While an agent drives it, the machine window shows an **Agent** panel: a pixel-art face that reacts to what
  the agent does (looks at the screen, types, sweats through long waits, gets dizzy on a reset).

See [docs/mcp.md](docs/mcp.md) for setting it up and the list of tools.

### Other Changes
- **Random MAC address**: a dice button next to the MAC address field generates a new address.
- **`--data-dir <folder>`** command-line option: uses the given data folder instead of the usual one.
- **Logs in every build**: each process writes a log in the `logs` folder of the data directory
  (`<machine>.log`, or `manager.log` for the manager), so a machine that hangs leaves a trace.
- The memory amount is kept when the machine model changes (an XT's 640 KB no longer becomes 640 MB).
- New AT machines get the Standard IDE controller, and drives cannot be set up while a machine has no
  disk controller (a BIOS could hang looking for a disk that nothing connects).
- Windows: a machine window that does not have the focus no longer takes the keys typed into another
  program.
- The dynamic recompiler no longer unrolls loops that read I/O ports, so BIOS delays that count port
  61h refresh toggles take the time they ask for (an IBM PS/ValuePoint boots in 31 s instead of 57 s).
- Fixed a hang when starting a machine with an IBM PC Fixed Disk Adapter (Xebec) or DTC 5150X hard
  disk controller.

Internal names are unchanged so existing setups keep working: the executable is still `pcem`, the
data folder is still `~/.pcem` and the plugin API is the same.

## Downloads
Ready-to-run packages are published on the [releases page](https://github.com/PSF1/metapc/releases).
MetaPC is in beta, so every release is marked **Pre-release**: the newest is the first one on the page.
Open its **Assets** and download the file for your system:
- **Linux** x86_64 and aarch64: the AppImage whose name ends in `x86_64` or `aarch64`, which runs
  on Ubuntu 20.04 and newer (and other distributions of the same age or newer). Make it executable
  (`chmod +x MetaPC-*.AppImage`) and run it.
- **Windows** x64 and arm64: the zip named `Windows-x64` or `Windows-arm64`, with `pcem.exe`
  and the DLLs it needs. Unzip it to a folder of its own and run `pcem.exe`.
- **macOS** arm64 (Apple Silicon): the zip named `macOS-arm64`, with `MetaPC.app`. It is not
  notarised, so the first time it has to be opened with right click > **Open**.

MetaPC keeps its machines and settings in `~/.pcem` (on Windows, `.pcem` in your user folder).

No ROM files come with MetaPC, but a machine can start without them: choose a 386 or later AT model and,
in the motherboard's settings, the Bochs BIOS from the **BIOS** list and the **VGA (free BIOS)** video
card (see [BIOS of Your Choice](#bios-of-your-choice)). A machine from
[a real motherboard](#machines-from-real-motherboards) can download its BIOS from The Retro Web.

Each push to the `dev` branch also builds these packages as artifacts of the
[Build workflow](https://github.com/PSF1/metapc/actions/workflows/build.yml) in GitHub Actions. They
are the newest code, untested by hand, and GitHub only lets signed-in users download them, for a
limited time.

## AI Use
Much of the code added in MetaPC was written with Claude (an AI model made by Anthropic), under
Pedro A. Pelaez's direction and testing. PCem does not accept AI generated or assisted code, so
**do not submit MetaPC changes to the PCem project**.

## License
MetaPC, like PCem, is licensed under GPL v2.0, see [COPYING](COPYING) for more details.

## Patch Submission
Issues and pull requests go to [PSF1/metapc](https://github.com/PSF1/metapc), not to PCem.

## Note about ROM Files
<b>NO COPYRIGHTED ROM FILES ARE INCLUDED NOR WILL THEY BE. PLEASE DO NOT ASK FOR THEM.</b>

## Links
- [Releases](https://github.com/PSF1/metapc/releases): ready-to-run packages for Linux, Windows and macOS.
- [Issues](https://github.com/PSF1/metapc/issues): bug reports and requests.
- [Changelog](CHANGELOG.md).
- [How to build MetaPC](docs/building.md).
- Documentation: [C plugins](docs/c-plugins.md), [MCP server](docs/mcp.md).
- [The Retro Web](https://theretroweb.com): the motherboard catalogue MetaPC searches.
- [PCem](https://pcem-emulator.co.uk/), the emulator MetaPC is based on.

### [MetaPC emulates the following hardware](SYSTEMS.md):
Hardware | Links
--- | ---
Systems | [8088](SYSTEMS.md#8088-based)<br/>[8086](SYSTEMS.md#8086-based)<br/>[286](SYSTEMS.md#286-based)<br/>[386](SYSTEMS.md#386-based)<br/>[486](SYSTEMS.md#486-based)<br/>[Pentium](SYSTEMS.md#pentium-based)<br/>[Super Socket 7](SYSTEMS.md#super-socket-7-based)<br/>[Socket 8](SYSTEMS.md#socket-8-based)<br/>[Slot 1](SYSTEMS.md#slot-1-based)
Graphics | [Basic](SYSTEMS.md#basic-cards)<br/>[Unaccelerated (S)VGA cards](SYSTEMS.md#unaccelerated-svga-cards)<br/>[2D accelerated SVGA cards](SYSTEMS.md#2d-accelerated-svga-cards)<br/>[3D accelerated SVGA cards](SYSTEMS.md#3d-accelerated-svga-cards)<br/>[3D only cards](SYSTEMS.md#3d-only-cards)
Sound | [Cards](SYSTEMS.md#sound-cards)
HDD Controller | [Cards](SYSTEMS.md#hdd-controller-cards)
Misc | [Cards](SYSTEMS.md#misc-cards)

### [Software Tested](TESTED.md):
- [DOS](TESTED.md#dos)
- [Windows](TESTED.md#windows)
- [Windows NT](TESTED.md#windows-nt)
- [OS/2](TESTED.md#os2)
- [Linux](TESTED.md#linux)
- [BeOS](TESTED.md#beos)
- [Applications](TESTED.md#applications)
- [Games](TESTED.md#games)
- [Demos](TESTED.md#demos)
- [Emulators](TESTED.md#emulators)
