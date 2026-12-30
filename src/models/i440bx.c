#include <string.h>

#include "ibm.h"
#include "io.h"
#include "keyboard_at.h"
#include "mem.h"
#include "pci.h"
#include "x86.h"

#include "agp.h"
#include "i440bx.h"
#ifdef PCEM_TINYCC
#include "c-plugins.h"
#endif

static uint8_t card_i440bx[256];
/* Device 1: the PCI-to-AGP bridge (82443BX). */
static uint8_t bridge_i440bx[256];

/* AGP_DIS: the AGP side is off, the bridge is gone. */
static int i440bx_agp_disabled(void) { return card_i440bx[0x7a] & 0x02; }

/* The aperture is APSIZE's size, 4 MB to 256 MB: APBASE bits 27:22 are writable where APSIZE has
   a 1. */
static uint32_t i440bx_aperture_size(void) { return (uint32_t)(((~card_i440bx[0xb4]) & 0x3f) + 1) << 22; }

static uint32_t i440bx_reg32(int addr) {
        return card_i440bx[addr] | (card_i440bx[addr + 1] << 8) | (card_i440bx[addr + 2] << 16) |
               ((uint32_t)card_i440bx[addr + 3] << 24);
}

static void i440bx_update_aperture(void) {
        uint32_t mask = ~(i440bx_aperture_size() - 1);
        card_i440bx[0x10] = 0x08; /*Prefetchable*/
        card_i440bx[0x11] = 0x00;
        card_i440bx[0x12] &= (mask >> 16) & 0xff;
        card_i440bx[0x13] &= mask >> 24;
        agp_gart_set_aperture(i440bx_reg32(0x10) & 0xfffffff0, i440bx_aperture_size(),
                              (card_i440bx[0x04] & 0x02) && !i440bx_agp_disabled());
        agp_gart_set_table(i440bx_reg32(0xb8));
}

static void i440bx_update_agp_bus(void) { pci_set_agp_bus(i440bx_agp_disabled() ? 0 : bridge_i440bx[0x19]); }

static void i440bx_map(uint32_t addr, uint32_t size, int state) {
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

void i440bx_write(int func, int addr, uint8_t val, void *priv) {
        if (func)
                return;

        switch (addr) {
        case 0x12: /*APBASE*/
        case 0x13:
                card_i440bx[addr] = val;
                i440bx_update_aperture();
                return;
        }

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
                card_i440bx[0x04] = val;
                i440bx_update_aperture();
                return;
        case 0x05:
                val = 0;
                break;

        case 0x06: /*Status: capability list, read only*/
                return;
        case 0x07:
                val = 0x02;
                break;

        case 0x59: /*PAM0*/
                if ((card_i440bx[0x59] ^ val) & 0xf0) {
                        i440bx_map(0xf0000, 0x10000, val >> 4);
                }
                pclog("i440bx_write : PAM0 write %02X\n", val);
                //                if (val == 0x10)
                //                        output = 3;
                break;
        case 0x5a: /*PAM1*/
                if ((card_i440bx[0x5a] ^ val) & 0x0f)
                        i440bx_map(0xc0000, 0x04000, val & 0xf);
                if ((card_i440bx[0x5a] ^ val) & 0xf0)
                        i440bx_map(0xc4000, 0x04000, val >> 4);
                break;
        case 0x5b: /*PAM2*/
                if ((card_i440bx[0x5b] ^ val) & 0x0f)
                        i440bx_map(0xc8000, 0x04000, val & 0xf);
                if ((card_i440bx[0x5b] ^ val) & 0xf0)
                        i440bx_map(0xcc000, 0x04000, val >> 4);
                break;
        case 0x5c: /*PAM3*/
                if ((card_i440bx[0x5c] ^ val) & 0x0f)
                        i440bx_map(0xd0000, 0x04000, val & 0xf);
                if ((card_i440bx[0x5c] ^ val) & 0xf0)
                        i440bx_map(0xd4000, 0x04000, val >> 4);
                break;
        case 0x5d: /*PAM4*/
                if ((card_i440bx[0x5d] ^ val) & 0x0f)
                        i440bx_map(0xd8000, 0x04000, val & 0xf);
                if ((card_i440bx[0x5d] ^ val) & 0xf0)
                        i440bx_map(0xdc000, 0x04000, val >> 4);
                break;
        case 0x5e: /*PAM5*/
                if ((card_i440bx[0x5e] ^ val) & 0x0f)
                        i440bx_map(0xe0000, 0x04000, val & 0xf);
                if ((card_i440bx[0x5e] ^ val) & 0xf0)
                        i440bx_map(0xe4000, 0x04000, val >> 4);
                pclog("i440bx_write : PAM5 write %02X\n", val);
                break;
        case 0x5f: /*PAM6*/
                if ((card_i440bx[0x5f] ^ val) & 0x0f)
                        i440bx_map(0xe8000, 0x04000, val & 0xf);
                if ((card_i440bx[0x5f] ^ val) & 0xf0)
                        i440bx_map(0xec000, 0x04000, val >> 4);
                pclog("i440bx_write : PAM6 write %02X\n", val);
                break;

        case 0x72:                                 /*SMRAM*/
                                                   //                pclog("Write SMRAM %02x was %02x\n", val,
                val = (val & 0x78) | 2;            /*SMRAM always at A0000-BFFFF*/
                val |= (card_i440bx[0x72] & 0x10); /*D_LCK can not be cleared by software*/
                if (val & 0x10)                    /*D_LCK locks D_OPEN and G_SMRAME*/
                {
                        val &= ~0x48; /*D_OPEN is forced to 0, G_SMRAME is read only*/
                        val |= (card_i440bx[0x72] & 0x08);
                }
                if ((card_i440bx[0x72] ^ val) & 0x40) {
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

        case 0x7a: /*PMCR*/
                card_i440bx[0x7a] = val;
                card_i440bx[0x02] = i440bx_agp_disabled() ? 0x92 : 0x90;
                card_i440bx[0x06] = i440bx_agp_disabled() ? 0x00 : 0x10;
                i440bx_update_aperture();
                i440bx_update_agp_bus();
                return;

        case 0xa0: /*AGP capability: ID, next, revision*/
        case 0xa1:
        case 0xa2:
        case 0xa3:
        case 0xa4: /*AGP status*/
        case 0xa5:
        case 0xa6:
        case 0xa7:
                return;
        case 0xa8: /*AGP command: data rate*/
                val &= 0x07;
                break;
        case 0xa9: /*AGP command: AGP enable, sideband enable*/
                val &= 0x03;
                break;
        case 0xaa:
        case 0xab:
                return;
        case 0xb0: /*AGPCTRL: GTLB enable*/
                val &= 0x80;
                break;
        case 0xb4: /*APSIZE*/
                card_i440bx[0xb4] = val & 0x3f;
                i440bx_update_aperture();
                return;
        case 0xb8: /*ATTBASE*/
                return;
        case 0xb9:
                val &= 0xf0;
                /*fall through*/
        case 0xba:
        case 0xbb:
                card_i440bx[addr] = val;
                i440bx_update_aperture();
                return;
        }

        card_i440bx[addr] = val;
}

uint8_t i440bx_read(int func, int addr, void *priv) {
        if (func)
                return 0xff;

        return card_i440bx[addr];
}

static uint8_t i440bx_bridge_read(int func, int addr, void *priv) {
        if (func || i440bx_agp_disabled())
                return 0xff;

        return bridge_i440bx[addr];
}

static void i440bx_bridge_write(int func, int addr, uint8_t val, void *priv) {
        if (func || i440bx_agp_disabled())
                return;

        switch (addr) {
        case 0x04: /*Command: I/O, memory, bus master*/
                val &= 0x07;
                break;
        case 0x18: /*Primary, secondary, subordinate bus number, secondary latency timer*/
        case 0x1a:
        case 0x1b:
                break;
        case 0x19:
                bridge_i440bx[0x19] = val;
                i440bx_update_agp_bus();
                return;
        case 0x1c: /*I/O base and limit*/
        case 0x1d:
        case 0x20: /*Memory base and limit*/
        case 0x22:
        case 0x24: /*Prefetchable memory base and limit*/
        case 0x26:
                val &= 0xf0;
                break;
        case 0x21:
        case 0x23:
        case 0x25:
        case 0x27:
                break;
        case 0x3e: /*Bridge control: ISA enable, VGA enable*/
                val &= 0x0c;
                break;
        default:
                return;
        }
        bridge_i440bx[addr] = val;
}

static void i440bx_smram_enable(void) {
        //        pclog("i440bx_smram_enable: 440BX 0x72=%02x\n", card_i440bx[0x72]);
        if (card_i440bx[0x72] & 8)
                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
}
static void i440bx_smram_disable(void) {
        //        pclog("i440bx_smram_disable: 440BX 0x72=%02x\n", card_i440bx[0x72]);
        if (card_i440bx[0x72] & 8)
                mem_set_mem_state(0xa0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
}

void i440bx_init() {
#ifdef PCEM_TINYCC
        /*plugins/chipset/i440bx*/
        if (c_chipset_start("i440bx"))
                return;
#endif
        pci_add_specific(0, i440bx_read, i440bx_write, NULL);

        memset(card_i440bx, 0, 256);
        card_i440bx[0x00] = 0x86;
        card_i440bx[0x01] = 0x80; /*Intel*/
        card_i440bx[0x02] = 0x90;
        card_i440bx[0x03] = 0x71; /*82443BX, AGP on*/
        card_i440bx[0x04] = 0x06;
        card_i440bx[0x05] = 0x00;
        card_i440bx[0x06] = 0x10; /*Capability list*/
        card_i440bx[0x07] = 0x02;
        card_i440bx[0x08] = 0x02; /*B1 stepping*/
        card_i440bx[0x09] = 0x00;
        card_i440bx[0x0a] = 0x00;
        card_i440bx[0x0b] = 0x06;
        card_i440bx[0x10] = 0x08; /*APBASE: prefetchable memory*/
        card_i440bx[0x34] = 0xa0; /*AGP capability*/
        card_i440bx[0x51] = 0x20; /*66 MHz bus*/
        card_i440bx[0x60] = card_i440bx[0x61] = card_i440bx[0x62] = card_i440bx[0x63] = 0x01;
        card_i440bx[0x64] = card_i440bx[0x65] = card_i440bx[0x66] = card_i440bx[0x67] = 0x01;
        card_i440bx[0x72] = 0x02;
        card_i440bx[0x73] = 0x38;
        card_i440bx[0xa0] = AGP_CAP_ID;
        card_i440bx[0xa2] = 0x10; /*AGP 1.0*/
        card_i440bx[0xa4] = 0x03; /*AGP status: 1x and 2x, sideband, 32 requests*/
        card_i440bx[0xa5] = 0x02;
        card_i440bx[0xa7] = 0x1f;

        memset(bridge_i440bx, 0, 256);
        bridge_i440bx[0x00] = 0x86;
        bridge_i440bx[0x01] = 0x80; /*Intel*/
        bridge_i440bx[0x02] = 0x91;
        bridge_i440bx[0x03] = 0x71; /*82443BX PCI-to-AGP bridge*/
        bridge_i440bx[0x06] = 0x20; /*66 MHz*/
        bridge_i440bx[0x07] = 0x02;
        bridge_i440bx[0x08] = card_i440bx[0x08];
        bridge_i440bx[0x0a] = 0x04;
        bridge_i440bx[0x0b] = 0x06; /*PCI-to-PCI bridge*/
        bridge_i440bx[0x0e] = 0x01; /*Type 1 header*/
        bridge_i440bx[0x1c] = 0xf0; /*No I/O, memory or prefetchable memory window*/
        bridge_i440bx[0x20] = 0xf0;
        bridge_i440bx[0x21] = 0xff;
        bridge_i440bx[0x24] = 0xf0;
        bridge_i440bx[0x25] = 0xff;
        pci_add_specific(1, i440bx_bridge_read, i440bx_bridge_write, NULL);

        agp_gart_init(0x00000001); /*Valid bit*/

        smram_enable = i440bx_smram_enable;
        smram_disable = i440bx_smram_disable;
}

void i440bx_reset() {
#ifdef PCEM_TINYCC
        /*plugins/chipset/i440bx, when the chipset runs on it*/
        if (c_chipset_reset("i440bx"))
                return;
#endif
        i440bx_write(0, 0x59, 0xf, NULL); /*Should reset all PCI devices, but just set PAM0 to point to ROM for now*/
        i440bx_write(0, 0x5a, 0x0, NULL);
        i440bx_write(0, 0x5b, 0x0, NULL);
        i440bx_write(0, 0x5c, 0x0, NULL);
        i440bx_write(0, 0x5d, 0x0, NULL);
        i440bx_write(0, 0x5e, 0x0, NULL);
        i440bx_write(0, 0x5f, 0x0, NULL);
}
