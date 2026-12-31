# Suntac ST62C00x (C chipset plugin)

This plugin is the Suntac ST62C00x chipset (ST62BC001-B, ST62BC002-B,
ST62BC003, ST62BC004-B, ST62C005-B and ST62C006) of 286 boards from about
1988, which PCem has no code for. The boards with it that the board search
finds on The Retro Web, such as the Protek Suntac 286, run on MetaPC's
"Suntac ST62C00x board" hardware with their own BIOS. MetaPC compiles the
plugin with TinyCC (libtcc) when such a machine starts.

The board's DIP switches are in the machine's settings, under "Board
settings": whether the RAM past 640 KB is extended memory or EMS, and the
address of the EMS registers.

What the chipset does, where that is known from and what is not emulated is
described at the top of `suntac286.c`.

## Credits

Written for MetaPC. Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## Tests

`tests/chipset` checks the plugin against the chipset's manual (`test-chipset
suntac286`), and `tests/machine/chipset_machines.py` on a running machine.
