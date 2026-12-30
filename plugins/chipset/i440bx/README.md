# Intel 440BX (C chipset plugin)

This plugin sets up the 440BX chipset of the Gigabyte GA-686BX machine in place of
MetaPC's built-in code (`src/models/i440bx.c`). MetaPC compiles it with TinyCC (libtcc) when a machine with this
chipset starts; nothing has to be built by hand. Edit `i440bx.c` and restart the
machine to try a change. Set `enabled = 0` in `plugin.ini` to go back to the
built-in code.

What the chipset does is described at the top of `i440bx.c`; how chipset
plugins work is in `docs/c-plugins.md`. The Super I/O chip of this board is the
plugin `w83977tf`.

## Credits

A copy of `src/models/i440bx.c`, from PCem, with MetaPC's AGP.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
i440bx`) runs random PCI configuration space accesses to the host bridge and
the PCI-to-AGP bridge, PCI bus resets and System Management Mode entries and
exits on both and compares every value read, every memory state set, and what
the AGP bus, the aperture and its table are set to. `i440bx_init()` is
`metapc_chipset_start()`, which MetaPC calls each time the machine starts
or is reset; `i440bx_reset()` (the PIIX4 resetting the PCI bus) calls
`metapc_chipset_reset()`. The PAM registers 5Ah-5Fh set their two areas
through one function (`i440bx_pam()`) in place of six copies of the same
lines.
