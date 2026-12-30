/*
  pc87307.c - National Semiconductor PC87307 Super I/O, a C chipset plugin
  for MetaPC (see README.md).

  A copy of src/models/pc87307.c, the Super I/O of the Intel VS440FX: it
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

  Port 2Eh takes the number of a configuration register; port 2Fh reads or
  writes that register. A read of 2Eh gives the register too, not its number.

    07h  the logical device chosen (bits 3-0)
    20h  the chip's ID, 20h (read only)
    21h, 22h  configuration 1 and 2: 04h and 03h, read only

  and, one of each for every logical device:

    30h  bit 0: the device is on
    60h, 61h  its address, high and low byte
    70h  its IRQ
    74h  its DMA channel

  The logical devices are 0 keyboard controller, 1 mouse, 2 real time clock,
  3 floppy controller, 4 parallel port, 5 serial port 2, 6 serial port 1,
  7 general purpose ports and 8 power management. All of them keep what is
  written to their registers, but only 3 to 6 do something: a write to any
  register but 07h with one of them chosen sets it again. The floppy
  controller is always at its usual address, and its IRQ and DMA channel, the
  parallel port's IRQ and every DMA channel are only kept.

  Devices 9 to 15 can be chosen but are not there: their registers read FFh
  and take nothing, and so does any register not named above. All devices
  start off, with every register 0.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

typedef struct pc87307_t {
        int cur_reg;
        int cur_device;

        uint8_t superio_cfg1, superio_cfg2;

        struct {
                int enable;
                uint16_t addr;
                int irq;
                int dma;
        } dev[9];
} pc87307_t;

static pc87307_t pc87307_global;

#define DEV_KBC 0
#define DEV_MOUSE 1
#define DEV_RTC 2
#define DEV_FDC 3
#define DEV_LPT 4
#define DEV_COM2 5
#define DEV_COM1 6
#define DEV_GPIO 7
#define DEV_POWER 8

#define REG_DEVICE 0x07
#define REG_SID 0x20
#define REG_SUPERIO_CFG1 0x21
#define REG_SUPERIO_CFG2 0x22
#define REG_ENABLE 0x30
#define REG_ADDRHI 0x60
#define REG_ADDRLO 0x61
#define REG_IRQ 0x70
#define REG_DMA 0x74

static void pc87307_write(uint16_t port, uint8_t val, void *p) {
        pc87307_t *pc87307 = (pc87307_t *)p;

        if (port == 0x2e)
                pc87307->cur_reg = val;
        else {
                if (pc87307->cur_reg == REG_DEVICE)
                        pc87307->cur_device = val & 0xf;
                else {
                        switch (pc87307->cur_reg) {
                        case REG_ENABLE:
                                if (pc87307->cur_device <= DEV_POWER)
                                        pc87307->dev[pc87307->cur_device].enable = val;
                                break;
                        case REG_ADDRLO:
                                if (pc87307->cur_device <= DEV_POWER)
                                        pc87307->dev[pc87307->cur_device].addr =
                                                (pc87307->dev[pc87307->cur_device].addr & 0xff00) | val;
                                break;
                        case REG_ADDRHI:
                                if (pc87307->cur_device <= DEV_POWER)
                                        pc87307->dev[pc87307->cur_device].addr =
                                                (pc87307->dev[pc87307->cur_device].addr & 0x00ff) | (val << 8);
                                break;
                        case REG_IRQ:
                                if (pc87307->cur_device <= DEV_POWER)
                                        pc87307->dev[pc87307->cur_device].irq = val;
                                break;
                        case REG_DMA:
                                if (pc87307->cur_device <= DEV_POWER)
                                        pc87307->dev[pc87307->cur_device].dma = val;
                                break;
                        }

                        switch (pc87307->cur_device) {
                        case DEV_FDC:
                                fdc_remove();
                                if (pc87307->dev[DEV_FDC].enable & 1)
                                        fdc_add();
                                break;
                        case DEV_COM1:
                                serial1_remove();
                                if (pc87307->dev[DEV_COM1].enable & 1)
                                        serial1_set(pc87307->dev[DEV_COM1].addr, pc87307->dev[DEV_COM1].irq);
                                break;
                        case DEV_COM2:
                                serial2_remove();
                                if (pc87307->dev[DEV_COM2].enable & 1)
                                        serial2_set(pc87307->dev[DEV_COM2].addr, pc87307->dev[DEV_COM2].irq);
                                break;
                        case DEV_LPT:
                                lpt1_remove();
                                lpt2_remove();
                                if (pc87307->dev[DEV_LPT].enable & 1)
                                        lpt1_init(pc87307->dev[DEV_LPT].addr);
                                break;
                        }
                }
        }
}

static uint8_t pc87307_read(uint16_t port, void *p) {
        pc87307_t *pc87307 = (pc87307_t *)p;

        /*Logical devices 9 to 15 can be chosen, but are not there.*/
        if (pc87307->cur_reg >= REG_ENABLE && pc87307->cur_device > DEV_POWER)
                return 0xff;

        switch (pc87307->cur_reg) {
        case REG_DEVICE:
                return pc87307->cur_device;
        case REG_SID:
                return 0x20; /*PC87307*/
        case REG_SUPERIO_CFG1:
                return pc87307->superio_cfg1;
        case REG_SUPERIO_CFG2:
                return pc87307->superio_cfg2;
        case REG_ENABLE:
                return pc87307->dev[pc87307->cur_device].enable;
        case REG_ADDRLO:
                return pc87307->dev[pc87307->cur_device].addr & 0xff;
        case REG_ADDRHI:
                return pc87307->dev[pc87307->cur_device].addr >> 8;
        case REG_IRQ:
                return pc87307->dev[pc87307->cur_device].irq;
        case REG_DMA:
                return pc87307->dev[pc87307->cur_device].dma;
        }

        return 0xff;
}

/*pc87307_init() of the C code.*/
static void pc87307_start(uint16_t base) {
        memset(&pc87307_global, 0, sizeof(pc87307_t));

        pc87307_global.superio_cfg1 = 0x04;
        pc87307_global.superio_cfg2 = 0x03;

        io_sethandler(base, 0x0002, pc87307_read, NULL, NULL, pc87307_write, NULL, NULL, &pc87307_global);
}

int metapc_chipset_start(const char *name) {
        if (strcmp(name, "pc87307"))
                return 1; /*not ours: MetaPC runs it on its C code*/
        pc87307_start(0x2e);
        return 0;
}
