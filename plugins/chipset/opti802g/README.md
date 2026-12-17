# OPTi 82C802G system controller (C chipset plugin)

This plugin is the OPTi 82C802G "GREEN PC" chipset, which MetaPC has no
built-in code for: the boards with it that the board search finds on The
Retro Web (such as the IBM PS/ValuePoint 433DX/Sp) run on MetaPC's "OPTi
82C802G board" hardware, which is this chipset in a 486 AT. MetaPC compiles
it with TinyCC (libtcc) when such a machine starts. Without it (`enabled =
0`, or a plugin that does not compile) those boards do not start.

What the chipset does, how its DRAM banks are emulated and what differs from
86Box is described at the top of `opti802g.c`.

## Credits

A port of the OPTi 82C802G/82C895 of 86Box (`src/chipset/opti895.c`) and of
its port 92h register (`src/port_92.c`).

Original code (86Box, https://86box.net/, GNU GPL version 2 or later):
opti895.c: Copyright 2008-2020 Tiseno100, Copyright 2016-2020 Miran Grca;
port_92.c: Copyright 2019 Miran Grca.

Port to MetaPC and MetaPC changes: Copyright (C) 2026 Pedro A. Pelaez.

Licensed under the GNU General Public License, version 2 (see COPYING).

## Tests

`tests/chipset` runs the plugin against 86Box's own code, unchanged
(`test-chipset diff opti802g`), and checks its port 92h (`port92`) and its
DRAM banks with the IBM PS/ValuePoint BIOS's memory sizing (`banks`).
