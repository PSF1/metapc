/*
  acer386sx.c - the chipset of the Acer 386SX25/N, a C chipset plugin for
  MetaPC (see README.md).

  A copy of src/models/acer386sx.c: it behaves the same, access for access
  (tests/chipset checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  The registers

  Port 22h takes a register's number and port 23h reads and writes it; port
  22h reads the number back. All 256 keep what is written to them, except
  that FFh written to register FFh closes them: 22h and 23h then read FFh,
  and 23h takes nothing until 14h and 09h are written to it, one after the
  other. With a Cyrix CPU, 20h and C0h-FFh read FFh: they are the CPU's.
  Those that do something:
    0Ah  bits 5-4: the shadow RAM of E0000h-EFFFFh: bit 4 reads come from the
         RAM, bit 5 writes go to it (clear: the ROM)
    0Bh  the same for F0000h-FFFFFh

  Two ports of the board, which read back what was written:
    37Fh  bit 2 turns the video chip on the board off
    3F3h  the serial and parallel ports: bits 1-0 where the parallel port is
          (0 378h, 1 3BCh, 2 278h, 3 off), bit 2 set turns serial port 1
          (3F8h, IRQ 4) off, bit 3 serial port 2 (2F8h, IRQ 3)
*/
#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "lpt.h"
#include "mem.h"
#include "serial.h"

#include "acer386sx.h"

static int acer_index;
static uint8_t acer_regs[256];
static uint8_t acer_last_write;
static int acer_locked;
static uint8_t acer_37f, acer_3f3;

/*Bits 5-4 of register 0Ah or 0Bh: where the 64 KB from base are read from and
  written to.*/
static void acer_shadow(uint32_t base, uint8_t val) {
        mem_set_mem_state(base, 0x10000,
                          ((val & 0x10) ? MEM_READ_INTERNAL : MEM_READ_EXTERNAL) |
                                  ((val & 0x20) ? MEM_WRITE_INTERNAL : MEM_WRITE_EXTERNAL));
}

static void acer_write(uint16_t addr, uint8_t val, void *priv) {
        if (!(addr & 1)) {
                acer_index = val;
                return;
        }
        if (acer_locked) {
                if (acer_last_write == 0x14 && val == 0x09)
                        acer_locked = 0;
                acer_last_write = val;
                return;
        }
        if (acer_index == 0xff && val == 0xff) {
                acer_locked = 1;
                return;
        }
        pclog("Write ACER reg %02x %02x\n", acer_index, val);
        acer_regs[acer_index] = val;
        if (acer_index == 0x0a)
                acer_shadow(0xe0000, val);
        else if (acer_index == 0x0b)
                acer_shadow(0xf0000, val);
}

static uint8_t acer_read(uint16_t addr, void *priv) {
        if (acer_locked)
                return 0xff;
        if (!(addr & 1))
                return acer_index;
        if ((acer_index >= 0xc0 || acer_index == 0x20) && cpu_iscyrix)
                return 0xff; /*Don't conflict with Cyrix config registers*/
        return acer_regs[acer_index];
}

static void acer_io_write(uint16_t addr, uint8_t val, void *priv) {
        static const uint16_t lpt_addr[4] = {0x378, 0x3bc, 0x278, 0};

        if (addr == 0x37f) {
                acer_37f = val;
                acer386sx_video_enable(!(val & 4));
                return;
        }
        acer_3f3 = val;
        serial1_remove();
        serial2_remove();
        lpt1_remove();
        lpt2_remove();
        if (lpt_addr[val & 3])
                lpt1_init(lpt_addr[val & 3]);
        if (!(val & 0x04))
                serial1_set(0x3f8, 4);
        if (!(val & 0x08))
                serial2_set(0x2f8, 3);
}

static uint8_t acer_io_read(uint16_t addr, void *priv) { return addr == 0x37f ? acer_37f : acer_3f3; }

/*acer386sx_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        io_sethandler(0x0022, 0x0002, acer_read, NULL, NULL, acer_write, NULL, NULL, NULL);
        io_sethandler(0x037f, 0x0001, acer_io_read, NULL, NULL, acer_io_write, NULL, NULL, NULL);
        io_sethandler(0x03f3, 0x0001, acer_io_read, NULL, NULL, acer_io_write, NULL, NULL, NULL);

        acer_index = 0;
        memset(acer_regs, 0, sizeof(acer_regs));
        acer_last_write = 0;
        acer_locked = 0;
        acer_37f = acer_3f3 = 0;
        return 0;
}
