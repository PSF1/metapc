/*
  fdc37c669.c - SMSC FDC37C669 Super I/O: floppy controller, two serial ports
  and a parallel port, set up by the BIOS through configuration registers.

  A port of the FDC37C669 of 86Box (src/sio/sio_fdc37c669.c) to PCem's
  floppy, serial and parallel port code. Differences from 86Box:
  - The floppy controller only answers at 3F0h (PCem has no secondary
    floppy controller address); any other address leaves it off.
  - No IDE interface (the chip's IDE decode is unused on the boards MetaPC
    gives it) and no UART clock selection.
  - The parallel port's EPP/ECP modes and FIFO, the floppy controller's PS/2
    modes, DMA channel and IRQ are not remapped: PCem's devices keep their
    standard ones.

  Original code (86Box, https://86box.net/, GNU GPL version 2 or later):
    sio_fdc37c669.c: Copyright 2016-2024 Miran Grca, <mgrca8@gmail.com>.

  Port and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  Configuration: writing 55h twice to 3F0h (370h on boards that tie SYSOPT
  high, such as the Tyan S1564D) enters configuration mode; then that port
  selects a register and the next one reads or writes it, until AAh is
  written to it. At power-on every device is off: the BIOS turns them on.
*/

#include <string.h>
#include "ibm.h"

#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"
#include "fdc37c669.h"
#ifdef PCEM_TINYCC
#include "c-plugins.h"
#endif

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

/*The configuration port: 3F0h, or 370h on boards that tie SYSOPT high.*/
void fdc37c669_init_at(uint16_t config_port) {
        fdc37c669_t *dev = &fdc37c669_global;

#ifdef PCEM_TINYCC
        /*plugins/chipset/fdc37c669, which tells the port by the name*/
        if (c_chipset_start(config_port == 0x370 ? "fdc37c669_370" : "fdc37c669"))
                return;
#endif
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

void fdc37c669_init() { fdc37c669_init_at(0x3f0); }
