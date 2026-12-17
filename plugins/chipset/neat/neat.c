/*
  neat.c - Chips and Technologies NEAT chipset, a C chipset plugin for
  MetaPC (see README.md).

  A copy of src/models/neat.c, the chipset of the AMI 286 clone and DTK 386SX
  clone machines: it behaves the same, register for register (tests/chipset
  checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is programmed through two ports: 22h takes the number of a
  configuration register, 23h reads or writes that register. Port 22h reads
  back the number last written to it. All 256 registers hold what is
  written to them and read it back; none of them changes the memory map.

  The EMS page registers are kept too, though no memory is mapped through
  them (the C code does not map any either):

    208h-209h, 4208h-4209h, 8208h-8209h, C208h-C209h
             a write sets bits 6-0 of the page of EMS window 0, 1, 2 or 3
             (bits 15-14 of the port); these ports read FFh
    6Eh      bits 8-7 of the pages: bits 7-6 for window 0, 5-4 for window
             1, 3-2 for window 2, 1-0 for window 3

  The registers are not cleared when the machine starts again, as in the C
  code: they keep what was written to them before.
*/
#include "ibm.h"
#include "io.h"

static uint8_t neat_regs[256];
static int neat_index;
static int neat_emspage[4];

static void neat_write(uint16_t port, uint8_t val, void *priv) {
        switch (port) {
        case 0x22:
                neat_index = val;
                break;

        case 0x23:
                neat_regs[neat_index] = val;
                switch (neat_index) {
                case 0x6E: /*EMS page extension*/
                        neat_emspage[3] = (neat_emspage[3] & 0x7F) | ((val & 3) << 7);
                        neat_emspage[2] = (neat_emspage[2] & 0x7F) | (((val >> 2) & 3) << 7);
                        neat_emspage[1] = (neat_emspage[1] & 0x7F) | (((val >> 4) & 3) << 7);
                        neat_emspage[0] = (neat_emspage[0] & 0x7F) | (((val >> 6) & 3) << 7);
                        break;
                }
                break;

        case 0x0208:
        case 0x0209:
        case 0x4208:
        case 0x4209:
        case 0x8208:
        case 0x8209:
        case 0xC208:
        case 0xC209:
                neat_emspage[port >> 14] = (neat_emspage[port >> 14] & 0x180) | (val & 0x7F);
                break;
        }
}

static uint8_t neat_read(uint16_t port, void *priv) {
        switch (port) {
        case 0x22:
                return neat_index;

        case 0x23:
                return neat_regs[neat_index];
        }
        return 0xff;
}

/*neat_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        io_sethandler(0x0022, 0x0002, neat_read, NULL, NULL, neat_write, NULL, NULL, NULL);
        io_sethandler(0x0208, 0x0002, neat_read, NULL, NULL, neat_write, NULL, NULL, NULL);
        io_sethandler(0x4208, 0x0002, neat_read, NULL, NULL, neat_write, NULL, NULL, NULL);
        io_sethandler(0x8208, 0x0002, neat_read, NULL, NULL, neat_write, NULL, NULL, NULL);
        io_sethandler(0xc208, 0x0002, neat_read, NULL, NULL, neat_write, NULL, NULL, NULL);
        return 0;
}
