/*
  fdc37c932fr.c - SMSC FDC37C932FR Super I/O, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/floppy/fdc37c93x.c, the Super I/O of the Epox P55-VA: it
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

  The registers are closed until 55h is written twice to 3F0h. Then 3F0h takes
  the number of a register and 3F1h reads or writes that register; AAh written
  to 3F0h closes them. While they are open the floppy controller does not
  answer at 3F1h.

  Registers 00h to 2Fh are the chip's, the others those of the logical device
  whose number is in 07h: 0 floppy controller, 1 and 2 IDE, 3 parallel port,
  4 and 5 serial ports 1 and 2, 6 real time clock, 7 keyboard, 8 auxiliary
  I/O, 9 ACCESS.bus. The others are not there: they read FFh. All registers
  keep what is written, but 20h and 21h; these also do something:

    20h  the chip's ID, 03h (read only)
    21h  its revision, 01h (read only)
    22h  a device is on if its bit here and its register 30h say so: bit 0
         the floppy controller, bit 3 the parallel port, bits 4 and 5 serial
         ports 1 and 2

  of a device:

    30h  bit 0: on
    60h, 61h  its address, high and low byte (the parallel and serial ports)
    70h  its IRQ (the serial ports)
    F0h  floppy controller. Bit 0: enhanced mode; bit 4: drives A: and B: the
         other way round
    F1h  floppy controller. Bits 3-2: its DENSEL output

  Not there: what the other devices do, and the parallel port's IRQ and modes.
*/
#include "ibm.h"
#include "fdc.h"
#include "fdd.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

typedef struct fdc37c93x_t {
        int index;

        uint8_t global_regs[0x30];
        uint8_t fdc_regs[0x100];
        uint8_t ide1_regs[0x100];
        uint8_t ide2_regs[0x100];
        uint8_t lpt_regs[0x100];
        uint8_t com1_regs[0x100];
        uint8_t com2_regs[0x100];
        uint8_t rtc_regs[0x100];
        uint8_t kbd_regs[0x100];
        uint8_t auxio_regs[0x100];
        uint8_t accessbus_regs[0x100];

        uint8_t lock[2];
} fdc37c93x_t;

static fdc37c93x_t fdc37c93x_global;

static void write_lock(fdc37c93x_t *fdc37c93x, uint8_t val) {
        if (val == 0x55 && fdc37c93x->lock[1] == 0x55)
                fdc_3f1_enable(0);
        if (fdc37c93x->lock[0] == 0x55 && fdc37c93x->lock[1] == 0x55 && val != 0x55)
                fdc_3f1_enable(1);

        fdc37c93x->lock[0] = fdc37c93x->lock[1];
        fdc37c93x->lock[1] = val;
}

static void fdc37c93x_write(uint16_t port, uint8_t val, void *p) {
        fdc37c93x_t *fdc37c93x = (fdc37c93x_t *)p;

        if (fdc37c93x->lock[0] == 0x55 && fdc37c93x->lock[1] == 0x55) {
                if (port == 0x3f0) {
                        if (val == 0xaa)
                                write_lock(fdc37c93x, val);
                        else
                                fdc37c93x->index = val;
                } else {
                        uint16_t addr;
                        int irq;

                        if (fdc37c93x->index < 0x30) {
                                if (fdc37c93x->index != 0x20 && fdc37c93x->index != 0x21)
                                        fdc37c93x->global_regs[fdc37c93x->index] = val;
                        } else
                                switch (fdc37c93x->global_regs[7]) {
                                case 0:
                                        fdc37c93x->fdc_regs[fdc37c93x->index] = val;
                                        break;
                                case 1:
                                        fdc37c93x->ide1_regs[fdc37c93x->index] = val;
                                        break;
                                case 2:
                                        fdc37c93x->ide2_regs[fdc37c93x->index] = val;
                                        break;
                                case 3:
                                        fdc37c93x->lpt_regs[fdc37c93x->index] = val;
                                        break;
                                case 4:
                                        fdc37c93x->com1_regs[fdc37c93x->index] = val;
                                        break;
                                case 5:
                                        fdc37c93x->com2_regs[fdc37c93x->index] = val;
                                        break;
                                case 6:
                                        fdc37c93x->rtc_regs[fdc37c93x->index] = val;
                                        break;
                                case 7:
                                        fdc37c93x->kbd_regs[fdc37c93x->index] = val;
                                        break;
                                case 8:
                                        fdc37c93x->auxio_regs[fdc37c93x->index] = val;
                                        break;
                                case 9:
                                        fdc37c93x->accessbus_regs[fdc37c93x->index] = val;
                                        break;
                                }

                        fdc_remove();
                        if ((fdc37c93x->global_regs[0x22] & 0x01) && (fdc37c93x->fdc_regs[0x30] & 0x01)) {
                                fdc_add();
                        }

                        lpt1_remove();
                        lpt2_remove();
                        addr = (fdc37c93x->lpt_regs[0x61] & 0xfc) | ((fdc37c93x->lpt_regs[0x60] & 3) << 8);
                        if ((fdc37c93x->global_regs[0x22] & (1 << 3)) && (fdc37c93x->lpt_regs[0x30] & 0x01)) {
                                lpt1_init(addr);
                        }

                        serial1_remove();
                        addr = (fdc37c93x->com1_regs[0x61] & 0xf8) | ((fdc37c93x->com1_regs[0x60] & 3) << 8);
                        irq = fdc37c93x->com1_regs[0x70] & 0xf;
                        if ((fdc37c93x->global_regs[0x22] & (1 << 4)) && (fdc37c93x->com1_regs[0x30] & 0x01)) {
                                serial1_set(addr, irq);
                        }

                        serial2_remove();
                        addr = (fdc37c93x->com2_regs[0x61] & 0xf8) | ((fdc37c93x->com2_regs[0x60] & 3) << 8);
                        irq = fdc37c93x->com2_regs[0x70] & 0xf;
                        if ((fdc37c93x->global_regs[0x22] & (1 << 5)) && (fdc37c93x->com2_regs[0x30] & 0x01)) {
                                serial2_set(addr, irq);
                        }

                        fdc_update_enh_mode(fdc37c93x->fdc_regs[0xf0] & 1);

                        fdc_update_densel_force((fdc37c93x->fdc_regs[0xf1] & 0x0c) >> 2);
                        fdd_swap = (fdc37c93x->fdc_regs[0xf0] & (1 << 4)) ? 1 : 0;
                }
        } else {
                if (port == 0x3f0)
                        write_lock(fdc37c93x, val);
        }
}

static uint8_t fdc37c93x_read(uint16_t port, void *p) {
        fdc37c93x_t *fdc37c93x = (fdc37c93x_t *)p;

        if (fdc37c93x->lock[0] == 0x55 && fdc37c93x->lock[1] == 0x55) {
                if (port == 0x3f1) {
                        if (fdc37c93x->index < 0x30)
                                return fdc37c93x->global_regs[fdc37c93x->index];
                        else
                                switch (fdc37c93x->global_regs[7]) {
                                case 0:
                                        return fdc37c93x->fdc_regs[fdc37c93x->index];
                                case 1:
                                        return fdc37c93x->ide1_regs[fdc37c93x->index];
                                case 2:
                                        return fdc37c93x->ide2_regs[fdc37c93x->index];
                                case 3:
                                        return fdc37c93x->lpt_regs[fdc37c93x->index];
                                case 4:
                                        return fdc37c93x->com1_regs[fdc37c93x->index];
                                case 5:
                                        return fdc37c93x->com2_regs[fdc37c93x->index];
                                case 6:
                                        return fdc37c93x->rtc_regs[fdc37c93x->index];
                                case 7:
                                        return fdc37c93x->kbd_regs[fdc37c93x->index];
                                case 8:
                                        return fdc37c93x->auxio_regs[fdc37c93x->index];
                                case 9:
                                        return fdc37c93x->accessbus_regs[fdc37c93x->index];
                                }
                }
        }
        return 0xff;
}

/*fdc37c932fr_init() of the C code.*/
static void fdc37c932fr_start(void) {
        fdc37c93x_t *fdc37c93x = &fdc37c93x_global;
        int c;

        io_sethandler(0x03f0, 0x0002, fdc37c93x_read, NULL, NULL, fdc37c93x_write, NULL, NULL, fdc37c93x);

        fdc_update_is_nsc(0);

        memset(&fdc37c93x_global, 0, sizeof(fdc37c93x_global));

        fdc37c93x->global_regs[0x03] = 0x03;
        fdc37c93x->global_regs[0x20] = 0x03;
        fdc37c93x->global_regs[0x21] = 0x01;
        fdc37c93x->global_regs[0x24] = 0x04;
        fdc37c93x->global_regs[0x26] = 0xf0;
        fdc37c93x->global_regs[0x27] = 0x03;

        fdc37c93x->fdc_regs[0x60] = 0x03;
        fdc37c93x->fdc_regs[0x61] = 0xf0;
        fdc37c93x->fdc_regs[0x70] = 0x06;
        fdc37c93x->fdc_regs[0x74] = 0x02;
        fdc37c93x->fdc_regs[0xf0] = 0x0e;
        fdc37c93x->fdc_regs[0xf2] = 0xff;

        fdc37c93x->ide1_regs[0x60] = 0x01;
        fdc37c93x->ide1_regs[0x61] = 0xf0;
        fdc37c93x->ide1_regs[0x62] = 0x03;
        fdc37c93x->ide1_regs[0x63] = 0xf6;
        fdc37c93x->ide1_regs[0x70] = 0x0e;
        fdc37c93x->ide1_regs[0xf0] = 0x0c;
        fdc37c93x->ide1_regs[0xf1] = 0x0d;

        fdc37c93x->lpt_regs[0x74] = 0x04;
        fdc37c93x->lpt_regs[0xf0] = 0x3c;

        fdc37c93x->com2_regs[0x74] = 0x04;
        fdc37c93x->com2_regs[0xf1] = 0x02;
        fdc37c93x->com2_regs[0xf2] = 0x03;

        fdc37c93x->rtc_regs[0x63] = 0x70;
        fdc37c93x->rtc_regs[0xf4] = 0x03;

        fdc37c93x->auxio_regs[0xb1] = 0x80;
        fdc37c93x->auxio_regs[0xc0] = 0x01;
        fdc37c93x->auxio_regs[0xc1] = 0x01;
        fdc37c93x->auxio_regs[0xc5] = 0x01;
        fdc37c93x->auxio_regs[0xc6] = 0x01;
        fdc37c93x->auxio_regs[0xc7] = 0x01;
        fdc37c93x->auxio_regs[0xc8] = 0x01;
        fdc37c93x->auxio_regs[0xc9] = 0x80;
        for (c = 0xcb; c < 0xee; c++)
                fdc37c93x->auxio_regs[c] = 0x01;

        fdc_update_densel_polarity(1);
        fdc_update_densel_force(0);
        fdd_swap = 0;
}

int metapc_chipset_start(const char *name) {
        if (strcmp(name, "fdc37c932fr"))
                return 1; /*not ours: MetaPC runs it on its C code*/
        fdc37c932fr_start();
        return 0;
}
