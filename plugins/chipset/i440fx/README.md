# Intel 440FX (C chipset plugin)

This plugin sets up the 440FX chipset of the Intel VS440FX and NexCom PEAK 6020
machines in place of MetaPC's built-in code (`src/models/i440fx.c`). MetaPC compiles it with TinyCC (libtcc) when a machine with this
chipset starts; nothing has to be built by hand. Edit `i440fx.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chipset does is described at the top of `i440fx.c`; how chipset
plugins work is in `docs/c-plugins.md`. The Super I/O chips of these boards
are the plugins `pc87307` and `fdc37c665`.

## Credits

A copy of `src/models/i440fx.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
i440fx`) runs random PCI configuration space accesses, PCI bus resets and
System Management Mode entries and exits on both and compares every value
read and every memory state set. `i440fx_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts
or is reset; `i440fx_reset()` (the PIIX3 resetting the PCI bus) calls
`metapc_chipset_reset()`. The PAM registers 5Ah-5Fh set their two areas
through one function (`i440fx_pam()`) in place of six copies of the same
lines.
