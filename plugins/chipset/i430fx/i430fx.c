/*
  i430fx.c - Intel 430FX (Triton) chipset, a C chipset plugin for MetaPC
  (see README.md).

  A copy of src/models/i430fx.c, the 82437FX system controller (TSC) of the
  Intel Advanced/EV, Advanced/ZP, Packard Bell PB570 and Itautec Infoway
  Multimidia machines: it behaves the same, register for register
  (tests/chipset checks the two against each other). The PIIX next to it on these boards stays in MetaPC's
  C code (src/models/piix.c).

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

    00h-03h  8086h, 122Dh (Intel 82437FX); not writable
    04h      command: only bit 1 (memory) is kept; bit 2 (bus master) is
             always set
    05h, 06h always 0;  07h always 02h (status)
    08h-0Bh  revision 0, class 06h (bridge); not writable, nor 0Ch, 0Eh
    10h-4Eh  not writable
    52h      40h at start: 256 KB of pipelined burst cache
    57h      01h;  60h-64h (DRAM rows) 02h at start
    72h      SMRAM, below

  The PAM registers say where reads and writes of the memory below 1 MB go,
  four bits per area: bit 0 (of the four) reads come from the RAM, bit 1
  writes go to it; clear, they go to the PCI bus (the ROM). An area is set
  again only when its bits change:

    59h  bits 7-4: F0000h-FFFFFh
    5Ah-5Fh  bits 3-0 and 7-4: C0000h, C4000h, ... EC000h, 16 KB each

  SMRAM (72h): the SMRAM is always at A0000h-BFFFFh (bits 2-0 read 010b).
  Bit 6 (D_OPEN) set: the CPU sees the RAM there (reads and writes), clear:
  the video memory, on a change of the bit. Bit 4 (D_LCK) cannot be cleared
  once set; with it set, D_OPEN is cleared and bit 3 (G_SMRAME) keeps its
  value. When the CPU enters System Management Mode, the RAM is put there if
  G_SMRAME is set, and the video memory back when it leaves.

  A reset of the PCI bus (the PIIX's port CF9h) writes 0Fh to 59h, which
  should reset every PCI device but here only reads the ROM at F0000h
  again; the other registers keep their values. All are set as above when
  the machine starts.
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"
#include "pci.h"

static uint8_t card_i430fx[256];

static void i430fx_map(uint32_t addr, uint32_t size, int state) {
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
static void i430fx_pam(int addr, uint8_t val, uint32_t base) {
        if ((card_i430fx[addr] ^ val) & 0x0f)
                i430fx_map(base, 0x04000, val & 0xf);
        if ((card_i430fx[addr] ^ val) & 0xf0)
                i430fx_map(base + 0x4000, 0x04000, val >> 4);
}

static void i430fx_write(int func, int addr, uint8_t val, void *priv) {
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
                val &= 0x02;
                val |= 0x04;
                break;
        case 0x05:
                val = 0;
                break;

        case 0x06: /*Status*/
                val = 0;
                break;
        case 0x07:
                val = 0x02;
                break;

        case 0x59: /*PAM0*/
                if ((card_i430fx[0x59] ^ val) & 0xf0) {
                        i430fx_map(0xf0000, 0x10000, val >> 4);
                }
                pclog("i430fx_write : PAM0 write %02X\n", val);
                break;
        case 0x5a: /*PAM1*/
                i430fx_pam(0x5a, val, 0xc0000);
                break;
        case 0x5b: /*PAM2*/
                i430fx_pam(0x5b, val, 0xc8000);
                break;
        case 0x5c: /*PAM3*/
                i430fx_pam(0x5c, val, 0xd0000);
                break;
        case 0x5d: /*PAM4*/
                i430fx_pam(0x5d, val, 0xd8000);
                break;
        case 0x5e: /*PAM5*/
                i430fx_pam(0x5e, val, 0xe0000);
                pclog("i430fx_write : PAM5 write %02X\n", val);
                break;
        case 0x5f: /*PAM6*/
                i430fx_pam(0x5f, val, 0xe8000);
                pclog("i430fx_write : PAM6 write %02X\n", val);
                break;

        case 0x72: /*SMRAM*/
                pclog("Write SMRAM %02x\n", val);
                val = (val & 0x78) | 2;            /*SMRAM always at A0000-BFFFF*/
                val |= (card_i430fx[0x72] & 0x10); /*D_LCK can not be cleared by software*/
                if (val & 0x10)                    /*D_LCK locks D_OPEN and G_SMRAME*/
                {
                        val &= ~0x48; /*D_OPEN is forced to 0, G_SMRAME is read only*/
                        val |= (card_i430fx[0x72] & 0x08);
                }
                if ((card_i430fx[0x72] ^ val) & 0x40) {
                        if (val & 0x40) /*SMRAM enabled*/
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

        card_i430fx[addr] = val;
}

static uint8_t i430fx_read(int func, int addr, void *priv) {
        if (func)
                return 0xff;

        return card_i430fx[addr];
}

static void i430fx_smram_enable(void) {
        if (card_i430fx[0x72] & 8)
                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
}
static void i430fx_smram_disable(void) {
        if (card_i430fx[0x72] & 8)
                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
}

/*i430fx_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        pci_add_specific(0, i430fx_read, i430fx_write, NULL);

        memset(card_i430fx, 0, 256);
        card_i430fx[0x00] = 0x86;
        card_i430fx[0x01] = 0x80; /*Intel*/
        card_i430fx[0x02] = 0x2d;
        card_i430fx[0x03] = 0x12; /*SB82437FX-66*/
        card_i430fx[0x04] = 0x06;
        card_i430fx[0x05] = 0x00;
        card_i430fx[0x06] = 0x00;
        card_i430fx[0x07] = 0x82;
        card_i430fx[0x08] = 0x00; /*A0 stepping*/
        card_i430fx[0x09] = 0x00;
        card_i430fx[0x0a] = 0x00;
        card_i430fx[0x0b] = 0x06;
        card_i430fx[0x52] = 0x40; /*256kb PLB cache*/
        card_i430fx[0x57] = 0x01;
        card_i430fx[0x60] = card_i430fx[0x61] = card_i430fx[0x62] = card_i430fx[0x63] = card_i430fx[0x64] = 0x02;
        card_i430fx[0x72] = 0x02;

        smram_enable = i430fx_smram_enable;
        smram_disable = i430fx_smram_disable;
        return 0;
}

/*i430fx_reset() of the C code: the PIIX resets the PCI bus.*/
void metapc_chipset_reset(const char *name) {
        i430fx_write(0, 0x59, 0xf, NULL); /*Should reset all PCI devices, but just set PAM0 to point to ROM for now*/
}
