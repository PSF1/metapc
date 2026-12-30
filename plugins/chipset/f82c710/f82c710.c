/*
 * f82c710.c - Chips & Technologies F82C710 Universal Peripheral Controller
 * (UPC), a C chipset plugin for MetaPC (see README.md).
 *
 * A copy of src/devices/f82c710_upc.c, the Super I/O of the Amstrad PC5086 and
 * the Hyundai Super-286TR: it behaves the same, register for register
 * (tests/chipset checks the two against each other).
 *
 * MetaPC changes:
 *   Copyright (C) 2026 Pedro A. Pelaez
 *
 * Original code (PCem, https://pcem-emulator.co.uk/):
 *
 * Copyright (c) 2020 Eluan Costa Miranda <eluancm@gmail.com> All rights reserved.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 *
 * ---------------------------------------------------------------------------
 *
 * What it does
 *
 * The configuration registers have no fixed port, and are closed until five
 * writes in a row give them one: any value to 2FAh, its complement to 3FAh, 36h
 * to 3FAh, the port divided by 4 to 3FAh and the complement of that to 2FAh.
 * Then that port takes the number of a register (bits 3-0) and reads it back,
 * and the port after it reads or writes that register.
 *
 *   00h  bit 2: serial port 1 is on; bit 3: the parallel port. A write here
 *        gives them the addresses in 04h and 06h
 *   04h  address of serial port 1, divided by 4
 *   06h  address of the parallel port, divided by 4
 *   0Ch  bit 7: the IDE controller is on, unless bit 6 (XT mode, not there) is
 *        set; bit 5: the floppy controller
 *   0Dh  address of the PS/2 mouse port, divided by 4; 0 turns it off
 *   0Fh  reads the port of the registers, divided by 4; a write closes them
 *
 * The others only keep what is written. The IRQ of the serial port is a jumper
 * of the board, one of the machine's settings.
 *
 * The mouse port has two ports: the data, and the status after it:
 *
 *   bit 0  idle: no byte from the mouse waits (read only)
 *   bit 1  a byte from the mouse waits in the data port (read only)
 *   bit 2  a byte can be sent to the mouse, always so (read only)
 *   bit 3  reset: the bytes that wait are thrown away
 *   bit 4  a byte that arrives raises the IRQ: 2 on the PC5086, 12 on others
 *   bit 5  error, never set
 *   bit 6  clear, as reset
 *   bit 7  on
 *
 * A timer looks each millisecond for a byte the mouse has sent. The mouse
 * itself is MetaPC's (src/mouse/mouse_ps2.c): what it sends is in
 * mouse_queue, and upc_mouse_send() sends it a byte.
 *
 * Not there: the IRQ of the parallel port, its bidirectional mode, the serial
 * port's clock and test modes, the general purpose chip select, IDE in XT
 * mode, the real time clock's chip select and power down.
 */
#include "ibm.h"
#include "device.h"
#include "f82c710_upc.h"
#include "fdc.h"
#include "ide.h"
#include "io.h"
#include "keyboard_at.h"
#include "lpt.h"
#include "pic.h"
#include "serial.h"
#include "timer.h"

#define UPC_MOUSE_DEV_IDLE 0x01   /* bit 0, Device Idle */
#define UPC_MOUSE_RX_FULL 0x02    /* bit 1, Device Char received */
#define UPC_MOUSE_TX_IDLE 0x04    /* bit 2, Device XMIT Idle */
#define UPC_MOUSE_RESET 0x08      /* bit 3, Device Reset */
#define UPC_MOUSE_INTS_ON 0x10    /* bit 4, Device Interrupt On */
#define UPC_MOUSE_ERROR_FLAG 0x20 /* bit 5, Device Error */
#define UPC_MOUSE_CLEAR 0x40      /* bit 6, Device Clear */
#define UPC_MOUSE_ENABLE 0x80     /* bit 7, Device Enable */

typedef struct upc_t {
        int configuration_state; /*state of algorithm to enter configuration mode*/
        int configuration_mode;
        uint8_t next_value; /*next expected value of configuration algorithm*/
        uint16_t cri_addr;  /*cri = configuration index register, addr is even*/
        uint16_t cap_addr;  /*cap = configuration access port, addr is odd and is cri_addr + 1*/
        uint8_t cri;        /*currently indexed register*/

        /*these regs are not affected by reset*/
        uint8_t regs[15]; /*there are 16 indexes, but no need to store the last one: R = cri_addr / 4, W = exit config mode*/

        int serial_irq;
        int parallel_irq; /*TODO: currently not implemented in PCem*/

        int mouse_irq;
        uint16_t mdata_addr;  /*Address of PS/2 data register*/
        uint16_t mstat_addr;  /*Address of PS/2 status register*/
        uint8_t mouse_status; /*Mouse interface status register*/
        uint8_t mouse_data;   /*Mouse interface data register*/
        pc_timer_t mouse_delay_timer;
} upc_t;

static upc_t upc;

static uint8_t upc_config_read(uint16_t port, void *priv);
static void upc_config_write(uint16_t port, uint8_t val, void *priv);

static void upc_mouse_disable(upc_t *upc);
static void upc_mouse_enable(upc_t *upc);
static uint8_t upc_mouse_read(uint16_t port, void *priv);
static void upc_mouse_write(uint16_t port, uint8_t val, void *priv);
static void upc_mouse_poll(void *priv);

static void upc_update_config(upc_t *upc) {
        switch (upc->cri) {
        case 0:
                if (upc->regs[0] & 0x4) {
                        serial1_set(upc->regs[4] * 4, upc->serial_irq);
                        pclog("UPC: UART at %04X, irq %d\n", upc->regs[4] * 4, upc->serial_irq);
                } else {
                        serial1_remove();
                        pclog("UPC: UART disabled\n");
                }
                if (upc->regs[0] & 0x8) {
                        lpt1_init(upc->regs[6] * 4);
                        pclog("UPC: PARALLEL at %04X, irq %d\n", upc->regs[6] * 4, upc->parallel_irq);
                } else {
                        lpt1_remove();
                        pclog("UPC: PARALLEL disabled\n");
                }
                if ((upc->regs[0] & 0x60) != 0)
                        pclog("UPC: Oscillator control not implemented!\n");
                break;

        case 1:
                if ((upc->regs[1] & 0x80) != 0)
                        pclog("UPC: Restricted serial reset not implemented!\n");
                if ((upc->regs[1] & 0x80) != 0)
                        pclog("UPC: Restricted serial reset not implemented!\n");
                if ((upc->regs[1] & 0x40) != 0)
                        pclog("UPC: Bidirectional parallel port support not implemented!\n");
                if ((upc->regs[1] & 0x38) != 0)
                        pclog("UPC: UART force CTS, DSR, DCD not implemented!\n");
                break;

        case 2:
                if ((upc->regs[2] & 0x70) != 0)
                        pclog("UPC: UART clock control not implemented!\n");
                break;

        case 9:
                if (upc->regs[9] == 0xb0)
                        pclog("UPC: GPCS not implemented! (at default address: %04X)\n", upc->regs[9] * 4);
                else if (upc->regs[9] != 0)
                        pclog("UPC: GPCS not implemented! (at address: %04X)\n", upc->regs[9] * 4);
                break;

        case 12:
                /* Adding the IDE and floppy controllers when they are already present causes problems.*/
                /* FIX: remove floppy and IDE controllers before adding them again if needed. */
                fdc_remove();
                ide_pri_disable();
                if ((upc->regs[12] & 0x40) != 0) {
                        pclog("UPC: IDE XT mode not implemented!\n");
                } else {
                        if (upc->regs[12] & 0x80) {
                                ide_pri_enable();
                                pclog("UPC: AT IDE enabled\n");
                        } else {
                                pclog("UPC: AT IDE disabled\n");
                        }
                }

                if (upc->regs[12] & 0x20) {
                        fdc_add();
                        pclog("UPC: FDC enabled\n");
                } else {
                        pclog("UPC: FDC disabled\n");
                }

                if ((upc->regs[12] & 0x10) != 0)
                        pclog("UPC: FDC power down mode not implemented!\n");
                if ((upc->regs[12] & 0x0C) != 0)
                        pclog("UPC: RTCCS not implemented!\n");
                if ((upc->regs[12] & 0x01) != 0)
                        pclog("UPC: PS/2 mouse port power down not implemented!\n");
                break;

        case 13:
                /*Out of its address so far: a port set twice would send each command to the mouse twice.*/
                upc_mouse_disable(upc);
                if (upc->regs[13] != 0) {
                        upc->mdata_addr = upc->regs[13] * 4;
                        upc->mstat_addr = upc->mdata_addr + 1;
                        pclog("UPC: PS/2 mouse port at %04X, irq %d\n", upc->mdata_addr, upc->mouse_irq);
                        upc_mouse_enable(upc);
                } else {
                        pclog("UPC: PS/2 mouse port disabled\n");
                }

        case 14:
                if (upc->regs[14] != 0)
                        pclog("UPC: Test mode not implemented!\n");
                break;
        }
}

static uint8_t upc_config_read(uint16_t port, void *priv) {
        upc_t *upc = (upc_t *)priv;
        uint8_t temp = 0xff;

        if (upc->configuration_mode) {
                if (port == upc->cri_addr) {
                        temp = upc->cri;
                } else if (port == upc->cap_addr) {
                        if (upc->cri == 0xf)
                                temp = upc->cri_addr / 4;
                        else
                                temp = upc->regs[upc->cri];
                }
        }

        return temp;
}

static void upc_config_write(uint16_t port, uint8_t val, void *priv) {
        upc_t *upc = (upc_t *)priv;
        int configuration_state_event = 0;

        switch (port) {
        case 0x2fa:
                /* Execute configuration step 1 for any value except 9, ff or 36 */
                if (upc->configuration_state == 0) {
                        configuration_state_event = 1;
                        /* next value should be the 1's complement of the current one */
                        upc->next_value = 0xff - val;
                } else if (upc->configuration_state == 4) {
                        uint8_t addr_verify = upc->cri_addr / 4;
                        addr_verify += val;
                        if (addr_verify == 0xff) {
                                upc->configuration_mode = 1;
                                /*TODO: is the value of cri reset here or when exiting configuration mode?*/
                                io_sethandler(upc->cri_addr, 0x0002, upc_config_read, NULL, NULL, upc_config_write, NULL, NULL,
                                              upc);
                                pclog("UPC: in configuration mode at %04X\n", upc->cri_addr);
                        } else {
                                upc->configuration_mode = 0;
                                pclog("UPC: configuration mode failed (sum = %02X)\n", addr_verify);
                        }
                }
                break;
        case 0x3fa:
                /* go to configuration step 2 if value is the expected one */
                if (upc->configuration_state == 1 && val == upc->next_value)
                        configuration_state_event = 1;
                else if (upc->configuration_state == 2 && val == 0x36)
                        configuration_state_event = 1;
                else if (upc->configuration_state == 3) {
                        upc->cri_addr = val * 4;
                        upc->cap_addr = upc->cri_addr + 1;
                        configuration_state_event = 1;
                }
                break;
        default:
                break;
        }
        if (upc->configuration_mode) {
                if (port == upc->cri_addr) {
                        upc->cri = val & 0xf;

                } else if (port == upc->cap_addr) {
                        if (upc->cri == 0xf) {
                                pclog("UPC: exiting configuration mode\n");
                                upc->configuration_mode = 0;
                                io_removehandler(upc->cri_addr, 0x0002, upc_config_read, NULL, NULL, upc_config_write, NULL, NULL,
                                                 upc);
                        } else {
                                upc->regs[upc->cri] = val;
                                /* configuration should be updated at each register write, otherwise PC5086 do not detect ports
                                 * correctly */
                                upc_update_config(upc);
                        }
                }
        }

        /*TODO: is the state only reset when accessing 0x2fa and 0x3fa wrongly?*/
        if ((port == 0x2fa || port == 0x3fa) && configuration_state_event)
                upc->configuration_state++;
        else
                upc->configuration_state = 0;
}

/*upc_init() of the C code.*/
static void upc_start(void) {
        pclog("UPC INIT\n");

        /* Disable all peripherals. upc_update_config will enable configured peripherals */
        serial1_remove();
        serial2_remove();
        lpt1_remove();
        lpt2_remove();
        fdc_remove();
        ide_pri_disable();
        ide_sec_disable();
        serial1_set_has_fifo(0);

        memset(&upc, 0, sizeof(upc));

        upc.serial_irq = device_get_config_int("serial_irq");
        upc.parallel_irq = device_get_config_int("parallel_irq");

        /*because of these addresses, serial ports must be 16450 without fifos*/
        io_sethandler(0x02fa, 0x0001, NULL, NULL, NULL, upc_config_write, NULL, NULL, &upc);
        io_sethandler(0x03fa, 0x0001, NULL, NULL, NULL, upc_config_write, NULL, NULL, &upc);

        upc.regs[0] = 0x0c;
        upc.regs[1] = 0x00;
        upc.regs[2] = 0x00;
        upc.regs[3] = 0x00;
        upc.regs[4] = 0xfe;
        upc.regs[5] = 0x00;
        upc.regs[6] = 0x9e;
        upc.regs[7] = 0x00;
        upc.regs[8] = 0x00;
        upc.regs[9] = 0xb0;
        upc.regs[10] = 0x00;
        upc.regs[11] = 0x00;
        upc.regs[12] = 0xa0;
        upc.regs[13] = 0x00;
        upc.regs[14] = 0x00;

        for (upc.cri = 0; upc.cri < 15; upc.cri++)
                upc_update_config(&upc);
        upc.cri = 0;

        /********************* Initialize mouse interface ********************/
        if (romset == ROM_PC5086) /* IRQ is 2 for PC5086 and 12 for others */
                upc.mouse_irq = 2;
        else
                upc.mouse_irq = 12;
        upc.mdata_addr = upc.regs[13] * 4;
        upc.mstat_addr = upc.mdata_addr + 1;
        upc.mouse_status = UPC_MOUSE_DEV_IDLE | UPC_MOUSE_TX_IDLE;
        upc.mouse_data = 0xff;
        /* Set timer for mouse polling */
        timer_add(&upc.mouse_delay_timer, upc_mouse_poll, &upc, 1);
}

/****************** PS/2 mouse port *********************/
static uint8_t upc_mouse_read(uint16_t port, void *priv) {
        upc_t *upc = (upc_t *)priv;
        uint8_t temp = 0xff;
        if (port == upc->mstat_addr) {
                temp = upc->mouse_status;
        }

        if (port == upc->mdata_addr && (upc->mouse_status & UPC_MOUSE_RX_FULL)) {
                temp = upc->mouse_data;
                upc->mouse_data = 0xff;
                upc->mouse_status &= ~UPC_MOUSE_RX_FULL;
                upc->mouse_status |= UPC_MOUSE_DEV_IDLE;
        }

        return temp;
}

static void upc_mouse_write(uint16_t port, uint8_t val, void *priv) {
        upc_t *upc = (upc_t *)priv;
        if (port == upc->mstat_addr) {
                /* write status bits
                 * DEV_IDLE, TX_IDLE, RX_FULL and ERROR_FLAG bits are unchanged
                 */
                upc->mouse_status = (val & 0xD8) | (upc->mouse_status & 0x27);
                if (upc->mouse_status & UPC_MOUSE_ENABLE)
                        mouse_scan = 1;
                else
                        mouse_scan = 0;
                if (upc->mouse_status & (UPC_MOUSE_CLEAR | UPC_MOUSE_RESET)) {
                        /* if CLEAR or RESET bit is set, clear mouse queue */
                        mouse_queue_start = mouse_queue_end;
                        upc->mouse_status &= ~UPC_MOUSE_RX_FULL;
                        upc->mouse_status |= UPC_MOUSE_DEV_IDLE | UPC_MOUSE_TX_IDLE;
                        mouse_scan = 0;
                }
        }

        if (port == upc->mdata_addr) {
                if ((upc->mouse_status & UPC_MOUSE_TX_IDLE) && (upc->mouse_status & UPC_MOUSE_ENABLE)) {
                        upc->mouse_data = val;
                        upc_mouse_send(val); /*to the mouse, which stays in MetaPC*/
                }
        }
}

static void upc_mouse_disable(upc_t *upc) {
        io_removehandler(upc->mdata_addr, 0x0002, upc_mouse_read, NULL, NULL, upc_mouse_write, NULL, NULL, upc);
}

static void upc_mouse_enable(upc_t *upc) {
        io_sethandler(upc->mdata_addr, 0x0002, upc_mouse_read, NULL, NULL, upc_mouse_write, NULL, NULL, upc);
}

static void upc_mouse_poll(void *priv) {
        upc_t *upc = (upc_t *)priv;
        timer_advance_u64(&upc->mouse_delay_timer, (1000 * TIMER_USEC));

        /* check if there is something in the mouse queue */
        if (mouse_queue_start != mouse_queue_end) {
                if ((upc->mouse_status & UPC_MOUSE_ENABLE) && !(upc->mouse_status & UPC_MOUSE_RX_FULL)) {
                        upc->mouse_data = mouse_queue[mouse_queue_start];
                        mouse_queue_start = (mouse_queue_start + 1) & 0xf;
                        /* update mouse status */
                        upc->mouse_status |= UPC_MOUSE_RX_FULL;
                        upc->mouse_status &= ~(UPC_MOUSE_DEV_IDLE);
                        /* raise IRQ if enabled */
                        if (upc->mouse_status & UPC_MOUSE_INTS_ON) {
                                picint(1 << upc->mouse_irq);
                        }
                }
        }
}

int metapc_chipset_start(const char *name) {
        if (strcmp(name, "f82c710"))
                return 1; /*not ours: MetaPC runs it on its C code*/
        upc_start();
        return 0;
}
