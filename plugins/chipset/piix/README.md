# Intel PIIX, PIIX3 and PIIX4 (C chipset plugin)

This plugin sets up the south bridge of the boards with an Intel 430FX, 430HX,
430VX, 440FX or 440BX chipset in place of MetaPC's built-in code
(`src/models/piix.c` and `src/models/piix_pm.c`): the PCI interrupt routing,
the IDE controller with its bus master, the reset port, system management
interrupts, and the power management of the PIIX4. MetaPC compiles it with
TinyCC (libtcc) when a machine with one of these chips starts; nothing has to
be built by hand. Edit `piix.c` or `piix_pm.c` and restart the machine to try a
change. Set `enabled = 0` in `plugin.ini` to go back to the built-in code.

| Name | Chip | Boards |
|---|---|---|
| `piix` | PIIX, PIIX3 | Intel Advanced/ZP, Intel Advanced/EV, Packard Bell PB570, Shuttle HOT-557, Epox P55-VA, ASUS P/I-P55TVP4, ASUS P/I-P55T2P4, Tyan S1564D, Intel VS440FX, NexCom PEAK 6020 |
| `piix4` | PIIX4 | Gigabyte GA-686BX |

What the chips do is described at the top of `piix.c` and `piix_pm.c`; how
chipset plugins work is in `docs/c-plugins.md`. The north bridges and the Super
I/O chips of these boards are plugins of their own.

## Credits

A copy of `src/models/piix.c` and `src/models/piix_pm.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what the chips do: `tests/chipset` (`test-chipset diff piix`, `diff
piix4`) runs random PCI configuration space and port accesses, IDE transfers
through the bus master and resets on both, and compares every value read, the
RAM, and everything the chip does to the rest of the PC. `piix_init()` and
`piix4_init()` are `metapc_chipset_start()`, which MetaPC calls each time the
machine starts or is reset. How the board wires the chip comes from the C code:
the PCI card it is (`chipset_pci_card`), what of the north bridge the reset
port resets (`chipset_pci_reset`), and the slots' interrupts, which the C code
sets itself. The four PCI interrupts are routed by the same lines in place of four copies.

The transfers of the bus master are done by MetaPC's `sff_bus_master_*()`
(`src/ide/ide_sff8038i.c`), on the state the plugin keeps. On the Tyan S1564D,
whose CPUs may run at the same time, MetaPC lets one CPU at a time reach the
ports, and so the plugin, as it does with the C code.
