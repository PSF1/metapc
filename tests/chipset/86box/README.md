# 86Box's OPTi 82C802G, as the reference for the plugin

`opti895.c` is 86Box's implementation of the OPTi 82C802G/82C895 chipset,
unchanged, from https://github.com/86Box/86Box (`src/chipset/opti895.c`;
86Box is under the GNU GPL, version 2 or later). The C plugin
`plugins/chipset/opti802g` is a port of it, and `test-chipset diff opti802g` runs the two side by side.

The headers here (`cpu.h`, `include/86box/*.h`) declare just what the file
uses from the rest of 86Box, and `shim.c` stands in for it: memory state
changes go to the test's event list, and what the plugin leaves out (SMRAM,
SMI, the ISA clock, the port 92h device) does nothing. See
`plugins/chipset/opti802g/opti802g.c` for those differences.

To update it, copy the file again from 86Box and run the test.
