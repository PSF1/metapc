/*
  fdc37c665.c - SMSC FDC37C665 Super I/O, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/floppy/fdc37c665.c, the Super I/O of the Intel Premiere/PCI: it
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

  There are 16 registers (3F0h takes bits 3-0). All but 0Dh and 0Eh keep what
  is written; these also do something:

    01h  bits 1-0: address of the parallel port, 0 none, 1 3BCh, 2 378h,
         3 278h; bits 6-5: addresses of COM3 and COM4, 0 338h and 238h,
         1 3E8h and 2E8h, 2 3E8h and 2E0h, 3 220h and 228h
    02h  serial port 1, IRQ 4: bit 2: on; bits 1-0: its address, 0 3F8h,
         1 2F8h, 2 that of COM3, 3 that of COM4. Serial port 2, IRQ 3: bit 6:
         on; bits 5-4: its address, the same
    03h  bit 1: the floppy controller's enhanced mode
    05h  bits 4-3: the floppy controller's DENSEL output; bit 5: drives A:
         and B: the other way round
    0Dh  the chip's ID, 65h; read only
    0Eh  its revision, 02h, the FDC37C665GT's; read only

  Not there: turning the floppy controller or IDE off (00h), and the serial
  ports' and the parallel port's modes.
*/
#include "ibm.h"
#include "fdc.h"
#include "fdd.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

static uint8_t fdc37c665_lock[2];
static int fdc37c665_curreg;
static uint8_t fdc37c665_regs[16];

static void write_lock(uint8_t val) {
        if (val == 0x55 && fdc37c665_lock[1] == 0x55)
                fdc_3f1_enable(0);
        if (fdc37c665_lock[0] == 0x55 && fdc37c665_lock[1] == 0x55 && val != 0x55)
                fdc_3f1_enable(1);

        fdc37c665_lock[0] = fdc37c665_lock[1];
        fdc37c665_lock[1] = val;
}

static void fdc37c665_write(uint16_t port, uint8_t val, void *priv) {
        if (fdc37c665_lock[0] == 0x55 && fdc37c665_lock[1] == 0x55) {
                if (port == 0x3f0) {
                        if (val == 0xaa)
                                write_lock(val);
                        else
                                fdc37c665_curreg = val & 0xf;
                } else {
                        uint16_t com3_addr = 0, com4_addr = 0;
                        if (fdc37c665_curreg != 0xd && fdc37c665_curreg != 0xe) /*the ID and the revision: read only*/
                                fdc37c665_regs[fdc37c665_curreg] = val;

                        switch (fdc37c665_regs[1] & 0x60) {
                        case 0x00:
                                com3_addr = 0x338;
                                com4_addr = 0x238;
                                break;
                        case 0x20:
                                com3_addr = 0x3e8;
                                com4_addr = 0x2e8;
                                break;
                        case 0x40:
                                com3_addr = 0x3e8;
                                com4_addr = 0x2e0;
                                break;
                        case 0x60:
                                com3_addr = 0x220;
                                com4_addr = 0x228;
                                break;
                        }

                        if (!(fdc37c665_regs[2] & 4))
                                serial1_remove();
                        else
                                switch (fdc37c665_regs[2] & 3) {
                                case 0:
                                        serial1_set(0x3f8, 4);
                                        break;
                                case 1:
                                        serial1_set(0x2f8, 4);
                                        break;
                                case 2:
                                        serial1_set(com3_addr, 4);
                                        break;
                                case 3:
                                        serial1_set(com4_addr, 4);
                                        break;
                                }

                        if (!(fdc37c665_regs[2] & 0x40))
                                serial2_remove();
                        else
                                switch (fdc37c665_regs[2] & 0x30) {
                                case 0x00:
                                        serial2_set(0x3f8, 3);
                                        break;
                                case 0x10:
                                        serial2_set(0x2f8, 3);
                                        break;
                                case 0x20:
                                        serial2_set(com3_addr, 3);
                                        break;
                                case 0x30:
                                        serial2_set(com4_addr, 3);
                                        break;
                                }

                        lpt1_remove();
                        lpt2_remove();
                        switch (fdc37c665_regs[1] & 3) {
                        case 1:
                                lpt1_init(0x3bc);
                                break;
                        case 2:
                                lpt1_init(0x378);
                                break;
                        case 3:
                                lpt1_init(0x278);
                                break;
                        }

                        fdc_update_enh_mode((fdc37c665_regs[3] & 2) ? 1 : 0);

                        fdc_update_densel_force((fdc37c665_regs[5] & 0x18) >> 3);
                        fdd_swap = ((fdc37c665_regs[5] & 0x20) >> 5);
                }
        } else {
                if (port == 0x3f0)
                        write_lock(val);
        }
}

static uint8_t fdc37c665_read(uint16_t port, void *priv) {
        if (fdc37c665_lock[0] == 0x55 && fdc37c665_lock[1] == 0x55) {
                if (port == 0x3f1)
                        return fdc37c665_regs[fdc37c665_curreg];
        }
        return 0xff;
}

/*fdc37c665_init() of the C code.*/
static void fdc37c665_start(void) {
        io_sethandler(0x03f0, 0x0002, fdc37c665_read, NULL, NULL, fdc37c665_write, NULL, NULL, NULL);

        fdc_update_is_nsc(0);

        fdc37c665_lock[0] = fdc37c665_lock[1] = 0;
        fdc37c665_regs[0x0] = 0x3b;
        fdc37c665_regs[0x1] = 0x9f;
        fdc37c665_regs[0x2] = 0xdc;
        fdc37c665_regs[0x3] = 0x78;
        fdc37c665_regs[0x4] = 0x00;
        fdc37c665_regs[0x5] = 0x00;
        fdc37c665_regs[0x6] = 0xff;
        fdc37c665_regs[0x7] = 0x00;
        fdc37c665_regs[0x8] = 0x00;
        fdc37c665_regs[0x9] = 0x00;
        fdc37c665_regs[0xa] = 0x00;
        fdc37c665_regs[0xb] = 0x00;
        fdc37c665_regs[0xc] = 0x00;
        fdc37c665_regs[0xd] = 0x65;
        fdc37c665_regs[0xe] = 0x02; /*the FDC37C665GT's*/
        fdc37c665_regs[0xf] = 0x00;

        fdc_update_densel_polarity(1);
        fdc_update_densel_force(0);
        fdd_swap = 0;
}

int metapc_chipset_start(const char *name) {
        if (strcmp(name, "fdc37c665"))
                return 1; /*not ours: MetaPC runs it on its C code*/
        fdc37c665_start();
        return 0;
}
