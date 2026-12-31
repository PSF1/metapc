# Intel board registers (C chipset plugin)

This plugin runs the registers that three Intel boards have next to their
chipset (switches, port 92h, a timer) in place of MetaPC's built-in code
(`src/models/intel.c`):

- `intel_batman`: the Intel Premiere/PCI ("Batman's Revenge") and the Packard
  Bell PB520R;
- `intel_endeavor`: the Intel Advanced/EV and the Packard Bell PB570;
- `intel_zappa`: the Intel Advanced/ZP and the Itautec Infoway Multimidia.

They are a plugin of their own, and not part of the i430LX and i430FX ones,
because they belong to the board: the chipset is the same without them, and
each side can be changed or turned off alone.

MetaPC compiles it with TinyCC (libtcc) when a machine with one of these
boards starts; nothing has to be built by hand. Edit `intel_board.c` and
restart the machine to try a change. Set `enabled = 0` in `plugin.ini` to go
back to the built-in code.

The registers are described at the top of `intel_board.c`; how chipset
plugins work is in `docs/c-plugins.md`.

## Credits

A copy of `src/models/intel.c`, from PCem.

Original code (PCem, https://pcem-emulator.co.uk/):
Copyright (C) 2007-2020 Sarah Walker and Contributors,
Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors.

MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## What differs from the C code

Nothing in what they do: `test-chipset diff intel_batman`, `intel_endeavor`
and `intel_zappa` (`tests/chipset`) run random programs of port accesses on
both, with time going by between them and with CPUs of each speed, and
compare every value read, the A20 gate, the CPU resets, the timer and the
cycles each access takes. `intel_batman_init()`, `intel_endeavor_init()` and
`intel_zappa_init()` are `metapc_chipset_start()`, which MetaPC calls each
time the machine starts or is reset. The switches at 79h, the same on the
Advanced/EV and Advanced/ZP, are read by one function, with a table of the CPU
speeds.
