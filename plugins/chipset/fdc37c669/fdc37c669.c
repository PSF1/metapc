/*
  fdc37c669.c - SMSC FDC37C669 Super I/O, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/fdc37c669.c, the Super I/O of the Tyan S1564D Tomcat
  IV and one of the two of the FIC VA-503+: it behaves the same, register for
  register (tests/chipset checks the two against each other). That file is a
  port of the FDC37C669 of 86Box (src/sio/sio_fdc37c669.c) to PCem's floppy,
  serial and parallel port code.

  Original code (86Box, https://86box.net/, GNU GPL version 2 or later):
    sio_fdc37c669.c: Copyright 2016-2024 Miran Grca, <mgrca8@gmail.com>.

  Port and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chip has a configuration port and a data port after it: 3F0h and 3F1h,
  or 370h and 371h on boards that tie its SYSOPT pin high. MetaPC names the
  chip after them: "fdc37c669" and "fdc37c669_370".

  Writing 55h twice in a row to the configuration port enters configuration
  mode; until then both ports read FFh. In it, the configuration port takes
  the number of a register and reads it back, and the data port reads or
  writes that register; AAh written to the configuration port leaves it.
  Clearing bit 7 of register 01h closes registers 00h-0Fh (they read FFh and
  take nothing) until the machine is reset.

  The registers that do something; the others only keep what is written, some
  of them only part of the bits (see fdc37c669_write()):

    00h  bit 3: the floppy controller is powered
    01h  bit 2: the parallel port is powered; bit 7: see above
    02h  bit 3: serial port 1 is powered; bit 7: serial port 2
    03h  bit 1: the floppy controller's enhanced mode
    04h  bit 0: EPP mode, the parallel port's address loses its bit 2
    05h  bits 4-3: the floppy controller's density select output
    0Bh  bits 1-0, 3-2: RWC of floppy drives 0 and 1
    0Dh, 0Eh  the chip's ID (03h) and revision (02h), read only
    20h  address of the floppy controller, bits 9-4 in bits 7-2
    23h  address of the parallel port, bits 9-2
    24h, 25h  addresses of serial ports 1 and 2, bits 9-3 in bits 7-1
    28h  IRQs of serial port 1 (bits 7-4) and 2 (bits 3-0)

  A device is on when it is powered and bits 9-8 of its address are not both
  0. The floppy controller only answers at 3F0h: any other address leaves it
  off. When the machine starts every device is powered with no address, so
  all are off until the BIOS gives them one.

  Not there: the IDE decode, the UART clocks, the parallel port's EPP and ECP
  modes, and the floppy controller's PS/2 modes, DMA channel and IRQ.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

typedef struct fdc37c669_t {
        int tries;     /* 55h writes seen on the way into configuration mode */
        int locked;    /* in configuration mode */
        int rw_locked; /* CR1 bit 7 clear: CR0-CRF are read-only */
        int cur_reg;
        uint8_t regs[256];
} fdc37c669_t;

static fdc37c669_t fdc37c669_global;

static void fdc37c669_fdc_handler(fdc37c669_t *dev) {
        fdc_remove();
        /*CR0 bit 3: floppy controller powered; CR20: its address A9-A4 in bits 7-2, off when A9-A8 are 0.*/
        if ((dev->regs[0x00] & 0x08) && (dev->regs[0x20] & 0xc0)) {
                if ((dev->regs[0x20] << 2) == 0x3f0)
                        fdc_add();
                else
                        pclog("FDC37C669: floppy controller at %03X, which MetaPC does not emulate\n", dev->regs[0x20] << 2);
        }
}

static void fdc37c669_uart_handler(fdc37c669_t *dev, int uart) {
        uint8_t base = dev->regs[0x24 + uart];
        uint8_t powered = dev->regs[0x02] & (uart ? 0x80 : 0x08);
        int irq = (dev->regs[0x28] >> (uart ? 0 : 4)) & 0x0f;

        if (uart)
                serial2_remove();
        else
                serial1_remove();

        /*CR24/CR25: address A9-A3 in bits 7-1, off when A9-A8 are 0.*/
        if (powered && (base & 0xc0)) {
                if (uart)
                        serial2_set(base << 2, irq);
                else
                        serial1_set(base << 2, irq);
        }
}

static void fdc37c669_lpt_handler(fdc37c669_t *dev) {
        /*In EPP mode (CR4 bit 0) the port takes 8 addresses, so A2 is not decoded.*/
        uint8_t mask = ~(dev->regs[0x04] & 0x01);

        lpt1_remove();
        lpt2_remove();
        /*CR1 bit 2: parallel port powered; CR23: address A9-A2, off when A9-A8 are 0.*/
        if ((dev->regs[0x01] & 0x04) && (dev->regs[0x23] >= 0x40))
                lpt1_init((uint16_t)(dev->regs[0x23] & mask) << 2);
}

static void fdc37c669_write(uint16_t port, uint8_t val, void *p) {
        fdc37c669_t *dev = (fdc37c669_t *)p;
        int index = !(port & 1);
        uint8_t valxor = val ^ dev->regs[dev->cur_reg];

        if (index) {
                if (val == 0x55 && !dev->locked) {
                        dev->tries = (dev->tries + 1) & 1;
                        if (!dev->tries)
                                dev->locked = 1;
                } else if (dev->locked) {
                        if (val == 0xaa)
                                dev->locked = 0;
                        else
                                dev->cur_reg = val;
                } else
                        dev->tries = 0;
                return;
        }

        if (!dev->locked || (dev->rw_locked && dev->cur_reg <= 0x0f))
                return;

        switch (dev->cur_reg) {
        case 0x00:
                dev->regs[0x00] = (dev->regs[0x00] & 0x74) | (val & 0x8b);
                if (valxor & 0x08)
                        fdc37c669_fdc_handler(dev);
                break;
        case 0x01:
                dev->regs[0x01] = (dev->regs[0x01] & 0x73) | (val & 0x8c);
                if (valxor & 0x0c)
                        fdc37c669_lpt_handler(dev);
                if (valxor & 0x80)
                        dev->rw_locked = !(val & 0x80);
                break;
        case 0x02:
                dev->regs[0x02] = (dev->regs[0x02] & 0x77) | (val & 0x88);
                if (valxor & 0x08)
                        fdc37c669_uart_handler(dev, 0);
                if (valxor & 0x80)
                        fdc37c669_uart_handler(dev, 1);
                break;
        case 0x03:
                dev->regs[0x03] = (dev->regs[0x03] & 0x08) | (val & 0xf7);
                if (valxor & 0x02)
                        fdc_update_enh_mode(!!(val & 0x02));
                break;
        case 0x04:
                dev->regs[0x04] = val;
                if (valxor & 0x03)
                        fdc37c669_lpt_handler(dev);
                break;
        case 0x05:
                dev->regs[0x05] = (dev->regs[0x05] & 0x83) | (val & 0x7c);
                if (valxor & 0x18)
                        fdc_update_densel_force((val & 0x18) >> 3);
                break;
        case 0x06:
                dev->regs[0x06] = val;
                break;
        case 0x07:
                dev->regs[0x07] = (dev->regs[0x07] & 0x06) | (val & 0xf9);
                break;
        case 0x08:
                dev->regs[0x08] = (dev->regs[0x08] & 0x0f) | (val & 0xf0);
                break;
        case 0x09:
                dev->regs[0x09] = (dev->regs[0x09] & 0x38) | (val & 0xc7);
                break;
        case 0x0a:
                dev->regs[0x0a] = (dev->regs[0x0a] & 0xf0) | (val & 0x0f);
                break;
        case 0x0b:
                dev->regs[0x0b] = val;
                if (valxor & 0x03)
                        fdc_update_rwc(0, val & 0x03);
                if (valxor & 0x0c)
                        fdc_update_rwc(1, (val & 0x0c) >> 2);
                break;
        case 0x0c:
        case 0x0f:
                dev->regs[dev->cur_reg] = val;
                break;
        case 0x10:
                dev->regs[0x10] = (dev->regs[0x10] & 0x07) | (val & 0xf8);
                break;
        case 0x11:
                dev->regs[0x11] = (dev->regs[0x11] & 0xfc) | (val & 0x03);
                break;
        case 0x20:
                dev->regs[0x20] = val & 0xfc;
                if (valxor & 0xfc)
                        fdc37c669_fdc_handler(dev);
                break;
        case 0x21:
                dev->regs[0x21] = val & 0xfc;
                break;
        case 0x22:
                dev->regs[0x22] = (dev->regs[0x22] & 0x03) | (val & 0xfc);
                break;
        case 0x23:
                dev->regs[0x23] = val;
                if (valxor)
                        fdc37c669_lpt_handler(dev);
                break;
        case 0x24:
        case 0x25:
                dev->regs[dev->cur_reg] = val & 0xfe;
                if (valxor & 0xfe)
                        fdc37c669_uart_handler(dev, dev->cur_reg - 0x24);
                break;
        case 0x26:
        case 0x27:
                dev->regs[dev->cur_reg] = val;
                break;
        case 0x28:
                dev->regs[0x28] = val;
                if (valxor & 0xf0)
                        fdc37c669_uart_handler(dev, 0);
                if (valxor & 0x0f)
                        fdc37c669_uart_handler(dev, 1);
                break;
        case 0x29:
                dev->regs[0x29] = val & 0x0f;
                break;
        default:
                if (dev->cur_reg >= 0x12 && dev->cur_reg <= 0x1f)
                        dev->regs[dev->cur_reg] = val;
                break;
        }
}

static uint8_t fdc37c669_read(uint16_t port, void *p) {
        fdc37c669_t *dev = (fdc37c669_t *)p;

        if (!dev->locked)
                return 0xff;
        if (!(port & 1))
                return dev->cur_reg;
        if (!dev->rw_locked || dev->cur_reg > 0x0f)
                return dev->regs[dev->cur_reg];
        return 0xff;
}

/*fdc37c669_init_at() of the C code.*/
static void fdc37c669_start(uint16_t config_port) {
        fdc37c669_t *dev = &fdc37c669_global;

        memset(dev, 0, sizeof(fdc37c669_t));

        /*Power-on values; every device is off until the BIOS gives it an address.*/
        dev->regs[0x00] = 0x28;
        dev->regs[0x01] = 0x9c;
        dev->regs[0x02] = 0x88;
        dev->regs[0x03] = 0x78;
        dev->regs[0x06] = 0xff;
        dev->regs[0x0d] = 0x03; /*device ID*/
        dev->regs[0x0e] = 0x02; /*device revision*/
        dev->regs[0x1e] = 0x3c; /*game port chip select*/
        dev->regs[0x20] = 0x3c;
        dev->regs[0x21] = 0x3c;
        dev->regs[0x22] = 0x3d;

        io_sethandler(config_port, 0x0002, fdc37c669_read, NULL, NULL, fdc37c669_write, NULL, NULL, dev);

        fdc37c669_fdc_handler(dev);
        fdc37c669_uart_handler(dev, 0);
        fdc37c669_uart_handler(dev, 1);
        fdc37c669_lpt_handler(dev);
}

int metapc_chipset_start(const char *name) {
        if (!strcmp(name, "fdc37c669"))
                fdc37c669_start(0x3f0);
        else if (!strcmp(name, "fdc37c669_370"))
                fdc37c669_start(0x370);
        else
                return 1; /*not one of ours: MetaPC runs it on its C code*/
        return 0;
}
