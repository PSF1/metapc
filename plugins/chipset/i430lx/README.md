# Intel 430LX (C chipset plugin)

This plugin sets up the 430LX chipset of the Intel Premiere/PCI and Packard
Bell PB520R machines in place of MetaPC's built-in code
(`src/models/i430lx.c`). MetaPC compiles it with TinyCC (libtcc) when a machine
with this chipset starts; nothing has to be built by hand. Edit `i430lx.c` and
restart the machine to try a change. Set `enabled = 0` in `plugin.ini` to go
back to the built-in code.

What the chipset does is described at the top of `i430lx.c`; how chipset
plugins work is in `docs/c-plugins.md`. The Super I/O chips of these boards are
the plugins `fdc37c665` and `i82091aa`.

## Credits

A copy of `src/models/i430lx.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chipset does: `tests/chipset` (`test-chipset diff
i430lx`) runs random PCI configuration space accesses, reads and writes of the
reset port (CF9h) and System Management Mode entries and exits on both and
compares every value read, every memory state set and every reset.
`i430lx_init()` is `metapc_chipset_start()`, which MetaPC calls each time the
machine starts or is reset. The PAM registers 5Ah-5Fh set their two areas
through one function (`i430lx_pam()`) in place of six copies of the same
lines.
