# Chips & Technologies F82C710 Super I/O (C chipset plugin)

This plugin sets up the F82C710, the Universal Peripheral Controller (floppy
controller, IDE, a serial port, a parallel port and a PS/2 mouse port), of the
Amstrad PC5086 and the Hyundai Super-286TR in place of MetaPC's built-in code
(`src/devices/f82c710_upc.c`). MetaPC compiles it with TinyCC (libtcc) when one
of those machines starts; nothing has to be built by hand. Edit `f82c710.c` and
restart the machine to try a change. Set `enabled = 0` in `plugin.ini` to go
back to the built-in code.

What the chip does is described at the top of `f82c710.c`. How chipset plugins
work is in `docs/c-plugins.md`. The rest of the chipset of the Super-286TR, the
C&T SCAT, is the plugin `scat`.

## Credits

A copy of `src/devices/f82c710_upc.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (c) 2020 Eluan Costa Miranda. Its licence notice is at the top of
`f82c710.c`, as in the original file.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

## What differs from the C code

Nothing in what the chip does: `tests/chipset` (`test-chipset diff f82c710`)
runs random port accesses on both, with a mouse that sends bytes, and compares
every value read, every device change and every byte sent to the mouse.
`upc_init()` is `upc_start()`, which MetaPC calls each time the machine starts
or is reset.

The PS/2 mouse stays in MetaPC (`src/mouse/mouse_ps2.c`), and so does the
function that connects it to the chip, `upc_set_mouse()`: the plugin sends it a
byte with `upc_mouse_send()`. The chip's settings (the IRQs of its serial and
parallel ports) stay with the machine's device too.
