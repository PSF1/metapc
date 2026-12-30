/*
  i430lx.c - Intel 430LX (Mercury) chipset, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/models/i430lx.c, the 82434LX PCI, cache and memory
  controller (PCMC) of the Intel Premiere/PCI and Packard Bell PB520R
  machines: it behaves the same, register for register (tests/chipset checks
  the two against each other). The 82378 (SIO) next to it on these boards
  stays in MetaPC's C code (src/models/sio.c).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is PCI device 0 (card 0), function 0: 256 bytes of
  configuration space, read back as written except for these (other
  functions read FFh and take nothing):

    00h-03h  8086h, 04A3h (Intel 82434LX); not writable
    04h      command: only bits 1 (memory) and 6 (parity errors) are kept;
             bit 2 (bus master) is always set
    05h      only bit 0 (SERR#) is kept
    06h      always 0;  07h always 02h (status)
    08h-0Bh  revision 3, class 06h (bridge); not writable, nor 0Ch, 0Eh
    10h-4Eh  not writable
    50h      80h at start;  52h 40h: 256 KB of cache
    57h      31h;  60h-64h (DRAM rows) 02h at start
    72h      SMRAM, below

  The PAM registers say where reads and writes of the memory below 1 MB go,
  four bits per area: bit 0 (of the four) reads come from the RAM, bit 1
  writes go to it; clear, they go to the PCI bus (the ROM). An area is set
  again only when its bits change:

    59h  bits 7-4: F0000h-FFFFFh
    5Ah-5Fh  bits 3-0 and 7-4: C0000h, C4000h, ... EC000h, 16 KB each

  SMRAM (72h): the SMRAM is always at A0000h-BFFFFh (bits 2-0 read 010b once
  the register is written). Bit 5 (D_OPEN) set: the CPU sees the RAM there
  (reads and writes), clear: the video memory, on a change of the bit. Bit 3
  (D_LCK) cannot be cleared once set, and with it set, D_OPEN is cleared.
  When the CPU enters System Management Mode, the RAM is put there, and the
  video memory back when it leaves.

  Port CF9h resets the PC when its bit 2 goes from 0 to 1: with bit 1 clear,
  the CPU alone; with it set, also the keyboard controller and the IDE
  drives, F0000h is read from the ROM again (0Fh written to 59h), and 72h is
  cleared, D_LCK too, for the BIOS to set System Management Mode up again. It
  reads back as written, and 00h when the machine starts.

  The other registers keep their values through such a reset. All are set as
  above when the machine starts.
*/
#include "ibm.h"
#include "ide.h"
#include "io.h"
#include "keyboard_at.h"
#include "mem.h"
#include "pci.h"
#include "x86.h"

static uint8_t card_i430lx[256];

static void i430lx_map(uint32_t addr, uint32_t size, int state) {
        switch (state & 3) {
        case 0:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 1:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 2:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                break;
        case 3:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                break;
        }
        flushmmucache_nopc();
}

/*The two 16 KB areas of a PAM register (5Ah-5Fh) from base.*/
static void i430lx_pam(int addr, uint8_t val, uint32_t base) {
        if ((card_i430lx[addr] ^ val) & 0x0f)
                i430lx_map(base, 0x04000, val & 0xf);
        if ((card_i430lx[addr] ^ val) & 0xf0)
                i430lx_map(base + 0x4000, 0x04000, val >> 4);
}

static void i430lx_write(int func, int addr, uint8_t val, void *priv) {
        if (func)
                return;

        if (addr >= 0x10 && addr < 0x4f)
                return;

        switch (addr) {
        case 0x00:
        case 0x01:
        case 0x02:
        case 0x03:
        case 0x08:
        case 0x09:
        case 0x0a:
        case 0x0b:
        case 0x0c:
        case 0x0e:
                return;

        case 0x04: /*Command register*/
                val &= 0x42;
                val |= 0x04;
                break;
        case 0x05:
                val &= 0x01;
                break;

        case 0x06: /*Status*/
                val = 0;
                break;
        case 0x07:
                val = 0x02;
                break;

        case 0x59: /*PAM0*/
                if ((card_i430lx[0x59] ^ val) & 0xf0) {
                        i430lx_map(0xf0000, 0x10000, val >> 4);
                }
                pclog("i430lx_write : PAM0 write %02X\n", val);
                break;
        case 0x5a: /*PAM1*/
                i430lx_pam(0x5a, val, 0xc0000);
                break;
        case 0x5b: /*PAM2*/
                i430lx_pam(0x5b, val, 0xc8000);
                break;
        case 0x5c: /*PAM3*/
                i430lx_pam(0x5c, val, 0xd0000);
                break;
        case 0x5d: /*PAM4*/
                i430lx_pam(0x5d, val, 0xd8000);
                break;
        case 0x5e: /*PAM5*/
                i430lx_pam(0x5e, val, 0xe0000);
                pclog("i430lx_write : PAM5 write %02X\n", val);
                break;
        case 0x5f: /*PAM6*/
                i430lx_pam(0x5f, val, 0xe8000);
                pclog("i430lx_write : PAM6 write %02X\n", val);
                break;

        case 0x72: /*SMRAM*/
                pclog("Write SMRAM %02x\n", val);
                val = (val & 0x38) | 2;            /*SMRAM always at A0000-BFFFF*/
                val |= (card_i430lx[0x72] & 0x08); /*D_LCK can not be cleared by software*/
                if (val & 0x08)                    /*D_LCK locks D_OPEN*/
                {
                        val &= ~0x20; /*D_OPEN is forced to 0*/
                }
                val |= (card_i430lx[0x72] & 0x08);
                if ((card_i430lx[0x72] ^ val) & 0x20) {
                        if (val & 0x20) /*SMRAM enabled*/
                        {
                                pclog("Enable SMRAM\n");
                                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                        } else {
                                pclog("Disable SMRAM\n");
                                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                        }
                }
                break;
        }

        card_i430lx[addr] = val;
}

static uint8_t i430lx_read(int func, int addr, void *priv) {
        if (func)
                return 0xff;

        return card_i430lx[addr];
}

/*Port CF9h, turbo and reset control.*/
static uint8_t trc;

static uint8_t i430lx_trc_read(uint16_t port, void *p) { return trc; }

static void i430lx_trc_write(uint16_t port, uint8_t val, void *p) {
        if ((val & 4) && !(trc & 4)) {
                if (val & 2) /*Hard reset*/
                {
                        i430lx_write(0, 0x59, 0xf,
                                     NULL);    /*Should reset all PCI devices, but just set PAM0 to point to ROM for now*/
                        card_i430lx[0x72] = 0; /*Also clear SMRAM register so BIOS will relocate SMBASE*/
                        keyboard_at_reset();   /*Reset keyboard controller to reset system flag*/
                        ide_reset_devices();
                        resetx86();
                } else
                        softresetx86();
        }

        trc = val;
}

static void i430lx_smram_enable(void) { mem_set_mem_state(0xa0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL); }
static void i430lx_smram_disable(void) { mem_set_mem_state(0xa0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL); }

/*i430lx_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        pci_add_specific(0, i430lx_read, i430lx_write, NULL);

        memset(card_i430lx, 0, 256);
        card_i430lx[0x00] = 0x86;
        card_i430lx[0x01] = 0x80; /*Intel*/
        card_i430lx[0x02] = 0xa3;
        card_i430lx[0x03] = 0x04; /*82434LX*/
        card_i430lx[0x04] = 0x06;
        card_i430lx[0x05] = 0x00;
        card_i430lx[0x06] = 0x00;
        card_i430lx[0x07] = 0x02;
        card_i430lx[0x08] = 0x03; /*A3 stepping*/
        card_i430lx[0x09] = 0x00;
        card_i430lx[0x0a] = 0x00;
        card_i430lx[0x0b] = 0x06;
        card_i430lx[0x50] = 0x80;
        card_i430lx[0x52] = 0x40; /*256kb PLB cache*/
        card_i430lx[0x57] = 0x31;
        card_i430lx[0x60] = card_i430lx[0x61] = card_i430lx[0x62] = card_i430lx[0x63] = card_i430lx[0x64] = 0x02;

        trc = 0;
        io_sethandler(0x0cf9, 0x0001, i430lx_trc_read, NULL, NULL, i430lx_trc_write, NULL, NULL, NULL);

        smram_enable = i430lx_smram_enable;
        smram_disable = i430lx_smram_disable;
        return 0;
}
