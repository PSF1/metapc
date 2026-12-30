/*
  w83877.c - Winbond W83877F and W83877TF Super I/O, a C chipset plugin for
  MetaPC (see README.md).

  A copy of src/models/w83877tf.c, the Super I/O of the ASUS P/I-P55T2P4 and
  P/I-P55TVP4 (W83877F) and one of the two of the FIC VA-503+ (W83877TF): it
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

  The configuration ports are in one of two places, and the registers behind
  them stay closed (every port reads FFh) until a key is written:

    3F0h, 3F1h  The key written twice in a row to 3F0h opens the registers.
                Then 3F0h takes the number of a register and reads it back,
                and 3F1h reads or writes that register. AAh written to 3F0h
                closes them. The floppy controller has a register at 3F1h
                too, which is off while they are open.
    250h-252h   The key written to 250h opens the registers, any other value
                closes them. 251h takes the number of a register and reads it
                back, 252h reads or writes that register.

  The key is 87h or 86h at 3F0h, and 89h or 88h at 250h: the first of each
  when bit 5 of register 0Ch is set. The boards of the W83877F start at 3F0h
  with 87h, the VA-503+ at 250h with 89h.

  The registers that do something; the others only keep what is written:

    09h  reads the chip's ID: 0Ah the W83877F, 0Ch the W83877TF
    0Ch  bit 5: which key, see above
    16h  bit 0: the configuration ports are at 3F0h (1) or 250h (0). Bit 2
         going from 1 to 0 clears registers 20h and 23h-29h. The value 02h,
         which the VA-503+'s BIOS writes, changes nothing
    20h  40h or more: the floppy controller is on, always at its usual
         address
    23h  address of the parallel port, bits 9-2
    24h, 25h  addresses of serial ports 1 and 2, bits 9-3 in bits 7-1
    28h  IRQs of serial port 1 (bits 7-4) and 2 (bits 3-0)

  A port whose address register is below 40h is off, as they all are when the
  machine starts. Every write to a register sets all the devices again.

  Not there: the parallel port's IRQ and its EPP and ECP modes, the floppy
  controller's IRQ and DMA channel, power down, and the IDE and game port
  decodes.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

enum { CHIP_W83877F, CHIP_W83877TF };

typedef struct w83877tf_t {
        int enable_regs;
        uint8_t key[2];
        uint8_t unlock_key;
        int index;
        uint8_t regs[256];
        int chip;
} w83877tf_t;

static w83877tf_t w83877tf_global;

static void w83877tf_write_25x(uint16_t port, uint8_t val, void *p);
static uint8_t w83877tf_read_25x(uint16_t port, void *p);
static void w83877tf_write_3fx(uint16_t port, uint8_t val, void *p);
static uint8_t w83877tf_read_3fx(uint16_t port, void *p);

static void w83877tf_write_reg(w83877tf_t *w83877tf, int index, uint8_t val) {
        switch (index) {
        case 0x0c:
                if (w83877tf->regs[0x16] & 1)
                        w83877tf->unlock_key = (val & (1 << 5)) ? 0x87 : 0x86;
                else
                        w83877tf->unlock_key = (val & (1 << 5)) ? 0x89 : 0x88;
                break;

        case 0x16:
                if (val == 2) /*Written by VA-503+ BIOS. Apparently should not change IO mapping*/
                        return;

                io_removehandler(0x0250, 0x0003, w83877tf_read_25x, NULL, NULL, w83877tf_write_25x, NULL, NULL, &w83877tf_global);
                io_removehandler(0x03f0, 0x0002, w83877tf_read_3fx, NULL, NULL, w83877tf_write_3fx, NULL, NULL, &w83877tf_global);
                if (val & 0x01) {
                        io_sethandler(0x03f0, 0x0002, w83877tf_read_3fx, NULL, NULL, w83877tf_write_3fx, NULL, NULL,
                                      &w83877tf_global);
                        w83877tf->unlock_key = (w83877tf->regs[0xc] & (1 << 5)) ? 0x87 : 0x86;
                } else {
                        io_sethandler(0x0250, 0x0003, w83877tf_read_25x, NULL, NULL, w83877tf_write_25x, NULL, NULL,
                                      &w83877tf_global);
                        w83877tf->unlock_key = (w83877tf->regs[0xc] & (1 << 5)) ? 0x89 : 0x88;
                }

                if ((w83877tf->regs[0x16] & 4) && !(val & 4)) {
                        w83877tf->regs[0x20] = 0;
                        w83877tf->regs[0x23] = 0;
                        w83877tf->regs[0x24] = 0;
                        w83877tf->regs[0x25] = 0;
                        w83877tf->regs[0x26] = 0;
                        w83877tf->regs[0x27] = 0;
                        w83877tf->regs[0x28] = 0;
                        w83877tf->regs[0x29] = 0;
                }
                break;
        }

        w83877tf->regs[index] = val;

        fdc_remove();
        if (w83877tf->regs[0x20] >= 0x40)
                fdc_add();

        lpt1_remove();
        lpt2_remove();
        if (w83877tf->regs[0x23] >= 0x40)
                lpt1_init(w83877tf->regs[0x23] << 2);

        serial1_remove();
        if (w83877tf->regs[0x24] >= 0x40)
                serial1_set((w83877tf->regs[0x24] & ~1) << 2, w83877tf->regs[0x28] >> 4);

        serial2_remove();
        if (w83877tf->regs[0x25] >= 0x40)
                serial2_set((w83877tf->regs[0x25] & ~1) << 2, w83877tf->regs[0x28] & 0xf);
}

static uint8_t w83877tf_read_reg(w83877tf_t *w83877tf, int index) {
        switch (w83877tf->index) {
        case 0x09:
                switch (w83877tf->chip) {
                case CHIP_W83877F:
                        return 0x0a; /*W83877F ID*/
                case CHIP_W83877TF:
                        return 0x0c; /*W83877TF ID*/
                }
                break;
        }
        return w83877tf->regs[index];
}

static void w83877tf_write_25x(uint16_t port, uint8_t val, void *p) {
        w83877tf_t *w83877tf = (w83877tf_t *)p;

        switch (port) {
        case 0x250: /*Enable register*/
                w83877tf->enable_regs = (val == w83877tf->unlock_key) ? 1 : 0;
                break;
        case 0x251: /*Index*/
                if (w83877tf->enable_regs)
                        w83877tf->index = val;
                break;
        case 0x252: /*Data*/
                if (w83877tf->enable_regs)
                        w83877tf_write_reg(w83877tf, w83877tf->index, val);
                break;
        }
}

static uint8_t w83877tf_read_25x(uint16_t port, void *p) {
        w83877tf_t *w83877tf = (w83877tf_t *)p;

        switch (port) {
        case 0x251: /*Index*/
                if (w83877tf->enable_regs)
                        return w83877tf->index;
                break;

        case 0x252: /*Data*/
                if (w83877tf->enable_regs)
                        return w83877tf_read_reg(w83877tf, w83877tf->index);
                break;
        }

        return 0xff;
}

static void w83877tf_write_3fx(uint16_t port, uint8_t val, void *p) {
        w83877tf_t *w83877tf = (w83877tf_t *)p;

        switch (port) {
        case 0x3f0: /*Enable/index register*/
                if (val == 0xaa) {
                        fdc_3f1_enable(1);
                        w83877tf->enable_regs = 0;
                } else if (!w83877tf->enable_regs) {
                        w83877tf->key[1] = w83877tf->key[0];
                        w83877tf->key[0] = val;
                        w83877tf->enable_regs =
                                (w83877tf->key[0] == w83877tf->unlock_key && w83877tf->key[1] == w83877tf->unlock_key);
                        /*The FDC conflicts with the 3fx config registers, so disable
                          it when enabling config registers*/
                        if (w83877tf->enable_regs)
                                fdc_3f1_enable(0);
                } else
                        w83877tf->index = val;
                break;
        case 0x3f1: /*Data*/
                if (w83877tf->enable_regs)
                        w83877tf_write_reg(w83877tf, w83877tf->index, val);
                break;
        }
}

static uint8_t w83877tf_read_3fx(uint16_t port, void *p) {
        w83877tf_t *w83877tf = (w83877tf_t *)p;
        uint8_t ret = 0xff;

        switch (port) {
        case 0x3f0: /*Index*/
                if (w83877tf->enable_regs)
                        ret = w83877tf->index;
                break;

        case 0x3f1: /*Data*/
                if (w83877tf->enable_regs)
                        ret = w83877tf_read_reg(w83877tf, w83877tf->index);
                break;
        }

        return ret;
}

/*w83877_common_init() of the C code.*/
static void w83877_start(int chip, uint16_t base, uint8_t key) {
        memset(&w83877tf_global, 0, sizeof(w83877tf_t));

        if (base == 0x250)
                io_sethandler(0x0250, 0x0003, w83877tf_read_25x, NULL, NULL, w83877tf_write_25x, NULL, NULL, &w83877tf_global);
        else
                io_sethandler(0x03f0, 0x0002, w83877tf_read_3fx, NULL, NULL, w83877tf_write_3fx, NULL, NULL, &w83877tf_global);

        /*Defaults*/
        w83877tf_global.regs[0x03] = 0x30;
        w83877tf_global.regs[0x09] = 0x0c;
        w83877tf_global.regs[0x0b] = 0x0c;
        if (key == 0x88 || key == 0x86)
                w83877tf_global.regs[0x0c] = 0x08;
        else
                w83877tf_global.regs[0x0c] = 0x28;
        w83877tf_global.regs[0x0d] = 0xa3;
        if (base == 0x250)
                w83877tf_global.regs[0x16] = 0x04;
        else
                w83877tf_global.regs[0x16] = 0x05;
        w83877tf_global.regs[0x20] = 0;
        w83877tf_global.regs[0x23] = 0;
        w83877tf_global.regs[0x24] = 0;
        w83877tf_global.regs[0x25] = 0;
        w83877tf_global.regs[0x26] = 0;
        w83877tf_global.regs[0x27] = 0;
        w83877tf_global.regs[0x28] = 0;
        w83877tf_global.regs[0x29] = 0;

        fdc_remove();
        lpt1_remove();
        lpt2_remove();
        serial1_remove();
        serial2_remove();

        w83877tf_global.chip = chip;
        w83877tf_global.unlock_key = key;
}

int metapc_chipset_start(const char *name) {
        /*the ports and keys of the boards with each chip (model.c)*/
        if (!strcmp(name, "w83877f"))
                w83877_start(CHIP_W83877F, 0x3f0, 0x87);
        else if (!strcmp(name, "w83877tf"))
                w83877_start(CHIP_W83877TF, 0x250, 0x89);
        else
                return 1; /*not one of ours: MetaPC runs it on its C code*/
        return 0;
}
