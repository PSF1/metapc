/*
  um8669f.c - UMC UM8669F Super I/O, part of the um866x C chipset plugin for
  MetaPC (see README.md).

  A copy of src/models/um8669f.c, the Super I/O of the Award 430VX PCI
  board: it behaves the same, register for register (tests/chipset checks
  the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chip starts locked: its ports 108h and 109h read FFh and take nothing
  but AAh written to 108h, which unlocks it (55h written to 108h locks it
  again). Unlocked, 108h takes the number of a configuration register and
  reads it back; 109h reads or writes that register. All 256 hold what is
  written to them. Every write to 109h sets the Plug and Play ports again:
  when bit 7 of register C1h is set they are there, else they are taken
  out:

    279h   (write) the number of a Plug and Play register
    A79h   (write) writes that register
    3E3h   (read) reads it; FFh for a register not listed below

  The Plug and Play registers, of the logical device chosen in 07h (bits
  2-0: 0 floppy controller, 1 serial 1, 2 serial 2, 3 parallel port, 5 game
  port), each read back as written:

    07h  the logical device
    30h  bit 0: the device is on
    60h, 61h  its address (high, low byte)
    70h  its IRQ
    74h  its DMA channel

  Any write to a register other than 07h sets the chosen device again from
  them: the floppy controller is taken off and back on when on; the serial
  port is taken off, and set at its address and IRQ when on; the parallel
  port takes both LPT1 and LPT2 off, and puts LPT1 at its address when on.
  The game port is kept but not set.

  The registers are cleared when the machine starts.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

typedef struct um8669f_t {
        int locked;
        int cur_reg_108;
        uint8_t regs_108[256];

        int cur_reg;
        int cur_device;
        struct {
                int enable;
                uint16_t addr;
                int irq;
                int dma;
        } dev[8];
} um8669f_t;

static um8669f_t um8669f_global;

#define DEV_FDC 0
#define DEV_COM1 1
#define DEV_COM2 2
#define DEV_LPT1 3
#define DEV_GAME 5

#define REG_DEVICE 0x07
#define REG_ENABLE 0x30
#define REG_ADDRHI 0x60
#define REG_ADDRLO 0x61
#define REG_IRQ 0x70
#define REG_DMA 0x74

static void um8669f_pnp_write(uint16_t port, uint8_t val, void *p) {
        um8669f_t *um8669f = (um8669f_t *)p;

        if (port == 0x279)
                um8669f->cur_reg = val;
        else {
                if (um8669f->cur_reg == REG_DEVICE)
                        um8669f->cur_device = val & 7;
                else {
                        switch (um8669f->cur_reg) {
                        case REG_ENABLE:
                                um8669f->dev[um8669f->cur_device].enable = val;
                                break;
                        case REG_ADDRLO:
                                um8669f->dev[um8669f->cur_device].addr = (um8669f->dev[um8669f->cur_device].addr & 0xff00) | val;
                                break;
                        case REG_ADDRHI:
                                um8669f->dev[um8669f->cur_device].addr =
                                        (um8669f->dev[um8669f->cur_device].addr & 0x00ff) | (val << 8);
                                break;
                        case REG_IRQ:
                                um8669f->dev[um8669f->cur_device].irq = val;
                                break;
                        case REG_DMA:
                                um8669f->dev[um8669f->cur_device].dma = val;
                                break;
                        }

                        switch (um8669f->cur_device) {
                        case DEV_FDC:
                                fdc_remove();
                                if (um8669f->dev[DEV_FDC].enable & 1)
                                        fdc_add();
                                break;
                        case DEV_COM1:
                                serial1_remove();
                                if (um8669f->dev[DEV_COM1].enable & 1)
                                        serial1_set(um8669f->dev[DEV_COM1].addr, um8669f->dev[DEV_COM1].irq);
                                break;
                        case DEV_COM2:
                                serial2_remove();
                                if (um8669f->dev[DEV_COM2].enable & 1)
                                        serial2_set(um8669f->dev[DEV_COM2].addr, um8669f->dev[DEV_COM2].irq);
                                break;
                        case DEV_LPT1:
                                lpt1_remove();
                                lpt2_remove();
                                if (um8669f->dev[DEV_LPT1].enable & 1)
                                        lpt1_init(um8669f->dev[DEV_LPT1].addr);
                                break;
                        }
                }
        }
}

static uint8_t um8669f_pnp_read(uint16_t port, void *p) {
        um8669f_t *um8669f = (um8669f_t *)p;

        switch (um8669f->cur_reg) {
        case REG_DEVICE:
                return um8669f->cur_device;
        case REG_ENABLE:
                return um8669f->dev[um8669f->cur_device].enable;
        case REG_ADDRLO:
                return um8669f->dev[um8669f->cur_device].addr & 0xff;
        case REG_ADDRHI:
                return um8669f->dev[um8669f->cur_device].addr >> 8;
        case REG_IRQ:
                return um8669f->dev[um8669f->cur_device].irq;
        case REG_DMA:
                return um8669f->dev[um8669f->cur_device].dma;
        }

        return 0xff;
}

static void um8669f_write(uint16_t port, uint8_t val, void *p) {
        um8669f_t *um8669f = (um8669f_t *)p;

        if (um8669f->locked) {
                if (port == 0x108 && val == 0xaa)
                        um8669f->locked = 0;
        } else {
                if (port == 0x108) {
                        if (val == 0x55)
                                um8669f->locked = 1;
                        else
                                um8669f->cur_reg_108 = val;
                } else {
                        um8669f->regs_108[um8669f->cur_reg_108] = val;

                        io_removehandler(0x0279, 0x0001, NULL, NULL, NULL, um8669f_pnp_write, NULL, NULL, um8669f);
                        io_removehandler(0x0a79, 0x0001, NULL, NULL, NULL, um8669f_pnp_write, NULL, NULL, um8669f);
                        io_removehandler(0x03e3, 0x0001, um8669f_pnp_read, NULL, NULL, NULL, NULL, NULL, um8669f);
                        if (um8669f->regs_108[0xc1] & 0x80) {
                                io_sethandler(0x0279, 0x0001, NULL, NULL, NULL, um8669f_pnp_write, NULL, NULL, um8669f);
                                io_sethandler(0x0a79, 0x0001, NULL, NULL, NULL, um8669f_pnp_write, NULL, NULL, um8669f);
                                io_sethandler(0x03e3, 0x0001, um8669f_pnp_read, NULL, NULL, NULL, NULL, NULL, um8669f);
                        }
                }
        }
}

static uint8_t um8669f_read(uint16_t port, void *p) {
        um8669f_t *um8669f = (um8669f_t *)p;

        if (um8669f->locked)
                return 0xff;

        if (port == 0x108)
                return um8669f->cur_reg_108; /*???*/
        else
                return um8669f->regs_108[um8669f->cur_reg_108];
}

/*um8669f_init() of the C code.*/
void um8669f_start(void) {
        memset(&um8669f_global, 0, sizeof(um8669f_t));

        um8669f_global.locked = 1;

        io_sethandler(0x0108, 0x0002, um8669f_read, NULL, NULL, um8669f_write, NULL, NULL, &um8669f_global);
}
