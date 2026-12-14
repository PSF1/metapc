/*
  wd76c10.c - Western Digital WD76C10 chipset, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/models/wd76c10.c, the chipset of the Amstrad MegaPC: it
  behaves the same, register for register (tests/chipset checks the two
  against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset has 16-bit registers, each at its own port, read and written
  as words or as bytes (the odd port is the high byte). They hold what is
  written to them, and are not cleared when the machine starts again. Of
  what the real chip has, only these are kept:

    0092h  bit 1: the A20 gate (set on every write)
    2072h  the serial ports: bit 4 clear, serial 1 is on, at the address
           of bits 7-5 (1: 3F8h, 2: 2F8h, 3: 3E8h, 4: 2E8h, other: off),
           IRQ 4; bit 0 clear, serial 2 is on, at the address of bits 3-1,
           IRQ 3. Every write takes both off first.
    2872h  bit 0 clear: the floppy controller is on (taken off first on
           every write)
    5872h, 6072h  held, nothing else

  Any other port of the chipset's (0093h, and the odd ports' neighbours)
  reads 0. Every write is logged.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "mem.h"
#include "serial.h"

static uint16_t wd76c10_0092;
static uint16_t wd76c10_2072;
static uint16_t wd76c10_2872;
static uint16_t wd76c10_5872;
static uint16_t wd76c10_6072;

static uint16_t wd76c10_read(uint16_t port, void *priv) {
        switch (port) {
        case 0x0092:
                return wd76c10_0092;

        case 0x2072:
                return wd76c10_2072;

        case 0x2872:
                return wd76c10_2872;

        case 0x5872:
                return wd76c10_5872;

        case 0x6072:
                return wd76c10_6072;
        }
        return 0;
}

static void wd76c10_write(uint16_t port, uint16_t val, void *priv) {
        pclog("WD76C10 write %04X %04X\n", port, val);
        switch (port) {
        case 0x0092:
                wd76c10_0092 = val;

                mem_a20_alt = val & 2;
                mem_a20_recalc();
                break;

        case 0x2072:
                wd76c10_2072 = val;

                serial1_remove();
                if (!(val & 0x10)) {
                        switch ((val >> 5) & 7) {
                        case 1:
                                serial1_set(0x3f8, 4);
                                break;
                        case 2:
                                serial1_set(0x2f8, 4);
                                break;
                        case 3:
                                serial1_set(0x3e8, 4);
                                break;
                        case 4:
                                serial1_set(0x2e8, 4);
                                break;
                        default:
                                serial1_remove();
                                break;
                        }
                }
                serial2_remove();
                if (!(val & 0x01)) {
                        switch ((val >> 1) & 7) {
                        case 1:
                                serial2_set(0x3f8, 3);
                                break;
                        case 2:
                                serial2_set(0x2f8, 3);
                                break;
                        case 3:
                                serial2_set(0x3e8, 3);
                                break;
                        case 4:
                                serial2_set(0x2e8, 3);
                                break;
                        default:
                                serial2_remove();
                                break;
                        }
                }
                break;

        case 0x2872:
                wd76c10_2872 = val;

                fdc_remove();
                if (!(val & 1))
                        fdc_add();
                break;

        case 0x5872:
                wd76c10_5872 = val;
                break;

        case 0x6072:
                wd76c10_6072 = val;
                break;
        }
}

static uint8_t wd76c10_readb(uint16_t port, void *priv) {
        if (port & 1)
                return wd76c10_read(port & ~1, priv) >> 8;
        return wd76c10_read(port, priv) & 0xff;
}

static void wd76c10_writeb(uint16_t port, uint8_t val, void *priv) {
        uint16_t temp = wd76c10_read(port, priv);
        if (port & 1)
                wd76c10_write(port & ~1, (temp & 0x00ff) | (val << 8), priv);
        else
                wd76c10_write(port, (temp & 0xff00) | val, priv);
}

/*wd76c10_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        io_sethandler(0x0092, 0x0002, wd76c10_readb, wd76c10_read, NULL, wd76c10_writeb, wd76c10_write, NULL, NULL);
        io_sethandler(0x2072, 0x0002, wd76c10_readb, wd76c10_read, NULL, wd76c10_writeb, wd76c10_write, NULL, NULL);
        io_sethandler(0x2872, 0x0002, wd76c10_readb, wd76c10_read, NULL, wd76c10_writeb, wd76c10_write, NULL, NULL);
        io_sethandler(0x5872, 0x0002, wd76c10_readb, wd76c10_read, NULL, wd76c10_writeb, wd76c10_write, NULL, NULL);
        io_sethandler(0x6072, 0x0002, wd76c10_readb, wd76c10_read, NULL, wd76c10_writeb, wd76c10_write, NULL, NULL);
        return 0;
}
