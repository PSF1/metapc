/*
  mvp3.c - VIA Apollo MVP3 chipset, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/mvp3.c, the VT82C598MVP host bridge and AGP controller of
  the FIC VA-503+ machine: it behaves the same, register for register
  (tests/chipset checks the two against each other). The VT82C586B next to it
  on this board stays in MetaPC's C code (src/models/vt82c586b.c), and so do
  the aperture and its table (src/bus/agp.c) and the AGP bus (src/bus/pci.c),
  which the plugin sets.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes (AGP among them):
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is two PCI devices, function 0 of each (other functions read FFh
  and take nothing): the host bridge (card 0) and the PCI-to-AGP bridge
  (card 1).

  The host bridge has 256 bytes of configuration space. 00h-03h, 05h, 06h,
  08h-0Ch, 0Eh-11h, 14h-4Fh, 79h-7Dh, 85h-87h, 8Ch-A7h and ADh-FCh are not
  writable; the others read back as written, except for these:

    00h-03h  1106h, 0598h (VIA VT82C598MVP)
    04h      command, 06h at start: only bit 6 is writable
    07h      status, 02h at start: a 1 written to bits 4, 5 or 7 clears it
    10h-13h  the aperture's base: bits 31-20 are writable, those above the
             aperture's size (84h); the others read 008h (prefetchable)
    34h      the capability list starts at A0h
    5Ah-5Fh  (DRAM rows) 01h at start;  64h-66h ECh;  6Bh 01h
    84h      the aperture's size, 256 MB less this many MB: FCh 4 MB, 00h
             256 MB
    88h-8Bh  the table's base (its bits 31-12 count); every entry of the table
             is valid
    A0h-A7h  AGP capability and status (1x, 2x, sideband, 8 requests)

  Shadow RAM, two bits per area: bit 0 (of the two) writes go to the RAM, bit
  1 reads come from it; clear, they go to the PCI bus (the ROM). An area is set
  again only when its bits change; all are 0 at start:

    61h  bits 1-0, 3-2, 5-4, 7-6: C0000h, C4000h, C8000h, CC000h, 16 KB each
    62h  the same for D0000h, D4000h, D8000h, DC000h
    63h  bits 5-4: F0000h-FFFFFh;  bits 7-6: E0000h-EFFFFh

  SMRAM (63h, bits 1-0), at A0000h-BFFFFh: 1 the CPU always sees the RAM
  there; 3 only in System Management Mode; 0 and 2 the video memory. Each
  write to 63h sets it.

  The bridge (1106h, 8598h) keeps its bus numbers (18h-1Ah; the secondary one,
  19h, is the AGP bus's), its I/O, memory and prefetchable windows (1Ch, 1Dh,
  20h-27h), 3Eh-42h, and bits 6 and 2-0 of its command (04h); a 1 written to
  bits 4 or 5 of 07h clears it. Nothing else is writable. The windows start
  closed.

  All is set as above when the machine starts.
*/
#include "ibm.h"
#include "io.h"
#include "mem.h"
#include "pci.h"
#include "x86.h"

#include "agp.h"

static struct {
        uint8_t host_bridge_regs[256];
        uint8_t pci_bridge_regs[256];
} mvp3;

static void mvp3_map(uint32_t addr, uint32_t size, int state) {
        pclog("mvp3_map: addr=%08x size=%08x state=%i\n", addr, size, state);
        switch (state & 3) {
        case 0:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 1:
                mem_set_mem_state(addr, size, MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                break;
        case 2:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL);
                break;
        case 3:
                mem_set_mem_state(addr, size, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                break;
        }
        flushmmucache_nopc();
}

/* The aperture is 256 MB less the value of register 84h, in MB: FCh is 4 MB, 00h 256 MB. */
static uint32_t mvp3_aperture_size(void) { return (uint32_t)(256 - mvp3.host_bridge_regs[0x84]) << 20; }

static uint32_t mvp3_host_reg32(int addr) {
        return mvp3.host_bridge_regs[addr] | (mvp3.host_bridge_regs[addr + 1] << 8) | (mvp3.host_bridge_regs[addr + 2] << 16) |
               ((uint32_t)mvp3.host_bridge_regs[addr + 3] << 24);
}

static void mvp3_update_aperture(void) {
        uint32_t mask = ~(mvp3_aperture_size() - 1);
        mvp3.host_bridge_regs[0x12] &= (mask >> 16) & 0xf0;
        mvp3.host_bridge_regs[0x13] &= mask >> 24;
        agp_gart_set_aperture(mvp3_host_reg32(0x10) & 0xfffffff0, mvp3_aperture_size(), 1);
        agp_gart_set_table(mvp3_host_reg32(0x88));
}

/* Device 0: the host bridge. */
static uint8_t mvp3_read(int func, int addr, void *priv) {
        if (func)
                return 0xff;
        return mvp3.host_bridge_regs[addr];
}

/* Device 1: the PCI-to-AGP bridge. */
static uint8_t mvp3_bridge_read(int func, int addr, void *priv) {
        if (func)
                return 0xff;
        return mvp3.pci_bridge_regs[addr];
}

/*The four 16 KB areas of a shadow RAM register (61h, 62h) from base.*/
static void mvp3_shadow(int addr, uint8_t val, uint32_t base) {
        int c;

        for (c = 0; c < 4; c++)
                if (((mvp3.host_bridge_regs[addr] ^ val) >> (c * 2)) & 3)
                        mvp3_map(base + c * 0x4000, 0x04000, (val >> (c * 2)) & 3);
        mvp3.host_bridge_regs[addr] = val;
}

static void mvp3_host_bridge_write(int addr, uint8_t val) {
        /*Read-only addresses*/
        if ((addr < 4) || (addr >= 5 && addr < 7) || (addr >= 8 && addr < 0xd) || (addr >= 0xe && addr < 0x12) ||
            (addr >= 0x14 && addr < 0x50) || (addr >= 0x79 && addr < 0x7e) || (addr >= 0x85 && addr < 0x88) ||
            (addr >= 0x8c && addr < 0xa8) || (addr >= 0xad && addr < 0xfd))
                return;

        switch (addr) {
        case 0x04: /*Command*/
                mvp3.host_bridge_regs[0x04] = (mvp3.host_bridge_regs[0x04] & ~0x40) | (val & 0x40);
                break;
        case 0x07: /*Status*/
                mvp3.host_bridge_regs[0x07] &= ~(val & 0xb0);
                break;

        case 0x12: /*Graphics Aperture Base*/
        case 0x13:
                mvp3.host_bridge_regs[addr] = val;
                mvp3_update_aperture();
                break;

        case 0x84: /*Graphics Aperture Size*/
        case 0x88: /*GART table base*/
        case 0x89:
        case 0x8a:
        case 0x8b:
                mvp3.host_bridge_regs[addr] = val;
                mvp3_update_aperture();
                break;

        case 0x61: /*Shadow RAM Control 1*/
                mvp3_shadow(0x61, val, 0xc0000);
                return;
        case 0x62: /*Shadow RAM Control 2*/
                mvp3_shadow(0x62, val, 0xd0000);
                return;
        case 0x63: /*Shadow RAM Control 3*/
                /* Bits 7-6 E0000h-EFFFFh, bits 5-4 F0000h-FFFFFh: 00 read/write
                   disable, 01 write enable, 10 read enable, 11 read/write enable
                   (VT82C597 datasheet rev 1.0, page 25; taken to hold for the
                   VT82C598 too). With 10 a write to F0000h is lost: the FIC VA-503+
                   ChipAwayVirus loses a flag that way and floods the keyboard
                   buffer with Esc, see m_fic_va503p in model.c. */
                if ((mvp3.host_bridge_regs[0x63] ^ val) & 0x30)
                        mvp3_map(0xf0000, 0x10000, (val & 0x30) >> 4);
                if ((mvp3.host_bridge_regs[0x63] ^ val) & 0xc0)
                        mvp3_map(0xe0000, 0x10000, (val & 0xc0) >> 6);
                mvp3.host_bridge_regs[0x63] = val;
                if ((val & 3) == 1 || ((val & 3) == 3 && (cpu_cur_status & CPU_STATUS_SMM))) /*SMRAM enabled*/
                {
                        pclog("Enable SMRAM\n");
                        mem_set_mem_state(0xa0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                } else {
                        pclog("Disable SMRAM\n");
                        mem_set_mem_state(0xa0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                }
                return;

        default:
                mvp3.host_bridge_regs[addr] = val;
                break;
        }
}
static void mvp3_pci_bridge_write(int addr, uint8_t val) {
        /*Read-only addresses*/
        if ((addr < 4) || (addr >= 5 && addr < 7) || (addr >= 8 && addr < 0x18) || (addr == 0x1b) ||
            (addr >= 0x1e && addr < 0x20) || (addr >= 0x28 && addr < 0x3e) || (addr >= 0x43))
                return;

        switch (addr) {
        case 0x04: /*Command*/
                mvp3.pci_bridge_regs[0x04] = (mvp3.pci_bridge_regs[0x04] & ~0x47) | (val & 0x47);
                break;
        case 0x07: /*Status*/
                mvp3.pci_bridge_regs[0x07] &= ~(val & 0x30);
                break;

        case 0x20: /*Memory Base*/
                mvp3.pci_bridge_regs[0x20] = val & 0xf0;
                break;
        case 0x22: /*Memory Limit*/
                mvp3.pci_bridge_regs[0x22] = val & 0xf0;
                break;
        case 0x24: /*Prefetchable Memory Base*/
                mvp3.pci_bridge_regs[0x24] = val & 0xf0;
                break;
        case 0x26: /*Prefetchable Memory Limit*/
                mvp3.pci_bridge_regs[0x26] = val & 0xf0;
                break;

        case 0x19: /*Secondary Bus Number*/
                mvp3.pci_bridge_regs[0x19] = val;
                pci_set_agp_bus(val);
                break;

        default:
                mvp3.pci_bridge_regs[addr] = val;
                break;
        }
}

static void mvp3_write(int func, int addr, uint8_t val, void *priv) {
        if (!func)
                mvp3_host_bridge_write(addr, val);
}

static void mvp3_bridge_write(int func, int addr, uint8_t val, void *priv) {
        if (!func)
                mvp3_pci_bridge_write(addr, val);
}

static void mvp3_smram_enable(void) {
        if ((mvp3.host_bridge_regs[0x63] & 3) == 3)
                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
}
static void mvp3_smram_disable(void) {
        if ((mvp3.host_bridge_regs[0x63] & 3) != 1)
                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
}

/*mvp3_init() of the C code.*/
int metapc_chipset_start(const char *name) {
        pci_add_specific(0, mvp3_read, mvp3_write, NULL);
        pci_add_specific(1, mvp3_bridge_read, mvp3_bridge_write, NULL);

        memset(&mvp3, 0, sizeof(mvp3));
        mvp3.host_bridge_regs[0x00] = 0x06;
        mvp3.host_bridge_regs[0x01] = 0x11; /*VIA*/
        mvp3.host_bridge_regs[0x02] = 0x98;
        mvp3.host_bridge_regs[0x03] = 0x05; /*VT82C598MVP*/
        mvp3.host_bridge_regs[0x04] = 0x06;
        mvp3.host_bridge_regs[0x05] = 0x00;
        mvp3.host_bridge_regs[0x06] = 0x90;
        mvp3.host_bridge_regs[0x07] = 0x02;
        mvp3.host_bridge_regs[0x0b] = 0x06;
        mvp3.host_bridge_regs[0x10] = 0x08;
        mvp3.host_bridge_regs[0x34] = 0xa0;

        mvp3.host_bridge_regs[0x5a] = 0x01;
        mvp3.host_bridge_regs[0x5b] = 0x01;
        mvp3.host_bridge_regs[0x5c] = 0x01;
        mvp3.host_bridge_regs[0x5d] = 0x01;
        mvp3.host_bridge_regs[0x5e] = 0x01;
        mvp3.host_bridge_regs[0x5f] = 0x01;

        mvp3.host_bridge_regs[0x64] = 0xec;
        mvp3.host_bridge_regs[0x65] = 0xec;
        mvp3.host_bridge_regs[0x66] = 0xec;
        mvp3.host_bridge_regs[0x6b] = 0x01;

        mvp3.host_bridge_regs[0xa0] = AGP_CAP_ID;
        mvp3.host_bridge_regs[0xa2] = 0x10;
        mvp3.host_bridge_regs[0xa4] = 0x03;
        mvp3.host_bridge_regs[0xa5] = 0x02;
        mvp3.host_bridge_regs[0xa6] = 0x00;
        mvp3.host_bridge_regs[0xa7] = 0x07;

        mvp3.pci_bridge_regs[0x00] = 0x06;
        mvp3.pci_bridge_regs[0x01] = 0x11; /*VIA*/
        mvp3.pci_bridge_regs[0x02] = 0x98;
        mvp3.pci_bridge_regs[0x03] = 0x85; /*VT82C598MVP*/
        mvp3.pci_bridge_regs[0x04] = 0x07;
        mvp3.pci_bridge_regs[0x05] = 0x00;
        mvp3.pci_bridge_regs[0x06] = 0x20;
        mvp3.pci_bridge_regs[0x07] = 0x02;
        mvp3.pci_bridge_regs[0x0a] = 0x04;
        mvp3.pci_bridge_regs[0x0b] = 0x06;
        mvp3.pci_bridge_regs[0x0e] = 0x01;

        mvp3.pci_bridge_regs[0x1c] = 0xf0;

        mvp3.pci_bridge_regs[0x20] = 0xf0;
        mvp3.pci_bridge_regs[0x21] = 0xff;

        mvp3.pci_bridge_regs[0x24] = 0xf0;
        mvp3.pci_bridge_regs[0x25] = 0xff;

        agp_gart_init(0); /*Every entry of the table is valid*/

        smram_enable = mvp3_smram_enable;
        smram_disable = mvp3_smram_disable;
        return 0;
}
