/*
  pc87306.c - National Semiconductor PC87306 Super I/O, a C chipset plugin
  for MetaPC (see README.md).

  A copy of src/models/pc87306.c, the Super I/O of the Intel Advanced/EV and
  Advanced/ZP, the Packard Bell PB570 and the Itautec Infoway Multimidia: it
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

  Port 2Eh takes the number of a configuration register (bits 4-0) and reads
  it back, except that the first read after the machine starts gives 88h.
  Port 2Fh reads or writes that register. All 32 hold what is written to
  them, but register 08h always reads 70h.

  The registers that do something (every write to 2Fh sets all the devices
  again):

    00h  what is on: bit 0 the parallel port, bit 1 serial port 1, bit 2
         serial port 2, bit 3 the floppy controller (at its usual address)
    01h  addresses. Bits 1-0: the parallel port; bits 3-2: serial port 1;
         bits 5-4: serial port 2; bits 7-6: what the serial ports' choices 2
         and 3 stand for
    0Fh  address of the two general purpose ports, bits 9-2
    1Bh  bit 4 set: bit 5 chooses the parallel port's address, and not
         register 01h

  A serial port's address, with its IRQ:

    choice  bits 7-6 = 0   1     2     3     IRQ
      0             3F8h  3F8h  3F8h  3F8h    4
      1             2F8h  2F8h  2F8h  2F8h    3
      2             3E8h  338h  2E8h  220h    4
      3             2E8h  238h  2E0h  228h    3

  The parallel port's address:

    1Bh bits 5-4   01h bits 1-0 = 0   1     2     3
      0 or 2                     378h  3BCh  278h  off
      1                          378h  378h  378h  378h
      3                          278h  278h  278h  278h

  The first general purpose port keeps what is written to it (0 at first);
  the second reads FFh and takes nothing. They start at 78h and 79h, where
  the boards read their switches (src/models/intel.c).

  Not there: the parallel port's IRQ and its EPP and ECP modes, power
  management, and the other features the registers would set.
*/
#include "ibm.h"
#include "fdc.h"
#include "io.h"
#include "lpt.h"
#include "serial.h"

typedef struct pc87306_t {
        int first_read;
        int cur_addr;

        uint8_t regs[32];

        uint8_t gpio_1, gpio_2;
} pc87306_t;

static pc87306_t pc87306_global;

#define REG_FER 0x00
#define REG_FAR 0x01
#define REG_GPBA 0x0f
#define REG_SCF0 0x12
#define REG_PNP0 0x1b

#define FER_LPT_ENA (1 << 0)
#define FER_COM1_ENA (1 << 1)
#define FER_COM2_ENA (1 << 2)
#define FER_FDC_ENA (1 << 3)

static uint16_t get_com_addr(pc87306_t *pc87306, int reg) {
        switch (reg) {
        case 0:
                return 0x3f8;
        case 1:
                return 0x2f8;
        case 2:
                switch (pc87306->regs[REG_FAR] >> 6) {
                case 0:
                        return 0x3e8;
                case 1:
                        return 0x338;
                case 2:
                        return 0x2e8;
                case 3:
                        return 0x220;
                }
                break;
        case 3:
                switch (pc87306->regs[REG_FAR] >> 6) {
                case 0:
                        return 0x2e8;
                case 1:
                        return 0x238;
                case 2:
                        return 0x2e0;
                case 3:
                        return 0x228;
                }
                break;
        }
        fatal("get_com_addr invalid\n");
        return 0xff;
}

static uint8_t pc87306_gpio_read(uint16_t port, void *p) {
        pc87306_t *pc87306 = (pc87306_t *)p;
        uint8_t temp;

        if (!(port & 1))
                temp = pc87306->gpio_1;
        else
                temp = pc87306->gpio_2;

        return temp;
}

static void pc87306_gpio_write(uint16_t port, uint8_t val, void *p) {
        pc87306_t *pc87306 = (pc87306_t *)p;

        if (!(port & 1))
                pc87306->gpio_1 = val;
}

static uint8_t pc87306_read(uint16_t port, void *p) {
        pc87306_t *pc87306 = (pc87306_t *)p;

        if (!(port & 1)) {
                if (pc87306->first_read) {
                        pc87306->first_read = 0;
                        return 0x88; /*ID*/
                }
                return pc87306->cur_addr;
        } else {
                pc87306->regs[8] = 0x70;
                return pc87306->regs[pc87306->cur_addr];
        }
}

static void pc87306_write(uint16_t port, uint8_t val, void *p) {
        pc87306_t *pc87306 = (pc87306_t *)p;

        if (!(port & 1))
                pc87306->cur_addr = val & 0x1f;
        else {
                uint16_t old_gpio_addr = pc87306_global.regs[REG_GPBA] << 2;

                pc87306->regs[pc87306->cur_addr] = val;

                fdc_remove();
                if (pc87306->regs[REG_FER] & FER_FDC_ENA)
                        fdc_add();
                serial1_remove();
                if (pc87306->regs[REG_FER] & FER_COM1_ENA) {
                        uint16_t addr = get_com_addr(pc87306, (pc87306->regs[REG_FAR] >> 2) & 3);

                        switch ((pc87306->regs[REG_FAR] >> 2) & 3) {
                        case 0:
                        case 2:
                                serial1_set(addr, 4);
                                break;
                        case 1:
                        case 3:
                                serial1_set(addr, 3);
                                break;
                        }
                }
                serial2_remove();
                if (pc87306->regs[REG_FER] & FER_COM2_ENA) {
                        uint16_t addr = get_com_addr(pc87306, (pc87306->regs[REG_FAR] >> 4) & 3);

                        switch ((pc87306->regs[REG_FAR] >> 4) & 3) {
                        case 0:
                        case 2:
                                serial2_set(addr, 4);
                                break;
                        case 1:
                        case 3:
                                serial2_set(addr, 3);
                                break;
                        }
                }
                lpt1_remove();
                lpt2_remove();
                if (pc87306->regs[REG_FER] & FER_LPT_ENA) {
                        int reg;

                        reg = pc87306->regs[REG_FAR] & 3;
                        reg |= (pc87306->regs[REG_PNP0] & 0x30) >> 2;

                        switch (reg) {
                        case 0x0:
                        case 0x8:
                        case 0x4:
                        case 0x5:
                        case 0x6:
                        case 0x7:
                                lpt1_init(0x378);
                                break;
                        case 0x1:
                        case 0x9:
                                lpt1_init(0x3bc);
                                break;
                        case 0x2:
                        case 0xa:
                        case 0xc:
                        case 0xd:
                        case 0xe:
                        case 0xf:
                                lpt1_init(0x278);
                                break;
                        }
                }
                io_removehandler(old_gpio_addr, 0x0002, pc87306_gpio_read, NULL, NULL, pc87306_gpio_write, NULL, NULL,
                                 &pc87306_global);
                io_sethandler(pc87306_global.regs[REG_GPBA] << 2, 0x0002, pc87306_gpio_read, NULL, NULL, pc87306_gpio_write, NULL,
                              NULL, &pc87306_global);
        }
}

/*pc87306_init() of the C code.*/
static void pc87306_start(uint16_t port) {
        memset(&pc87306_global, 0, sizeof(pc87306_t));

        pc87306_global.first_read = 1;
        io_sethandler(port, 0x0002, pc87306_read, NULL, NULL, pc87306_write, NULL, NULL, &pc87306_global);
        pc87306_global.regs[REG_FER] = 0;
        pc87306_global.regs[REG_FAR] = 0x10;
        pc87306_global.regs[REG_GPBA] = 0x78 >> 2;
        pc87306_global.regs[REG_SCF0] = 0x30;
        pc87306_global.gpio_2 =
                0xff; /*a mask only: the board's own handler at port 79h (intel.c) gives the value*/
        io_sethandler(0x0078, 0x0002, pc87306_gpio_read, NULL, NULL, pc87306_gpio_write, NULL, NULL, &pc87306_global);
}

int metapc_chipset_start(const char *name) {
        if (strcmp(name, "pc87306"))
                return 1; /*not ours: MetaPC runs it on its C code*/
        pc87306_start(0x2e);
        return 0;
}
