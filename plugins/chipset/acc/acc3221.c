/*
  acc3221.c - ACC 3221 Super I/O (Packard Bell PB410A), part of the acc C
  chipset plugin for MetaPC (see acc.c and README.md).

  A copy of src/models/acc3221.c.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chip is programmed through two ports: F2h takes the number of a
  configuration register, F3h reads or writes that register. Its registers
  are BCh-FFh (the others read FFh; writes to them are kept but do
  nothing). A write to any of its registers sets the board's devices up
  again from all of them:

    BEh  bit 4: parallel port LPT1 off
    BFh  LPT1's address divided by 4 (the second parallel port is always
         taken out)
    DBh  bit 4: serial port COM1 off; bit 1: COM2 off
    DCh  bits 6-0: COM1's address divided by 4
    DDh  bits 6-0: COM2's address divided by 4
    DEh  bits 7-6: what drives IRQ 3 (1 COM1, 3 COM2); bits 5-4: what
         drives IRQ 4 (1 COM1, 3 COM2). A serial port with no IRQ stays out.
    FBh  bit 1: floppy controller off
    FEh  bit 1: primary IDE controller off

  As in the C code, every register goes back to 0 when the machine is reset;
  the devices stay as the machine set them until the BIOS writes a register.
  On the PB410A this chip shares ports F2h and F3h with the ACC 2168.
*/
#include "ibm.h"
#include "fdc.h"
#include "ide.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

static struct {
        int reg_idx;
        uint8_t regs[256];
} acc3221;

#define REG_BE_LPT1_DISABLE (1 << 4)

#define REG_DB_SERIAL1_DISABLE (1 << 4)
#define REG_DB_SERIAL2_DISABLE (1 << 1)

#define REG_DE_SIRQ3_SOURCE (3 << 6)
#define REG_DE_SIRQ3_SERIAL1 (1 << 6)
#define REG_DE_SIRQ3_SERIAL2 (3 << 6)

#define REG_DE_SIRQ4_SOURCE (3 << 4)
#define REG_DE_SIRQ4_SERIAL1 (1 << 4)
#define REG_DE_SIRQ4_SERIAL2 (3 << 4)

#define REG_FB_FDC_DISABLE (1 << 1)

#define REG_FE_IDE_DISABLE (1 << 1)

static void acc3221_write(uint16_t addr, uint8_t val, void *p) {
        if (!(addr & 1))
                acc3221.reg_idx = val;
        else {
                acc3221.regs[acc3221.reg_idx] = val;

                if (acc3221.reg_idx >= 0xbc) {
                        fdc_remove();
                        if (!(acc3221.regs[0xfb] & REG_FB_FDC_DISABLE))
                                fdc_add();

                        serial1_remove();
                        if (!(acc3221.regs[0xdb] & REG_DB_SERIAL1_DISABLE)) {
                                uint16_t addr = (acc3221.regs[0xdc] & 0x7f) << 2;

                                if ((acc3221.regs[0xde] & REG_DE_SIRQ3_SOURCE) == REG_DE_SIRQ3_SERIAL1)
                                        serial1_set(addr, 3);
                                else if ((acc3221.regs[0xde] & REG_DE_SIRQ4_SOURCE) == REG_DE_SIRQ4_SERIAL1)
                                        serial1_set(addr, 4);
                        }

                        serial2_remove();
                        if (!(acc3221.regs[0xdb] & REG_DB_SERIAL2_DISABLE)) {
                                uint16_t addr = (acc3221.regs[0xdd] & 0x7f) << 2;

                                if ((acc3221.regs[0xde] & REG_DE_SIRQ3_SOURCE) == REG_DE_SIRQ3_SERIAL2)
                                        serial2_set(addr, 3);
                                else if ((acc3221.regs[0xde] & REG_DE_SIRQ4_SOURCE) == REG_DE_SIRQ4_SERIAL2)
                                        serial2_set(addr, 4);
                        }

                        lpt1_remove();
                        lpt2_remove();
                        if (!(acc3221.regs[0xbe] & REG_BE_LPT1_DISABLE))
                                lpt1_init(acc3221.regs[0xbf] << 2);

                        ide_pri_disable();
                        if (!(acc3221.regs[0xfe] & REG_FE_IDE_DISABLE))
                                ide_pri_enable();
                }
        }
}

static uint8_t acc3221_read(uint16_t addr, void *p) {
        if (!(addr & 1))
                return acc3221.reg_idx;

        if (acc3221.reg_idx < 0xbc)
                return 0xff;

        return acc3221.regs[acc3221.reg_idx];
}

/*acc3221_init() of the C code.*/
void acc3221_start(void) {
        memset(&acc3221, 0, sizeof(acc3221));
        io_sethandler(0x00f2, 0x0002, acc3221_read, NULL, NULL, acc3221_write, NULL, NULL, NULL);
}
