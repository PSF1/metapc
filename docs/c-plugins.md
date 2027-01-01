# C Component Plugins

MetaPC can load components written in plain C. A plugin is source code that
MetaPC compiles with [TinyCC](https://repo.or.cz/tinycc.git) (libtcc) when a
machine first needs it. Anyone can read a plugin and change it without a
compiler or a rebuild of MetaPC: edit the files and start the machine again.

CPU cores (`kind = cpu`), motherboard chipsets (`kind = chipset`) and expansion
cards (`kind = card`) are C plugins. The first two were Lua plugins at first
(MetaPC no longer runs Lua); why C, and the measurements behind it:
[c-plugins-research.md](c-plugins-research.md).

The plugins:

| Plugin | What it runs |
|---|---|
| [`plugins/cpu/808x`](../plugins/cpu/808x/README.md) | the Intel 8088 and 8086: a copy of MetaPC's 808x core |
| [`plugins/cpu/186`](../plugins/cpu/186/README.md) | the Intel 80186 and 80188, which PCem never had ([below](#the-80186-and-80188)) |
| [`plugins/cpu/dynarec`](../plugins/cpu/dynarec/README.md) | a copy of the 386 dynamic recompiler, which the seven plugins below are built on (`base = dynarec`); it runs no CPU itself |
| `plugins/cpu/386` | the Intel and AMD 386SX and 386DX |
| `plugins/cpu/486` | the Intel and AMD 486 (SX, DX, DX2, DX4, Am5x86) |
| `plugins/cpu/cyrix` | the Cyrix 486SLC/DLC, Cx486, 5x86, 6x86, 6x86L, 6x86MX and MediaGX |
| `plugins/cpu/winchip` | the IDT WinChip and WinChip 2, and the VIA Cyrix III |
| `plugins/cpu/pentium` | the Intel Pentium and Pentium MMX, also two of them on a dual-processor board |
| `plugins/cpu/k6` | the AMD K6, K6-2, K6-III, K6-2+ and K6-III+ |
| `plugins/cpu/p6` | the Intel Pentium Pro, Pentium II and Celeron |
| [`plugins/cpu/nec`](../plugins/cpu/nec/README.md) | the NEC V20 and V30, with their 8080 emulation mode ([below](#the-nec-v20-and-v30)) |
| [`plugins/chipset/opti495`](../plugins/chipset/opti495/README.md) | the OPTi 82C495 chipset (AMI 386DX, MR 386DX): a copy of MetaPC's C code |
| [`plugins/chipset/opti802g`](../plugins/chipset/opti802g/README.md) | the OPTi 82C802G chipset, which PCem never had ([below](#the-opti-82c802g)) |
| [`plugins/chipset/suntac286`](../plugins/chipset/suntac286/README.md) | the Suntac ST62C00x chipset for the 286, which PCem never had ([below](#the-suntac-st62c00x)) |
| [`plugins/chipset/acc`](../plugins/chipset/acc/README.md) | the ACC Micro 2036, 2168 and 3221 chipsets (Packard Bell Legend 300SX, PB410A): a copy of MetaPC's C code |
| [`plugins/chipset/ali1429`](../plugins/chipset/ali1429/README.md) | the ALi M1429 chipset (AMI 486 clone, AMI WinBIOS 486): a copy of MetaPC's C code |
| [`plugins/chipset/cs8230`](../plugins/chipset/cs8230/README.md) | the Chips and Technologies CS8230 chipset (ECS 386/32, Samsung SPC-6000A): a copy of MetaPC's C code |
| [`plugins/chipset/neat`](../plugins/chipset/neat/README.md) | the Chips and Technologies NEAT chipset (AMI 286 clone, DTK 386SX clone): a copy of MetaPC's C code |
| [`plugins/chipset/sl82c460`](../plugins/chipset/sl82c460/README.md) | the Symphony Labs SL82C460 chipset (Elonex PC-425X): a copy of MetaPC's C code |
| [`plugins/chipset/vl82c480`](../plugins/chipset/vl82c480/README.md) | the VLSI VL82C480 chipset (IBM PS/1 model 2133): a copy of MetaPC's C code |
| [`plugins/chipset/wd76c10`](../plugins/chipset/wd76c10/README.md) | the Western Digital WD76C10 chipset (Amstrad MegaPC): a copy of MetaPC's C code |
| [`plugins/chipset/um866x`](../plugins/chipset/um866x/README.md) | the UMC UM8669F Super I/O (Award 430VX PCI) and UM8881F/UM8886F PCI bridges: a copy of MetaPC's C code |
| [`plugins/chipset/fdc37c669`](../plugins/chipset/fdc37c669/README.md) | the SMSC FDC37C669 Super I/O (Tyan S1564D Tomcat IV, FIC VA-503+): a copy of MetaPC's C code |
| [`plugins/chipset/fdc37c665`](../plugins/chipset/fdc37c665/README.md) | the SMSC FDC37C665 Super I/O (Intel Premiere/PCI, NexCom PEAK 6020): a copy of MetaPC's C code |
| [`plugins/chipset/fdc37c932fr`](../plugins/chipset/fdc37c932fr/README.md) | the SMSC FDC37C932FR Super I/O (Epox P55-VA): a copy of MetaPC's C code |
| [`plugins/chipset/pc87306`](../plugins/chipset/pc87306/README.md) | the National PC87306 Super I/O (Intel Advanced/EV, Advanced/ZP, Packard Bell PB570, Itautec Infoway Multimidia): a copy of MetaPC's C code |
| [`plugins/chipset/pc87307`](../plugins/chipset/pc87307/README.md) | the National PC87307 Super I/O (Intel VS440FX): a copy of MetaPC's C code |
| [`plugins/chipset/w83877`](../plugins/chipset/w83877/README.md) | the Winbond W83877F (ASUS P/I-P55T2P4, P/I-P55TVP4) and W83877TF (FIC VA-503+) Super I/O: a copy of MetaPC's C code |
| [`plugins/chipset/w83977tf`](../plugins/chipset/w83977tf/README.md) | the Winbond W83977TF Super I/O (Gigabyte GA-686BX): a copy of MetaPC's C code |
| [`plugins/chipset/i82091aa`](../plugins/chipset/i82091aa/README.md) | the Intel 82091AA Super I/O (Packard Bell PB520R): a copy of MetaPC's C code |
| [`plugins/chipset/f82c710`](../plugins/chipset/f82c710/README.md) | the C&T F82C710 Super I/O, with its PS/2 mouse port (Amstrad PC5086, Hyundai Super-286TR): a copy of MetaPC's C code |
| [`plugins/chipset/compaq`](../plugins/chipset/compaq/README.md) | the memory remapping of the Compaq Deskpro 386: a copy of MetaPC's C code |
| [`plugins/chipset/i430lx`](../plugins/chipset/i430lx/README.md) | the Intel 430LX chipset (Intel Premiere/PCI, Packard Bell PB520R): a copy of MetaPC's C code |
| [`plugins/chipset/i430fx`](../plugins/chipset/i430fx/README.md) | the Intel 430FX chipset (Intel Advanced/EV, Advanced/ZP, Packard Bell PB570, Itautec Infoway Multimidia): a copy of MetaPC's C code |
| [`plugins/chipset/i430hx`](../plugins/chipset/i430hx/README.md) | the Intel 430HX chipset (ASUS P/I-P55T2P4, Tyan S1564D): a copy of MetaPC's C code |
| [`plugins/chipset/i430vx`](../plugins/chipset/i430vx/README.md) | the Intel 430VX chipset (Shuttle HOT-557, Epox P55-VA, ASUS P/I-P55TVP4): a copy of MetaPC's C code |
| [`plugins/chipset/i440fx`](../plugins/chipset/i440fx/README.md) | the Intel 440FX chipset (Intel VS440FX, NexCom PEAK 6020): a copy of MetaPC's C code |
| [`plugins/chipset/i440bx`](../plugins/chipset/i440bx/README.md) | the Intel 440BX chipset, with its AGP bridge (Gigabyte GA-686BX): a copy of MetaPC's C code |
| [`plugins/chipset/mvp3`](../plugins/chipset/mvp3/README.md) | the VIA Apollo MVP3 chipset, with its AGP bridge (FIC VA-503+): a copy of MetaPC's C code |
| [`plugins/chipset/scamp`](../plugins/chipset/scamp/README.md) | the VLSI SCAMP chipset (Commodore SL386SX-25, Samsung SPC-6033P): a copy of MetaPC's C code |
| [`plugins/chipset/acer386sx`](../plugins/chipset/acer386sx/README.md) | the chipset of the Acer 386SX25/N, with the board's ports that turn its parts on and off: a copy of MetaPC's C code |
| [`plugins/chipset/sis496`](../plugins/chipset/sis496/README.md) | the SiS 496/497 chipset (Award SiS 496/497): a copy of MetaPC's C code |
| [`plugins/chipset/dells200`](../plugins/chipset/dells200/README.md) | the chipset registers of the Dell System 200: a copy of MetaPC's C code |
| [`plugins/chipset/intel_board`](../plugins/chipset/intel_board/README.md) | the board registers (switches, port 92h, a timer) of the Intel Premiere/PCI, Advanced/EV and Advanced/ZP, and the Packard Bell PB520R, PB570 and Itautec Infoway Multimidia: a copy of MetaPC's C code |
| [`plugins/chipset/piix`](../plugins/chipset/piix/README.md) | the Intel PIIX, PIIX3 and PIIX4 south bridges (the boards with an Intel 430FX, 430HX, 430VX, 440FX or 440BX): a copy of MetaPC's C code |
| [`plugins/chipset/vt82c586b`](../plugins/chipset/vt82c586b/README.md) | the VIA VT82C586B south bridge (FIC VA-503+): a copy of MetaPC's C code |
| [`plugins/chipset/sio`](../plugins/chipset/sio/README.md) | the Intel 82378IB SIO, a PCI-to-ISA bridge (Intel Premiere/PCI, Packard Bell PB520R): a copy of MetaPC's C code |
| [`plugins/chipset/cmd640`](../plugins/chipset/cmd640/README.md) | the CMD640B IDE controller (Packard Bell PB520R): a copy of MetaPC's C code |
| [`plugins/chipset/apic`](../plugins/chipset/apic/README.md) | the local APICs of two Pentiums (Tyan S1564D) or Pentium Pros (NexCom PEAK 6020): a copy of MetaPC's C code |
| [`plugins/chipset/ioapic`](../plugins/chipset/ioapic/README.md) | the Intel 82093AA I/O APIC (Tyan S1564D, NexCom PEAK 6020): a copy of MetaPC's C code |
| [`plugins/chipset/scat`](../plugins/chipset/scat/README.md) | the C&T SCAT and SCATsx chipsets (Award 286, GW-286CT, Hyundai Super-286TR, Samsung SPC-4200P/4216P/4620P, Goldstar GDC-212M, KMX-C-02): a copy of MetaPC's C code |
| [`plugins/chipset/headland`](../plugins/chipset/headland/README.md) | the Headland HT18 chipset (Trigem 286M, Arche AMA-932J, AMI 386SX): a copy of MetaPC's C code |
| [`plugins/card/cms`](../plugins/card/cms/README.md) | the Creative Music System / Game Blaster sound card: a copy of MetaPC's C code |

## Building

C plugins need libtcc. TinyCC is not packaged for MSYS2 (nor, at the commit
used, anywhere else), so build it once with `tools/build-tinycc.sh <prefix>`,
which builds the commit used (`79ba990` of the `mob` branch) and installs it
in `<prefix>`.

Then configure MetaPC with `-DPCEM_TINYCC=ON -DTINYCC_ROOT=<prefix>`. The
option is off by default. Without it, MetaPC has no C plugins and every CPU
runs on the built-in cores. Every release package (`.github/workflows/build.yml`)
is built with it.

The install step puts these next to the plugins (`bin/plugins/c` on Windows,
`share/pcem/plugins/c` elsewhere):

| Path | What it is |
|---|---|
| `cpu/<name>/`, `chipset/<name>/`, `card/<name>/` | each plugin, in its kind's directory (as `plugins/` in the source tree) |
| `include/private`, `include/public` | the plugin SDK: MetaPC's headers, as the build used them |
| `include/libc` | the C library headers plugins use on Linux and macOS |
| `tcc/` | TinyCC's own headers and run-time library |

On Windows, `libtcc.dll` goes next to `pcem.exe`. On Linux and macOS libtcc is
linked into MetaPC. In the macOS app the same tree is in
`MetaPC.app/Contents/Resources/plugins/c`.

### The C library

On Windows, plugins see TinyCC's own C library headers (MinGW's). Their
`fenv.h` gives the rounding modes as x87 control word bits, which MetaPC's C
library (UCRT) numbers otherwise, so the `fesetround()` plugins get on
Windows takes TinyCC's values. On Linux
and macOS the system's headers are often not installed (they come with the
development tools), so plugins are compiled with `-nostdinc -nostdlib`
against the SDK's own, `includes/libc`: they declare only the C library
functions MetaPC gives plugins (the first part of
`includes/private/cplugin/c-exports.h`), with the constants that differ
between hosts (`fenv.h`, `sys/mman.h`, `unistd.h`). TinyCC's run-time
library (`libtcc1.a`) is linked in after the plugin's files and MetaPC's
functions, so it never brings in a copy of one of those. A plugin that needs
another C library function needs it added to both places.

TinyCC has no `__builtin___clear_cache`, and its run-time library has
`__clear_cache` on Linux only, so on arm64 hosts MetaPC gives plugins
`__clear_cache` too (it makes code a plugin has just written visible to the
processor). A plugin declares it itself, as gcc and clang know it without a
declaration.

The dynarec plugin carries the dynarec's x86-64 and arm64 backends (each
file is compiled only on its host), so its `plugin.ini` and those of the
plugins built on it say `hosts = x86_64, arm64`. On arm64 it is checked on GitHub's runners only:
the "C plugin diff" workflow (`.github/workflows/cdiff.yml`, started by hand)
runs `tools/cdiff-suite.sh` on Linux aarch64, Windows arm64 and macOS arm64,
and on Linux x86_64 for comparison.

## Where plugins are found

1. `<plugin path>/c/<name>/`: the user's own. A plugin here replaces an
   installed one with the same name, so a changed copy can be tried without
   touching the installed one. A copy with `enabled = 0` turns the installed
   plugin off: its CPUs run on the built-in cores, its chipsets and cards on
   their built-in code.
2. `plugins/c/<kind>/<name>/` next to the executable (`<kind>` is `cpu`,
   `chipset` or `card`), `../share/pcem/plugins/c/<kind>/` on Linux, or the install
   prefix the build was made for.

A directory is a plugin if it holds a `plugin.ini`. A directory without one
is looked into one level down, so a user's plugin can be at
`<plugin path>/c/<name>/` or at `<plugin path>/c/<kind>/<name>/`.

## A plugin

```ini
name = nec
kind = cpu
api = 2
enabled = 1
description = ...
types = V20 like 8088, V30 like 8086
implements = V20, V30
model = 8088, 8088/8, V20/8, V20
model = 8086, 8086/8, V30/8, V30
hosts = x86_64, arm64
```

```ini
name = pentium
kind = cpu
api = 4
base = dynarec
implements = Pentium, PentiumMMX
hosts = x86_64, arm64
```

- `implements` lists the CPU types the plugin runs in place of the built-in
  core, by the names in `src/cpu/cpu_plugins.c` (`8088`, `8086`, `286`, ...
  `K6-2+`), or types from `types`. Every model of those types runs on the
  plugin. When two plugins implement the same type, the first one found
  keeps it.
- `types` (API 2) defines CPU types MetaPC has no core for, each set up by
  the rest of MetaPC exactly like the built-in type after `like` (bus width,
  clock, which structures exist). Its models keep that built-in type in the
  CPU tables, so MetaPC's C code never sees the new type; only plugins do (in
  `implements` and in `model`). The new types are numbered after the
  built-in ones.
- `model` (API 2, one line per model) adds a model to a CPU table that
  machines offer (named as in `src/cpu/cpu_tables.c` without `cpus_`:
  `8088`, `286`, `i486`, `K6_SS7`, ...): a copy of the model named second,
  with the name given third, of the type given fourth (left out: the type of
  the model it copies; it must be a type set up like it). Any of
  `speed=` (Hz), `multi=`, `pci_speed=`, `cpuid_model=` and `edx_reset=` may
  follow to change those. It appears in the CPU list of every machine that
  offers the table, after the built-in models, and always runs on the
  plugin that added it.
- `enabled = 0` leaves the plugin out: its CPUs run on the built-in cores,
  and its models are not offered.
- `hosts` lists the host processors the plugin runs on (`x86_64`, `arm64`);
  on any other it is left out. Without it, the plugin is tried on every
  host.
- `base` (API 4) builds the plugin on another plugin's code: see
  [Plugins built on another](#plugins-built-on-another).

A plugin that is enabled and loaded always runs the CPUs it implements, on
single and multiprocessor boards alike: no setting of the machine sends
them back to the built-in code. A plugin follows the machine's settings
itself: the seven 386-to-P6 plugins recompile when the "Dynamic
recompiler" box is on (`cpu_use_dynarec`; the box is offered for a CPU
that supports the recompiler and always on for one that requires it) and
interpret when it is off, as the built-in core does.

Machine configurations store the position of the CPU in its table, so
plugins are found in name order and their models go in in the order of their
lines. If the plugin that added a model is taken out, a machine configured
with that model starts with the first CPU of its table instead, and its log
says so. If a plugin's models are in but it does not compile, they run on
the built-in core of the type they copy.

Every `.c` file in the directory and its subdirectories is compiled, in name
order. Every directory of the plugin is on the include path, ahead of the
SDK. So a header the plugin has a copy of is the plugin's own, and every other
header is MetaPC's. MetaPC predefines what its own build defines and its
headers test (`RELEASE_BUILD`, `WIN32`/`WIN64`, ...), plus
`METAPC_C_PLUGIN=<API version>`.

A CPU plugin defines:

| Function | What MetaPC uses it for |
|---|---|
| `void metapc_cpu_exec(int cycles)` | Run the CPU for that many cycles, as `exec386_dynarec()` or `exec386()` does. Required. |
| `int metapc_cpu_init(void)` | Called once the plugin is loaded. Non-zero refuses the plugin. |
| `void metapc_cpu_reset(void)` | The CPU was reset (`codegen_reset()`), or the core runs again after other cores ran. Forget translated code. |
| `void metapc_cpu_run(void)` | (API 4) Run blocks until the CPU has used up its cycles (`cycles <= 0`), as `exec386_dynarec_run()` does. A dual-processor board (`src/cpu/smp.c`) runs the other CPU's turns through it, from inside `metapc_cpu_exec()`, on the plugin's copy for that CPU (see below). A core without it does not run the CPUs of such a board: the built-in core does. |

### Plugins built on another

With `base = NAME` (API 4), a plugin compiles the files of plugin `NAME`
together with its own, and `NAME`'s base's files too if it has one. A file of
its own replaces the base's file at the same path within the plugin: a
plugin with only `codegen/codegen.c` of its own is the base with that file
changed. Its own directories come ahead of the
base's on the include path. (A base's `.c` file still finds a header in its
own directory first, as C's `#include "..."` does: to change such a header,
the plugin needs its own copy of the `.c` files next to it too.)

Only files come from the base, nothing of its `plugin.ini`: the plugin gives
its own `implements`, `hosts` and so on. A base that implements
nothing (`plugins/cpu/dynarec`) is only there to be built on and runs nothing
itself. The base must be loaded, that is found, enabled and for this host:
otherwise the plugin does not compile, its log says why, and its CPUs run on
the built-in core. So `enabled = 0` in the dynarec plugin turns off all seven
plugins built on it, and `enabled = 0` in one of them turns off that family
only.

Each plugin built on a base is compiled on its own, the first time one of its
CPUs runs, with its own copy of the code and of the code's variables.

### Chipset plugins

```ini
name = opti495
kind = chipset
api = 3
enabled = 1
description = ...
implements = opti495
```

`implements` lists the chipsets the plugin sets up in place of their C code,
by the names in `chipset_names` in `src/cplugin/c-plugins.c`: the chipsets
whose C code asks for a plugin when the machine starts (`opti495`), and the
chipsets with no C code at all, which only a plugin provides (`opti802g`).
One plugin can implement several chipsets (`plugins/chipset/acc` has three):
`metapc_chipset_start()` is told which one starts. When two plugins
implement the same chipset, the first one found keeps it.
A chipset plugin needs `api = 3` and has no `types` or `model` lines.

A chipset plugin defines:

| Function | What MetaPC uses it for |
|---|---|
| `int metapc_chipset_start(const char *name)` | The machine starts or is reset with chipset `name`, where the chipset's C code would set it up. All the ports of the machine before have been taken out: set the chipset's ports (`io_sethandler()`) and put it in its state after a reset. Non-zero if it cannot. Required. |
| `int metapc_chipset_init(void)` | Called once the plugin is loaded. Non-zero refuses the plugin. |
| `void metapc_chipset_reset(const char *name)` | The PC was reset where the C code of chipset `name` resets it without starting the machine again: put it in its state after a reset. Only the ALi M1429 (`ali1429_reset()`, on every reset of the PC, also right after a start) and the i430FX, i430HX, i430VX, i440FX and i440BX (`i430fx_reset()`, `i430hx_reset()`, `i430vx_reset()`, `i440fx_reset()`, `i440bx_reset()`, when the PIIX resets the PCI bus) have such a reset. Optional. |

The plugin is compiled the first time a machine with one of its chipsets
starts. If it does not compile, or `metapc_chipset_start()` fails, it is
dropped and the chipset is set up by its C code from then on (a chipset with
no C code is then missing, and the BIOS does not start); the port handlers a
failed start had set are taken out again. Keep the chipset's registers in the
plugin's own static variables: start from
[`plugins/chipset/opti495`](../plugins/chipset/opti495/opti495.c), the smallest one.

### Card plugins

```ini
name = cms
kind = card
api = 5
enabled = 1
description = ...
implements = cms
```

`kind = card` is for any expansion card: sound, video, or another. `implements`
lists the cards the plugin runs in place of their C code, by the names in `cards`
in `src/cplugin/c-plugins.c`. A card plugin needs `api = 5` and has no `types` or
`model` lines. It defines one function:

| Function | What MetaPC uses it for |
|---|---|
| `device_t *metapc_card_device(const char *name)` | The device of card `name`: a `device_t` ([`device.h`](../includes/private/plugin-api/device.h)), as the C code of every card in MetaPC has. NULL if it has none. Required. |

So a card's C file becomes a plugin almost as it is. MetaPC takes these
functions of the plugin's `device_t`:

| Function | When |
|---|---|
| `void *init()` | A machine with the card starts (or starts again): add the card's ports, memory, timers and sound, and return its instance. NULL if it cannot. Required. |
| `void close(void *p)` | The machine stops, or is about to start again: free the instance. |
| `void speed_changed(void *p)` | The CPU's speed changed: work the card's timings out again. |
| `void force_redraw(void *p)` | The window needs the whole picture (a video card). |
| `void add_status_info(char *s, int max_len, void *p)` | Text for the machine's status window. |

The name, the flags, the settings (`config`) and `available()` are always those of
the card's C code. The settings dialog lists the cards and shows their settings
with no plugin compiled, and the machines' configurations are the same whether a
card runs on its plugin or not. The plugin reads the settings with
`device_get_config_int()`, as the C code does.

The plugin is compiled the first time a machine with one of its cards starts. If
it does not compile, has no device for the card, or its `init` returns NULL, it is
dropped and the card runs on its C code from then on. The port handlers of an
`init` that fails are taken out again. Nothing else is: an `init` that can fail
does so before it adds a memory mapping, a timer or a sound handler. Keep the
card's state in its instance and not in static variables, as the C cards do.
Include `<stdlib.h>`: TinyCC takes a `malloc()` it has seen no declaration of to
return an `int`, without a warning, and the instance's address is cut short.
A card plugin is compiled once for all the CPUs of the machine, and needs no locks
in its handlers, as a chipset plugin (below).

MetaPC finds the plugin in `device_add()`, by the name of the card's `device_t`.
To let another card have a plugin, add its name to `cards`; its C code does not
change. What each kind of card needs from MetaPC, and what is not given to plugins
yet (add it to `c-exports.h` with the first card that uses it):

| A card's | Functions | Given to plugins |
|---|---|---|
| ports | `io_sethandler()`, `io_removehandler()` | yes |
| memory | `mem_mapping_add()`, `mem_mapping_set_addr()`, `mem_mapping_enable()`, `mem_mapping_disable()`; `mem_mapping_remove()` | all but the last |
| timers | `timer_add()`, `timer_enable()`, `timer_disable()`, and those inline in `timer.h` | yes |
| settings | `device_get_config_int()`; `device_get_config_string()` | the first |
| interrupts | `picint()`; `picintc()` | the first |
| sound | `sound_add_handler()`, `sound_pos_global` | yes |
| audio inputs, MIDI, game port | `audio_route.h`, `midi_write()`, `gameport_add()` | no |
| FM synthesis | `sound_opl.h`: the OPL chips stay in MetaPC | no |
| DMA | `dma_channel_read()`, `dma_channel_write()` | no |
| BIOS | `rom_init()` | no |
| PCI and AGP, MCA | `pci_add()`, `pci_set_irq()`; `mca_add()` | no |
| screen output | `buffer32`, `video_blit_memtoscreen()`, `updatewindowsize()`, `video_wait_for_buffer()`, the palettes and fonts of `video.h` | no |

Three things to look at before a video card is moved:

- A plugin's code is not optimised (TinyCC), and a video card draws every pixel:
  measure it, first with a small one (MDA). A card that shares `svga_t` can keep the
  drawing in MetaPC (`vid_svga.c`, `vid_svga_render.c`) and have only its registers
  and its blitter in the plugin.
- Other code calls some cards directly, past their `device_t`: the Acer 386SX's
  chipset turns its OTI-067 on and off with `oti067_enable_disable()`. Such a call
  would reach the C code's function with the plugin's instance, so it has to go to
  the plugin first (as `apic_plugin` does for the APICs).
- What a card shares with MetaPC by a structure (`svga_t`, `opl_t`) goes in the
  layout check of `c-plugins.c`, as `device_t` is.

## What a plugin can use

[`includes/private/cplugin/c-exports.h`](../includes/private/cplugin/c-exports.h)
lists what MetaPC gives plugins: functions, variables, and opcode tables.
Everything on the list is MetaPC's, and a plugin must not define it. A plugin
defines everything else itself.

- **Functions** are linked to MetaPC's own.
- **Variables** are reached through a pointer. Each name is a macro,
  `NAME` → `(*metapc_host_NAME)`, so a header's `extern cpu_state_t cpu_state;`
  declares the pointer, and MetaPC fills the pointer in after loading. On a
  board with more than one CPU, a CPU core is compiled once more for each
  CPU after the first, the first time that CPU runs: in that copy the
  pointers of the CPU's own variables (`cpu_state`, `cr0`, the lookup tables,
  the opcode table pointers...) point at that CPU's, so the code needs no
  change, and its own static variables are that CPU's too. A chipset plugin is
  compiled once, for all the CPUs: there those names (`smp_cpu`, `tsc`,
  `cpu_state`...) are the running CPU's each time they are used, as in
  MetaPC's own code (a macro that calls a function, `NAME` →
  `(*metapc_host_NAME())`). So a
  plugin must not use a listed variable's name for anything else: a field, a
  local, or a parameter. A few are listed under another name for that
  reason: MetaPC's instruction count `ins` is `metapc_ins`, and the dynarec's
  `codegen_set_rounding_mode()` (the host's rounding mode for x87
  instructions) is `metapc_codegen_set_rounding_mode()`, as the K6-2 plugin
  has its own.
- **808x-class cores** share the built-in 808x core's state with it
  (`x808x`: the prefetch queue and the bus and timer bookkeeping, plus
  `easeg`, `is8086`, the NMI latch...), so either can take over from the
  other, and run the 8087 through `cpu808x_fpu_op(opcode, modrm)`.
- **Cards** (API 5) use the ports, memory mappings, timers and settings that
  chipsets use, below, and play their sound with `sound_add_handler()`: MetaPC
  asks the handler for each buffer of samples, which the card fills up to
  `sound_pos_global`, the sample being played ([`sound.h`](../includes/private/sound/sound.h)).
- **Opcode tables.** A plugin may have its own `ops_386`, `dynarec_ops_386`,
  and so on. While the plugin runs, any table pointer (`x86_opcodes`, ...)
  that points at MetaPC's table points at the plugin's table of the same name.
- **Chipsets** (API 3) use what MetaPC's C chipsets use: `io_sethandler()`
  and `io_removehandler()` for their ports, `mem_set_mem_state()` for where
  reads and writes of a memory range go (the RAM, the bus, or nowhere),
  `flushmmucache()`/`flushmmucache_nopc()` after a change of the memory map,
  `cpu_cache_ext_enabled` with `cpu_update_waitstates()` for the board's
  cache, `mem_a20_alt` with `mem_a20_recalc()` for the A20 gate of port 92h,
  `softresetx86()` and `cpu_set_edx()` for a CPU reset, `mem_size`,
  `mem_mapping_set_addr()` and `mem_mapping_set_exec()` on `ram_mid_mapping`
  (with `ram`) for the RAM from A0000h up, and RAM windows: `mem_window(index, base, size, ram_offset, ram_size)`
  ([`mem_window.h`](../includes/private/memory/mem_window.h)) shows the RAM
  from `ram_offset` at `[base, base + size)` above 1 MB, repeated every
  `ram_size` bytes, or nothing there if `ram_size` is 0, the way a chipset's
  DRAM bank decoding does; the accesses go straight to the RAM. The windows
  go when the machine starts again. A PCI chipset gives the functions that
  read and write its cards' configuration space with `pci_add_specific()`,
  and what it does when the CPU enters and leaves System Management Mode
  with `smram_enable` and `smram_disable` (cleared when the machine starts).
  One with an AGP slot tells the bus behind its bridge its number with
  `pci_set_agp_bus()`, and sets the graphics aperture and its table with
  `agp_gart_init()`, `agp_gart_set_aperture()` and `agp_gart_set_table()`
  ([`agp.h`](../includes/private/bus/agp.h)).
  A chipset with a reset port of its own resets the PC with `resetx86()`,
  `keyboard_at_reset()` and `ide_reset_devices()`, or the CPU alone with
  `softresetx86()`.
  A south bridge (PIIX, VT82C586B) sets the IRQs of the four PCI interrupts with
  `pci_set_irq_routing()`, turns the IDE channels on and off
  (`ide_pri_enable()`, `ide_sec_enable()`, ...), asks for a system management
  interrupt with `x86_smi_trigger()`, turns the PC off with
  `stop_emulation_now()`, and has the IDE bus master of MetaPC
  ([`ide_sff8038i.h`](../includes/private/ide/ide_sff8038i.h)) on an
  `sff_busmaster_t[2]` of its own: `sff_bus_master_init()` has the drives'
  transfers go through it, and `sff_bus_master_read()` and
  `sff_bus_master_write()` are the handlers of its ports. A power management
  timer counts `tsc` against `cpu_get_speed()`. A PCI chip that boards wire
  differently finds its card number in `chipset_pci_card`, and what of
  the north bridge its reset port resets in `chipset_pci_reset` (to call),
  both set by its C code just before the start
  ([`c-plugins.h`](../includes/private/cplugin/c-plugins.h)); the slots'
  interrupts are set by the C code. On a board whose CPUs run at the same time
  only one CPU at a time is in a port or PCI handler, and the timers and the
  drives' transfers run while they all wait: a chipset plugin needs no locks.
  The exception is the plugin of the local APICs, whose part for the CPU core
  (`cpu_apic_irq_pending`, `cpu_apic_irq_ack`, `cpu_apic_nmi_pending` and
  `cpu_apic_nmi_ack` of [`cpu_irq.h`](../includes/private/cpu/cpu_irq.h)) is
  called with no lock: what changes something there takes `smp_io_lock()` while
  `smp_concurrent` is set. The CPU core calls it only while `cpu_apic_waiting[]`
  is not zero for the CPU or a pin of the board is up; it is 1 when the plugin
  starts, and one that clears it must set it, after the bits, whenever
  something waits. The APICs' plugins give MetaPC their functions in
  their start, in `apic_plugin` and `ioapic_plugin`
  ([`apic.h`](../includes/private/cpu/apic.h),
  [`ioapic.h`](../includes/private/models/ioapic.h)), through which the
  multiprocessor scheduler, the board and each other call them, on the plugin or
  on the C code (`apic_bus_message()`, `apic_match()`, `ioapic_eoi()`); what the
  board has is in `chipset_apic_cpus`, `chipset_ioapic_base` and
  `chipset_ioapic_id`.
  Memory of the board's own, with handlers of the chipset's, is added with
  `mem_mapping_add()`; its handlers note the pages they reach as RAM
  accesses do (`addreadlookup()`, `addwritelookup()` with
  `mem_logical_addr`) and write the RAM through `mem_write_ramb_page()`,
  `mem_write_ramw_page()` and `mem_write_raml_page()` (with `pages`).
  A chipset that maps all of the RAM and the BIOS itself (SCAT, Headland)
  turns MetaPC's own mappings off (`ram_low_mapping`, `ram_high_mapping`,
  `bios_mapping`, with `mem_mapping_enable()` and `mem_mapping_disable()`),
  reads the BIOS through `mem_read_bios()`, `mem_read_biosw()` and
  `mem_read_biosl()` (with `rom` and `biosmask`) and ignores writes with
  `mem_write_null()`, `mem_write_nullw()` and `mem_write_nulll()`. It can
  tell the boards apart by `romset` (the `ROM_` numbers of `ibm.h`), and
  read the keyboard controller's A20 gate (`mem_a20_key`), the wait states
  (`cpu_waitstates`) and the turbo (`cpu_get_turbo()`), and slow the CPU
  down when not in turbo (`cpu_set_nonturbo_divider()`).
  One that shows the RAM otherwise while its DRAMs are not set as they are
  (SCAMP) gives MetaPC's mapping of the low RAM handlers of its own with
  `mem_mapping_set_handler()` and `mem_mapping_set_p()`, and the usual ones
  (`mem_read_ram()`, `mem_write_ram()` and their word and long versions)
  once they are.
  One of a board with a video chip on it (Acer 386SX) turns the chip on and
  off with a function of that board (`acer386sx_video_enable()`).
  One that also has the PCI interrupts (SiS 496/497) says which IRQ each PCI
  interrupt line goes to and which line each slot's INTA is
  (`pci_set_irq_routing()`, `pci_set_card_routing()`), and gives the 8259s
  their edge/level registers at 4D0h and 4D1h (`pic_init_elcrx()`).
  A board's switches that say how fast the CPU is (Intel boards) are read from
  the CPU model the machine has (`cpu_s`, a `CPU` of `cpu.h`). A timer that a
  port reads the time left of (`timer_set_delay_u64()` and
  `timer_get_remaining_us()`, inline in `timer.h`) takes the time of the access
  from the CPU's `cycles`, as the PIT does (`PITCONST`).

When the plugin is loaded, MetaPC checks that the plugin sees `cpu_state_t`,
`page_t`, `x86seg`, `CPU` and `device_t` laid out as MetaPC does. A stale SDK, or a copy
of a header that changed a structure, refuses the plugin.

If a plugin fails to compile or link, MetaPC drops it, logs why (the first
compiler messages included), and runs its CPUs on the built-in cores.

## Tests

`tests/cpu808x`, `tests/cpu186` and `tests/cpunec` check the 808x-class
plugins (see [below](#testing-the-808x-class-plugins)), and `test-808x plugins`
the parts of the plugin API CPU plugins use (`types`, `model`, `base`,
`metapc_cpu_run()`, refused and broken plugins:
`tests/cpu808x/plugins`).

`tests/cpu386` (`test-386`, built with `PCEM_TINYCC`):

- `test-386 hash WORKLOAD --core c --cplugin plugins/cpu/dynarec,plugins/cpu/k6`:
  a workload on the plugin, the same hash as `--core dynarec`; `--core
  c-interp`, the plugin with the recompiler off, the same hash as `--core
  interp`. `--cplugin` takes the plugin and the plugins it is built on;
  `--cpu TABLE:MODEL` (`Pentium:Pentium MMX 233`) and `--fpu NAME` pick
  another CPU than the K6-2+. `tests/cpu386/same_hash.cmake` compares both
  pairs for one model of each CPU type of the seven plugins (the
  `cpu386-c-plugin-*` tests).
- `test-386 check ops --core dynarec|c`: every instruction the recompiler
  translates, in a translated block, against MetaPC's interpreter: about
  26000 cases in several modes, with other operands in each run, faults, and
  code that was written over. An instruction added to the recompiler without
  a case fails the test. `check ops:N` runs case N and says what it does.
  See `tests/cpu386/test_ops.c`.
- `test-386 singlestep 80386 tests/singlestep/data --core dynarec|interp|c|c-interp`: 47,000
  single-instruction tests captured from a real 386EX, and `singlestep 80286` 32,600 from a real 80286.
  `--known` gives the list of differences known, with their reasons. See
  [`tests/singlestep/README.md`](../tests/singlestep/README.md).
- `test-386 x87 tests/cpu386/data/x87.txt.gz --known tests/cpu386/data/known-x87.txt --core ...`: 37,000 tests of the
  x87 captured from a real CPU. See [`tests/cpu386/data/README.md`](../tests/cpu386/data/README.md).
- `--core hardware`, on x86-64 Windows with the Windows Hypervisor Platform turned on, is the host's own CPU, in a
  virtual machine: `check pmode` and `check ops` with it check the tests themselves against a real chip.
- `test-386 chip IMAGE`: what a real PC did, brought back on the floppy of [`tests/chip`](../tests/chip/README.md),
  against a core.
- `test-386 cdiff-run SEED FILE --core dynarec|c|interp|c-interp [--cplugin DIR]` runs one
  random program on one core and writes the state after every slice of
  emulated time (the whole CPU state, the cycle count included) and the RAM
  at the end; `test-386 cdiff-compare FILE1 FILE2` compares two runs. Each
  run is a process of its own, because the C cores keep state between runs
  in static variables. A run that crashes (random code can crash the C core
  itself) writes what it has: both crashing in the same slice is a match.
  A run that spends 10 s in one slice hangs and counts as a crash there (on
  ARM a division by zero does not trap, so such code can loop for ever).
  `tools/cdiff-suite.sh` runs a seed that differs again: when a core does
  not give the same result twice (random code can make it depend on the
  host's addresses, and on arm64 so does where a full block ends), the seed
  is undefined, not a difference.
  The test leaves out what the C dynarec does not define: NaNs (3DNow! with
  NaN operands, whose result depends on the C compiler). See `tests/cpu386/test_cdiff.c`.
  `CDIFF_CPU=TABLE:MODEL` and `CDIFF_FPU=NAME` run the suite on another CPU
  than the K6-2+ (`CDIFF_CPU="Pentium:Pentium MMX 233" sh
  tools/cdiff-suite.sh build/tests/test-386 plugins/cpu/dynarec,plugins/cpu/pentium`);
  `CDIFF_INTERP=1` compares the plugin's interpreter with MetaPC's
  (`--core c-interp` against `--core interp`).

`tests/chipset` (`test-chipset`, built with `PCEM_TINYCC`) checks the
chipset plugins: see [below](#testing-a-chipset-plugin). `tests/card` (`test-card`)
checks the card plugins: see [below](#testing-a-card-plugin).

`tests/machine/cplugin_machines.py` runs the plugins in whole machines (an
IBM XT with an 8088, 80188 or V20; 386, 486, Super Socket 7, Socket 8 and
Slot 1 boards with a model of each kind the seven dynarec plugins run)
booting the MetaPC test BIOS (`src/testbios`), and compares them with the
built-in cores on the same machines. `tests/machine/smp_machines.py` runs
the dual-Pentium Tyan S1564D and the dual-Pentium Pro NexCom PEAK 6020 on
their CPU plugins and on the built-in core,
with its APICs on their plugins and on the built-in code.
They need an installed MetaPC and no ROMs; see `tests/machine/README.md`.

## The 80186 and 80188

[`plugins/cpu/186`](../plugins/cpu/186/README.md) adds a CPU PCem never had: the Intel 80186 and
80188, as if put in a PC/XT or 8086 machine in place of its 8086/8088. It defines the CPU types
`80186` (set up like the 8086: 16-bit bus) and `80188` (like the 8088: 8-bit bus), and adds the
models `80186/8`, `80186/10`, `80186/12` and `80186/16` to the 8086 machines' CPU list and
`80188/8` ... `80188/16` to the 8088 machines'. The instruction set is the NMOS 80186's, with the
differences from the 8086 that Intel documents (new instructions, shift counts masked to 5 bits,
invalid opcode exception, and so on).

**Warnings** (the plugin also writes them to the machine's log when it loads):

- **The timings are approximate.** PCem has no 80186 core to copy, so the clock counts are those
  of Intel's data sheet (80186/80188, 272430-002), applied through the prefetch queue and bus
  model of PCem's 8088 core. Software runs at about the speed of the real chip, not cycle for
  cycle like it.
- **The integrated peripherals are not emulated.** The two DMA channels, three timers,
  interrupt controller and chip-select/wait-state logic of the chip do nothing: in a PC they
  would fight the PC's own 8237, 8253 and 8259, which MetaPC emulates and PC software uses. Only
  their register block is there (256 bytes of I/O ports, at FF00h-FFFFh after reset), as the real
  chip takes those ports: its registers read back what was written. The relocation register
  (FFFEh) moves the block within the I/O space and switches the ESC trap (ESC opcodes then raise
  interrupt 7); moving the block into memory space is not supported.
- Forms Intel leaves undefined (FE /2-/6, far CALL/JMP through a register, BOUND, LEA, LES and
  LDS with a register operand, D0-D3 /6) raise the invalid opcode exception.

It is tested on tests taken from real chips (see [below](#testing-the-808x-class-plugins)), not against a C core.

## The NEC V20 and V30

[`plugins/cpu/nec`](../plugins/cpu/nec/README.md) adds the NEC V20 and V30, the chips sold to
replace the 8088 and the 8086 in a PC. It defines the CPU types `V20` (set up like the 8088: 8-bit
bus) and `V30` (like the 8086: 16-bit bus), and adds the models `V20/8`, `V20/10`, `V20/12` and
`V20/16` to the 8088 machines' CPU list and `V30/8` ... `V30/16` to the 8086 machines'. The
Amstrad PC1512, which has a CPU list of its own (only its 8086 at 8 MHz), gets `V30/8`.

It runs the V20's native instruction set: the 8086's, the ones the 80186 added, and NEC's own (bit
instructions TEST1/CLR1/SET1/NOT1, the packed BCD strings ADD4S/SUB4S/CMP4S, ROL4/ROR4, the bit
fields INS/EXT, the REPC/REPNC prefixes), with the V20's own behaviour where it differs from Intel's:
no invalid opcode exception, shift counts not masked, no POP CS, D6 runs XLAT, AAD ignores its
immediate, AAM by 0 sets AH to FFh, MUL leaves ZF alone (CPU detection programs tell a NEC chip by
it), HLT is left on an interrupt request even with IF clear.

It also runs the **8080 emulation mode**: BRKEM starts 8080 code, which runs with the 8080's
registers in AL, CX, DX, BX and BP (A, BC, DE, HL, SP), its code in the CS segment and its data and
stack in the DS segment; CALLN calls a native routine, RETEM goes back to native mode, and
interrupts run their handlers in native mode and return to emulation. The mode flag (MD) is kept
write-protected until BRKEM, as NEC documents. A CP/M-80 emulator for the PC that uses the V20 (as
22NICE or V2080) can run on it.

**Warnings** (the plugin also writes them to the machine's log when it loads):

- **The timings are approximate.** The clock counts are those measured on a real V20 (the cycle
  counts in the SingleStepTests suite), applied through the prefetch queue and bus model of PCem's
  8088 core; the V30's are the V20's less what its 16-bit bus saves. The 8080 instructions take
  the 8080's clock counts.
- **The 8080 emulation mode is not yet checked against a real chip** (there are no captured tests
  for it yet). It follows NEC's manuals and the 8080. One open point: the auxiliary carry after
  8080 subtractions and ANA, and DAA, which are the V20's x86 ones by default (`AC_8080` at the
  top of `nec.c` switches to the 8080's, with which the 8080 instruction exerciser passes).
- Forms the real chip hangs on or runs erratically (BOUND, LES, LDS and far CALL/JMP with a
  register operand, FE /2-/7, 8F with a reg field other than 0) run in a plausible way instead.

## Testing the 808x-class plugins

`tests/cpu808x` runs the 8088/8086 plugin and MetaPC's built-in core on 400 generated programs
(about two million instructions) and compares a hash of everything observable: registers, flags,
cycle counts, memory and port accesses, interrupts and RAM. After building, from the build folder:

```
ctest                                            # all the tests
tests/test-808x diff 0 400                       # the plugin against the C core, step by step
tests/test-808x check ../tests/cpu808x/golden-808x.txt --core plugin
tests/test-808x bench 0 --core plugin            # speed, in emulated MHz
tests/test-808x plugins ../tests/cpu808x/plugins # the CPU plugin API
```

`TEST_808X_PLUGIN=path/to/copy` runs the tests on another copy of the plugin (a directory),
which is the quickest way to check a change. `diff` reports the first step at which the cores
part, and `tests/test-808x trace INDEX --core c|plugin` prints the state after every step of one
program to find the instruction.

`tests/test-88` runs the plugin and the C core on 32,000 single-instruction tests captured from a
real 8088 ([`tests/singlestep/README.md`](../tests/singlestep/README.md)).

The 80186/80188 core has no C core to be compared with. `tests/cpu186` runs it instead on 65,000
single-instruction tests captured from real chips (from the SingleStepTests suites for the 8086
and the NEC V20, the parts that hold for the 80186; see
[`tests/cpu186/README.md`](../tests/cpu186/README.md)), on both the 80186 and the 80188, plus
scenarios the single instructions cannot show (interrupts, HLT, traps, the peripheral block) and
random code run for a long time:

```
tests/test-186 ../tests/cpu186/data              # the tests from real chips
tests/test-186 scenarios                         # interrupts, HLT, traps, timing sanity
tests/test-186 fuzz 50                           # random code: the core never fails
tests/test-186 ../tests/cpu186/data --plugin path/to/copy --only 8086/F6 -v
```

The NEC V20/V30 core is tested the same way, by `tests/cpunec` (see
[`tests/cpunec/README.md`](../tests/cpunec/README.md)): 72,000 tests captured from a real V20 (the
[SingleStepTests](https://github.com/SingleStepTests/v20) V20 suite, every opcode, NEC's own
among them) on both the V20 and the V30, scenarios (interrupts, HLT, REP prefixes, and the 8080
emulation mode), random code, and a runner for 8080 CP/M test programs:

```
tests/test-nec ../tests/cpunec/data              # the tests from a real chip
tests/test-nec scenarios                         # interrupts, HLT, REP, 8080 emulation mode
tests/test-nec fuzz 50                           # random code: the core never fails
tests/test-nec cpm TST8080.COM                   # an 8080 CP/M program, in emulation mode
```

These tests are built with `PCEM_TINYCC`. They load the plugins straight from `plugins/cpu`, with
the part of MetaPC's exports these plugins use (`tests/cpu808x/test_cexports.c`).

## The OPTi 82C802G

[`plugins/chipset/opti802g`](../plugins/chipset/opti802g/opti802g.c) is a chipset PCem
has no C code for: a port of 86Box's emulation of the OPTi 82C802G "GREEN
PC" (`src/chipset/opti895.c` and `src/port_92.c` in 86Box, GPL version 2 or
later), with its credits. MetaPC adds no machine for it. It is the hardware
for the 486 boards with this chipset that the board search finds on The
Retro Web, such as the IBM PS/ValuePoint 433DX/Sp: the search runs them on
"OPTi 82C802G board", a 486 AT with this chipset and nothing else, with the
board's own BIOS. That hardware is not in the list of machines and has no ROM
set (`MODEL_BOARD_ONLY` in `model.h`), and it does not start without the
plugin. The board's built-in video, if it has any, is not emulated: choose a
video card.

The plugin does what 86Box's code does, except that the power management
raises no SMI (MetaPC cannot show SMRAM at another address in SMM, as the
chipset does), register 25h does not change the ISA bus clock, and the fast
reset of port 92h resets the CPU at once. The comments at the start of the
plugin give the details.

The plugin also decodes the DRAM banks of register 24h, which 86Box only
stores. The board has up to eight banks of 1, 4 or 16 MB, and a BIOS sizes
them by decoding eight 16 MB banks and seeing where each one repeats; on
MetaPC's RAM, one block with no banks, it would always find one 16 MB bank
(the IBM BIOS then reports error 164 with less RAM). The plugin splits the
RAM into the banks a board could have (8 MB is two 4 MB banks) and, while
register 24h decodes other banks, shows them through RAM windows
(`mem_window()`). The values of register 24h come from the IBM PS/ValuePoint
BIOS's own table, as no datasheet was at hand.

The IBM PS/ValuePoint 433DX/Sp BIOS (LDJT80A) boots on it with a generic VGA
card (with the S3 Vision864 card its error screens stay black), an IDE hard
disk (the board always has one: without it, the BIOS waits about 90
seconds) and a PS/2 mouse (without it, error 8603). With a new CMOS it
reports errors 161/162 until its configuration utility (Enter at the error
screen) saves once.

## The Suntac ST62C00x

[`plugins/chipset/suntac286`](../plugins/chipset/suntac286/suntac286.c) is a
286 chipset of about 1988 that PCem has no code for, written from the
chipset's EMS manual and data sheets. As with the 82C802G, MetaPC adds no
machine for it: the board search runs the boards with it that it finds on The
Retro Web on "Suntac ST62C00x board", a 286 AT with this chipset and nothing
else (`MODEL_BOARD_ONLY`), with the board's own BIOS. Without the plugin those
boards have no EMS and no memory from A0000h moved above 1 MB.

What the plugin does is place the RAM past 640 KB, as extended memory or as
EMS. A DIP switch chooses on the real board, and "Board settings" in MetaPC.
For EMS, DOS needs the chipset's own driver, which is not part of MetaPC:
`DEVICE=SEMS5.SYS` (or `SEMS4.SYS`) in `CONFIG.SYS`. Suntac's drivers 1.02 and
4.0 find all the pages, 24, 88 or 216 of them with 1, 2 or 4 MB.

The Protek Suntac 286 (Award 286 Modular BIOS 3.01) boots FreeDOS from a
floppy with 640 KB to 4 MB, with either setting of the switch, and boots from
an IDE hard disk. With a new CMOS it asks for its Setup (Ctrl+Alt+Esc). The
Award 3.03HL of a board with the C008, two chips of 16 KB, boots FreeDOS too.

## Testing a chipset plugin

`tests/chipset` runs 500 random programs of port accesses (with machine
resets among them) on a chipset, once on C code and once on the plugin, and
compares everything the chipset does: each value read, each memory state it
sets, each change to the caches, the A20 gate and CPU resets of port 92h, the
memory remapping, and the board's devices it turns on and off (floppy, IDE,
serial and parallel ports). The OPTi 82C495, ACC, ALi M1429, CS8230,
NEAT, SL82C460, VL82C480, WD76C10, UMC, Compaq, i430FX, i430LX, i430HX, i430VX, i440FX, i440BX, MVP3, PIIX, VT82C586B, SIO, CMD640, APIC, I/O APIC, SCAMP, Acer 386SX, SiS 496/497, Dell System 200, Intel board, SCAT and Headland plugins are compared with MetaPC's C code (`pb410a` runs the ACC 2168 and 3221 together,
as on that board, where they share their ports; the ALi M1429's programs
also reset the PC without starting the machine again, and half of them run
with a Cyrix CPU; the CS8230's run with several amounts of RAM, as it maps
the RAM from A0000h by it; the SCAMP's, SCAT's and Headland's, on several
amounts of RAM (and boards), also read and write through the RAM mappings the chipset
has on, and the RAM at the end is compared), the OPTi 82C802G plugin with
86Box's, which the test builds
unchanged from a copy in `tests/chipset/86box` (see its README). It also
checks the 82C802G's port 92h and its DRAM banks (the IBM BIOS's memory
sizing, for 2 to 128 MB), the Suntac ST62C00x's EMS registers and memory maps
against its manual, and how MetaPC deals with plugins that are refused
or fail (`tests/chipset/plugins`). From the build folder:

```
tests/test-chipset diff opti495 500                           # the plugin against the C code
tests/test-chipset diff pb410a 500                            # acc2036, acc2168, acc3221, pb410a
tests/test-chipset diff ali1429 500
tests/test-chipset diff cs8230 500
tests/test-chipset diff neat 500
tests/test-chipset diff sl82c460 500
tests/test-chipset diff vl82c480 500
tests/test-chipset diff wd76c10 500
tests/test-chipset diff um8669f 500
tests/test-chipset diff fdc37c669 500                         # also fdc37c669_370: configured at 370h
tests/test-chipset diff fdc37c665 500
tests/test-chipset diff fdc37c932fr 500
tests/test-chipset diff pc87306 500
tests/test-chipset diff pc87307 500
tests/test-chipset diff w83877f 500                           # also w83877tf: configured at 250h
tests/test-chipset diff w83977tf 500
tests/test-chipset diff i82091aa 500
tests/test-chipset diff f82c710 500                           # also its mouse port
tests/test-chipset diff um8881f 500                           # PCI configuration space
tests/test-chipset diff compaq 500                            # memory handlers
tests/test-chipset diff i430fx 500                            # PCI, PCI bus resets, SMRAM
tests/test-chipset diff i430hx 500                            # also i430vx, i440fx
tests/test-chipset diff i440bx 500                            # also mvp3: their AGP bridge and aperture too
tests/test-chipset diff i430lx 500                            # PCI, its reset port, SMRAM
tests/test-chipset diff piix 500                              # also piix4, vt82c586b: south bridges, IDE bus master
tests/test-chipset diff sio 500                               # also cmd640: PCI and the APM ports
tests/test-chipset diff apic 500                              # also ioapic, and apics: both plugins, two CPUs
tests/test-chipset apic-reset-race                            # a reset clears an APIC while its CPU asks it, without the lock
tests/test-chipset apic-wake-race                             # what one CPU sends another on its own thread: none lost
tests/test-chipset apic-cost                                  # not a test: ns for each question for an interrupt
tests/test-chipset piix4-pm                                   # its power management, on both
tests/test-chipset diff scamp 500                             # ports, EMS and RAM mappings
tests/test-chipset scamp-banks                                # its DRAM settings, on the C code
tests/test-chipset diff acer386sx 500                         # also with a Cyrix CPU
tests/test-chipset diff sis496 500                            # PCI, shadow RAM and interrupts
tests/test-chipset diff dells200 500
tests/test-chipset diff intel_batman 500                      # its timer too; also intel_endeavor, intel_zappa
tests/test-chipset diff scat 500                              # also scatsx, headland: ports and RAM mappings
tests/test-chipset diff opti802g 500                          # the plugin against 86Box's C code
tests/test-chipset diff opti802g 500 --plugin path/to/copy    # a changed copy of the plugin
tests/test-chipset port92
tests/test-chipset banks -v
tests/test-chipset load ../tests/chipset/plugins/start-fails --expect c -v
```

## Testing a card plugin

`tests/card` runs random programs on a card, once on its C code and once on its
plugin, and compares every value read from its ports and every sample it plays,
with the machine started again now and then. It also checks which functions of a
plugin's `device_t` run and what MetaPC does with a plugin that is refused or fails
(`tests/card/plugins`). From the build folder:

```
tests/test-card diff cms 200                                  # the plugin against the C code
tests/test-card diff cms 200 --plugin path/to/copy            # a changed copy of the plugin
tests/test-card heard cms                                     # the programs do make sound
tests/test-card hooks ../tests/card/plugins/hooks -v
tests/test-card load ../tests/card/plugins/start-fails --expect c -v
```

`tests/machine/card_machines.py` runs the card in whole machines, on the plugin, on
the C code and with a plugin that does not compile.
