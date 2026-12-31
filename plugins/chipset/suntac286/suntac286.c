/*
  suntac286.c - Suntac ST62C00x chipset for the 286, a C chipset plugin for
  MetaPC (see README.md).

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).

  Sources, all of them on The Retro Web's page of the chipset
  (https://theretroweb.com/chipsets/652):
    "EMS registers and setup" (pages 14 to 17 of a board manual): the EMS
      registers, and the memory map each DIP switch setting gives
    the ST62C006 data sheet: two 82C37, two 82C59 and one 82C54, as in the
      IBM AT; no clock (RTC)
    the ST62BC001-B data sheet: clocks, wait states and bus control, with no
      registers

  ---------------------------------------------------------------------------

  What it does

  The DMA and interrupt controllers, the timer, the keyboard controller and
  the clock are the AT's, which MetaPC sets up without the chipset. What is
  left is where the RAM is. DIP switches 6, 7 and 8 set it: 6 and 7 for the
  DRAMs there are, 8 for the RAM past the first 640 KB:

    extended memory   it is at 100000h and up: 384 KB of 1 MB, 1408 KB of
                      2 MB, 3456 KB of 4 MB
    EMS               none of it is above 1 MB. It is reached through EMS
                      pages of 16 KB: 24, 88 or 216 of them

  The EMS registers are eight ports, at E8h or 98h (a jumper). They can only
  be written, but for R0:

    R0  write: bits 6-0 are bits 9-3 of the registers' port address, which
        can be moved so; bit 7 allows R0 to be read (9Dh and 93h are the
        manual's values for E8h and 98h)
        read: bit 7 set while a register is being transferred, bits 6-0 the
        port address
    R1  reserved
    R2  the size of the system memory, bits 19-14 of it (A0h is 640 KB)
    R3  where the EMS frame of 64 KB starts, bits 19-14 (C0h is C0000h)
    R4-R7  the page in banks 0 to 3 of the frame, counted in 16 KB from the
        start of the DRAM, so 28h is the first one past 640 KB. 0 lets the
        bank go

  The page after the last one of the DRAMs is page 0 again (the manual says
  so of page 40h with 1 MB).

  What the sources do not say, and what is done here

  - With the switches set for extended memory the EMS registers do not
    answer.
  - How long a register's transfer takes: the first read of R0 after a write
    says it is not done, the next one that it is. What was written works at
    once. Suntac's own EMS drivers (SEMS4.SYS and SEMS5.SYS 4.0) need to see
    both, or they say "EMS HARDWARE NOT FOUND".
  - R2 is kept, but no RAM below 640 KB goes away when it is set smaller.
  - The frame can not cover the BIOS (F0000h-FFFFFh): banks there are not
    mapped.
  - A machine can have amounts of RAM the switches have no setting for. It
    is then as with the next bigger DRAMs, with nothing in what is missing.
  - The memory's wait states are MetaPC's, those of the CPU chosen.
*/
#include <string.h>

#include "ibm.h"
#include "device.h"
#include "io.h"
#include "mem.h"
#include "mem_window.h"

#define PAGE_SIZE_EMS 0x4000u
#define BANKS 4
#define SYSTEM_RAM_END 0xa0000u
#define BIOS_START 0xf0000u
#define MB 0x100000u

typedef struct suntac_t {
        uint16_t port; /*of R0*/
        uint8_t regs[8];
        uint8_t pending; /*80h: a register was written and R0 not read since*/
        uint32_t offset[BANKS]; /*of the page in the RAM*/
        uint32_t shown[BANKS];  /*where the bank is, 0 if nowhere*/
        mem_mapping_t bank[BANKS];
} suntac_t;

static suntac_t dev;

/* ---- The banks ---- */

static int in_ram(uint32_t offset) { return offset < (uint32_t)mem_size * 1024; }

static uint8_t bank_readb(uint32_t addr, void *p) {
        uint32_t a = *(uint32_t *)p + (addr & (PAGE_SIZE_EMS - 1));

        return in_ram(a) ? ram[a] : 0xff;
}
static uint16_t bank_readw(uint32_t addr, void *p) {
        uint32_t a = *(uint32_t *)p + (addr & (PAGE_SIZE_EMS - 1));

        return in_ram(a) ? *(uint16_t *)&ram[a] : 0xffff;
}
static uint32_t bank_readl(uint32_t addr, void *p) {
        uint32_t a = *(uint32_t *)p + (addr & (PAGE_SIZE_EMS - 1));

        return in_ram(a) ? *(uint32_t *)&ram[a] : 0xffffffff;
}
/*Through the RAM's own handlers, so that the recompiler sees code change.*/
static void bank_writeb(uint32_t addr, uint8_t val, void *p) {
        uint32_t a = *(uint32_t *)p + (addr & (PAGE_SIZE_EMS - 1));

        if (in_ram(a))
                mem_write_ram(a, val, NULL);
}
static void bank_writew(uint32_t addr, uint16_t val, void *p) {
        uint32_t a = *(uint32_t *)p + (addr & (PAGE_SIZE_EMS - 1));

        if (in_ram(a))
                mem_write_ramw(a, val, NULL);
}
static void bank_writel(uint32_t addr, uint32_t val, void *p) {
        uint32_t a = *(uint32_t *)p + (addr & (PAGE_SIZE_EMS - 1));

        if (in_ram(a))
                mem_write_raml(a, val, NULL);
}

/*The pages the DRAMs are decoded as.*/
static int decoded_pages(void) { return mem_size <= 1024 ? 64 : (mem_size <= 2048 ? 128 : 256); }

/*Everything goes back to the bus first: when the frame moves, a bank can go
  where another one was.*/
static void banks_recalc(void) {
        int c;

        for (c = 0; c < BANKS; c++) {
                if (!dev.shown[c])
                        continue;
                mem_mapping_disable(&dev.bank[c]);
                if (dev.shown[c] >= SYSTEM_RAM_END)
                        mem_set_mem_state(dev.shown[c], PAGE_SIZE_EMS, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                dev.shown[c] = 0;
        }
        for (c = 0; c < BANKS; c++) {
                uint32_t base = ((uint32_t)(dev.regs[3] & 0xfc) << 12) + c * PAGE_SIZE_EMS;

                /*R3 not set yet, or a frame that does not fit*/
                if (!dev.regs[4 + c] || !(dev.regs[3] & 0xfc) || base >= BIOS_START)
                        continue;
                dev.offset[c] = (dev.regs[4 + c] & (decoded_pages() - 1)) * PAGE_SIZE_EMS;
                dev.shown[c] = base;
                mem_mapping_set_exec(&dev.bank[c], in_ram(dev.offset[c]) ? ram + dev.offset[c] : NULL);
                mem_mapping_set_addr(&dev.bank[c], base, PAGE_SIZE_EMS);
                mem_set_mem_state(base, PAGE_SIZE_EMS, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        }
        flushmmucache();
}

/* ---- The registers ---- */

static uint8_t ems_read(uint16_t port, void *priv) {
        uint8_t pending = dev.pending;

        if (port != dev.port || !(dev.regs[0] & 0x80))
                return 0xff;
        dev.pending = 0;
        return pending | (dev.port >> 3);
}

static void ems_write(uint16_t port, uint8_t val, void *priv) {
        int reg = port & 7;

        dev.regs[reg] = val;
        dev.pending = 0x80;
        if (reg == 0) {
                uint16_t at = (val & 0x7f) << 3;

                if (at != dev.port) {
                        io_removehandler(dev.port, 8, ems_read, NULL, NULL, ems_write, NULL, NULL, NULL);
                        dev.port = at;
                        io_sethandler(dev.port, 8, ems_read, NULL, NULL, ems_write, NULL, NULL, NULL);
                }
        } else if (reg >= 3)
                banks_recalc();
}

/*The machine starts, or is reset.*/
int metapc_chipset_start(const char *name) {
        int c;

        memset(&dev, 0, sizeof(dev));

        if (!device_get_config_int("ems")) {
                mem_remap_top_384k();
                return 0;
        }

        if (mem_size > 1024)
                mem_window(0, MB, (uint32_t)(mem_size - 1024) * 1024, 0, 0);
        for (c = 0; c < BANKS; c++) {
                mem_mapping_add(&dev.bank[c], 0xd0000 + c * PAGE_SIZE_EMS, PAGE_SIZE_EMS, bank_readb, bank_readw, bank_readl,
                                bank_writeb, bank_writew, bank_writel, ram, MEM_MAPPING_INTERNAL, &dev.offset[c]);
                mem_mapping_disable(&dev.bank[c]);
        }
        dev.port = device_get_config_int("ems_port");
        io_sethandler(dev.port, 8, ems_read, NULL, NULL, ems_write, NULL, NULL, NULL);
        return 0;
}
