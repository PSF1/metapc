/*
  w83977tf.c - Winbond W83977TF Super I/O, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/w83977tf.c, the Super I/O of the Gigabyte GA-686BX: it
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

  The registers are closed (3F0h and 3F1h read FFh) until 87h is written
  twice in a row to port 3F0h. Then 3F0h takes the number of a register and
  reads it back, and 3F1h reads or writes that register; AAh written to 3F0h
  closes them again. The floppy controller has a register at 3F1h too, which
  is off while they are open.

    07h  the logical device chosen (bits 3-0)
    20h, 21h  the chip's ID, 97h, and revision, 73h (read only)

  and, one of each for every logical device:

    30h  bit 0: the device is on
    60h, 61h  its address, high and low byte
    70h  its IRQ
    74h  its DMA channel

  The logical devices are 0 floppy controller, 1 parallel port, 2 serial
  port 1, 3 serial port 2, 5 keyboard controller, 7 to 9 general purpose
  ports and 10 ACPI. Devices 0 to 10 keep what is written to their registers,
  but only 0 to 3 do something: a write to any register but 07h with one of
  them chosen sets it again. The floppy controller is always at its usual
  address, and its IRQ and DMA channel, the parallel port's IRQ and every DMA
  channel are only kept.

  Devices 11 to 15 can be chosen but are not there: their registers read FFh
  and take nothing, and so does any register not named above. All devices
  start off, with every register 0.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

typedef struct winbond_t {
        int cur_reg;
        int cur_device;
        int index;

        uint8_t unlock_key;
        uint8_t key[2];
        int enable_regs;

        struct {
                int enable;
                uint16_t addr;
                int irq;
                int dma;
        } dev[11];
} winbond_t;

static winbond_t winbond_global;

#define DEV_FDC 0x0
#define DEV_LPT 0x1
#define DEV_COM1 0x2
#define DEV_COM2 0x3
#define DEV_KBC 0x5
#define DEV_GPIO 0x7
#define DEV_GPIO_II 0x8
#define DEV_GPIO_III 0x9
#define DEV_ACPI 0xa

#define REG_DEVICE 0x07
#define REG_DEVICE_ID 0x20
#define REG_DEVICE_REV 0x21
#define REG_ENABLE 0x30
#define REG_ADDRHI 0x60
#define REG_ADDRLO 0x61
#define REG_IRQ 0x70
#define REG_DMA 0x74

static void winbond_write_reg(winbond_t *winbond, int index, uint8_t val) {
        if (index == REG_DEVICE)
                winbond->cur_device = val & 0xf;
        else {
                switch (index) {
                case REG_ENABLE:
                        if (winbond->cur_device <= DEV_ACPI)
                                winbond->dev[winbond->cur_device].enable = val;
                        break;
                case REG_ADDRLO:
                        if (winbond->cur_device <= DEV_ACPI)
                                winbond->dev[winbond->cur_device].addr = (winbond->dev[winbond->cur_device].addr & 0xff00) | val;
                        break;
                case REG_ADDRHI:
                        if (winbond->cur_device <= DEV_ACPI)
                                winbond->dev[winbond->cur_device].addr =
                                        (winbond->dev[winbond->cur_device].addr & 0x00ff) | (val << 8);
                        break;
                case REG_IRQ:
                        if (winbond->cur_device <= DEV_ACPI)
                                winbond->dev[winbond->cur_device].irq = val;
                        break;
                case REG_DMA:
                        if (winbond->cur_device <= DEV_ACPI)
                                winbond->dev[winbond->cur_device].dma = val;
                        break;
                }

                switch (winbond->cur_device) {
                case DEV_FDC:
                        fdc_remove();
                        if (winbond->dev[DEV_FDC].enable & 1)
                                fdc_add();
                        break;
                case DEV_COM1:
                        serial1_remove();
                        if (winbond->dev[DEV_COM1].enable & 1)
                                serial1_set(winbond->dev[DEV_COM1].addr, winbond->dev[DEV_COM1].irq);
                        break;
                case DEV_COM2:
                        serial2_remove();
                        if (winbond->dev[DEV_COM2].enable & 1)
                                serial2_set(winbond->dev[DEV_COM2].addr, winbond->dev[DEV_COM2].irq);
                        break;
                case DEV_LPT:
                        lpt1_remove();
                        lpt2_remove();
                        if (winbond->dev[DEV_LPT].enable & 1)
                                lpt1_init(winbond->dev[DEV_LPT].addr);
                        break;
                }
        }
}

static uint8_t winbond_read_reg(winbond_t *winbond, int index) {
        /*Logical devices 11 to 15 can be chosen, but are not there.*/
        if (index >= REG_ENABLE && winbond->cur_device > DEV_ACPI)
                return 0xff;

        switch (index) {
        case REG_DEVICE:
                return winbond->cur_device;
        case REG_DEVICE_ID:
                return 0x97;
        case REG_DEVICE_REV:
                return 0x73;
        case REG_ENABLE:
                return winbond->dev[winbond->cur_device].enable;
        case REG_ADDRLO:
                return winbond->dev[winbond->cur_device].addr & 0xff;
        case REG_ADDRHI:
                return winbond->dev[winbond->cur_device].addr >> 8;
        case REG_IRQ:
                return winbond->dev[winbond->cur_device].irq;
        case REG_DMA:
                return winbond->dev[winbond->cur_device].dma;
        }

        return 0xff;
}

static void winbond_write_3fx(uint16_t port, uint8_t val, void *p) {
        winbond_t *winbond = (winbond_t *)p;

        switch (port) {
        case 0x3f0: /*Enable/index register*/
                if (val == 0xaa) {
                        fdc_3f1_enable(1);
                        winbond->enable_regs = 0;
                } else if (!winbond->enable_regs) {
                        winbond->key[1] = winbond->key[0];
                        winbond->key[0] = val;
                        winbond->enable_regs = (winbond->key[0] == winbond->unlock_key && winbond->key[1] == winbond->unlock_key);
                        /*The FDC conflicts with the 3fx config registers, so disable
                          it when enabling config registers*/
                        if (winbond->enable_regs)
                                fdc_3f1_enable(0);
                } else
                        winbond->index = val;
                break;
        case 0x3f1: /*Data*/
                if (winbond->enable_regs)
                        winbond_write_reg(winbond, winbond->index, val);
                break;
        }
}

static uint8_t winbond_read_3fx(uint16_t port, void *p) {
        winbond_t *winbond = (winbond_t *)p;
        uint8_t ret = 0xff;

        switch (port) {
        case 0x3f0: /*Index*/
                if (winbond->enable_regs)
                        ret = winbond->index;
                break;

        case 0x3f1: /*Data*/
                if (winbond->enable_regs)
                        ret = winbond_read_reg(winbond, winbond->index);
                break;
        }

        return ret;
}

/*w83977tf_init() of the C code.*/
static void w83977tf_start(uint16_t base, uint8_t key) {
        memset(&winbond_global, 0, sizeof(winbond_t));

        winbond_global.unlock_key = key;
        io_sethandler(base, 0x0002, winbond_read_3fx, NULL, NULL, winbond_write_3fx, NULL, NULL, &winbond_global);
}

int metapc_chipset_start(const char *name) {
        if (strcmp(name, "w83977tf"))
                return 1; /*not ours: MetaPC runs it on its C code*/
        w83977tf_start(0x3f0, 0x87);
        return 0;
}
