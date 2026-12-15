/*
  MetaPC AGP (Copyright 2026 Pedro A. Pelaez, GPL v2): the aperture and its remapping table, and
  the AGP capability of a card (see agp.h).
*/

#include <string.h>

#include "ibm.h"
#include "mem.h"

#include "agp.h"

static struct {
        mem_mapping_t mapping;
        uint32_t base, size;
        int open;
        uint32_t table;
        uint32_t valid_mask;
} gart;

/* RAM itself, not through the CPU's memory paths: those fill in the CPU's page lookups, from
   whatever address the CPU is using at the time, so another thread must not use them. Past the end
   of RAM, FFh. */
static uint8_t ram_readb(uint32_t addr) { return addr < (uint32_t)mem_size * 1024 ? ram[addr] : 0xff; }
static uint32_t ram_readl(uint32_t addr) {
        if (addr <= (uint32_t)mem_size * 1024 - 4 && (uint32_t)mem_size * 1024 >= 4) {
                uint32_t val;
                memcpy(&val, &ram[addr], 4);
                return val;
        }
        return ram_readb(addr) | (ram_readb(addr + 1) << 8) | (ram_readb(addr + 2) << 16) | ((uint32_t)ram_readb(addr + 3) << 24);
}

uint32_t agp_gart_translate(uint32_t addr) {
        if (!gart.open || addr < gart.base || addr - gart.base >= gart.size || !gart.table)
                return AGP_GART_UNMAPPED;
        uint32_t entry = ram_readl(gart.table + ((addr - gart.base) >> 12) * 4);
        if ((entry & gart.valid_mask) != gart.valid_mask)
                return AGP_GART_UNMAPPED;
        uint32_t phys = (entry & 0xfffff000) | (addr & 0xfff);
        /* A page of the aperture that points into the aperture is no RAM. */
        if (phys >= gart.base && phys - gart.base < gart.size)
                return AGP_GART_UNMAPPED;
        return phys;
}

static uint8_t gart_read_b(uint32_t addr, void *p) {
        uint32_t phys = agp_gart_translate(addr);
        return phys == AGP_GART_UNMAPPED ? 0xff : mem_readb_phys(phys);
}
static uint16_t gart_read_w(uint32_t addr, void *p) {
        if ((addr & 0xfff) > 0xffe)
                return gart_read_b(addr, p) | (gart_read_b(addr + 1, p) << 8);
        uint32_t phys = agp_gart_translate(addr);
        return phys == AGP_GART_UNMAPPED ? 0xffff : mem_readw_phys(phys);
}
static uint32_t gart_read_l(uint32_t addr, void *p) {
        if ((addr & 0xfff) > 0xffc)
                return gart_read_w(addr, p) | ((uint32_t)gart_read_w(addr + 2, p) << 16);
        uint32_t phys = agp_gart_translate(addr);
        return phys == AGP_GART_UNMAPPED ? 0xffffffff : mem_readl_phys(phys);
}
static void gart_write_b(uint32_t addr, uint8_t val, void *p) {
        uint32_t phys = agp_gart_translate(addr);
        if (phys != AGP_GART_UNMAPPED)
                mem_writeb_phys(phys, val);
}
static void gart_write_w(uint32_t addr, uint16_t val, void *p) {
        if ((addr & 0xfff) > 0xffe) {
                gart_write_b(addr, val, p);
                gart_write_b(addr + 1, val >> 8, p);
                return;
        }
        uint32_t phys = agp_gart_translate(addr);
        if (phys != AGP_GART_UNMAPPED)
                mem_writew_phys(phys, val);
}
static void gart_write_l(uint32_t addr, uint32_t val, void *p) {
        if ((addr & 0xfff) > 0xffc) {
                gart_write_w(addr, val, p);
                gart_write_w(addr + 2, val >> 16, p);
                return;
        }
        uint32_t phys = agp_gart_translate(addr);
        if (phys != AGP_GART_UNMAPPED)
                mem_writel_phys(phys, val);
}

void agp_gart_init(uint32_t valid_mask) {
        memset(&gart, 0, sizeof(gart));
        gart.valid_mask = valid_mask;
        mem_mapping_add(&gart.mapping, 0, 0, gart_read_b, gart_read_w, gart_read_l, gart_write_b, gart_write_w, gart_write_l, NULL,
                        MEM_MAPPING_EXTERNAL, NULL);
}

void agp_gart_set_aperture(uint32_t base, uint32_t size, int open) {
        open = open && base && size;
        if (open == gart.open && (!open || (base == gart.base && size == gart.size)))
                return;
        gart.base = base;
        gart.size = size;
        gart.open = open;
        if (open)
                mem_mapping_set_addr(&gart.mapping, base, size);
        else
                mem_mapping_disable(&gart.mapping);
}

void agp_gart_set_table(uint32_t base) { gart.table = base & 0xfffff000; }

uint8_t agp_cap_read(const agp_cap_t *cap, int offset, uint8_t next) {
        switch (offset) {
        case 0:
                return AGP_CAP_ID;
        case 1:
                return next;
        case 2:
                return 0x10; /*AGP 1.0*/
        case 4:
        case 5:
        case 6:
        case 7:
                return cap->status >> ((offset - 4) * 8);
        case 8:
        case 9:
        case 10:
        case 11:
                return cap->command >> ((offset - 8) * 8);
        }
        return 0;
}

void agp_cap_write(agp_cap_t *cap, int offset, uint8_t val) {
        /* Request depth, sideband enable, AGP enable, data rate. */
        static const uint32_t writable = 0xff000307;
        if (offset < 8 || offset >= AGP_CAP_SIZE)
                return;
        int shift = (offset - 8) * 8;
        uint32_t mask = (writable >> shift & 0xff) << shift;
        cap->command = (cap->command & ~mask) | (((uint32_t)val << shift) & mask);
}

uint8_t agp_dma_readb(uint32_t addr) {
        if (gart.open && addr >= gart.base && addr - gart.base < gart.size) {
                uint32_t phys = agp_gart_translate(addr);
                return phys == AGP_GART_UNMAPPED ? 0xff : ram_readb(phys);
        }
        return ram_readb(addr);
}

uint32_t agp_dma_readl(uint32_t addr) {
        if ((addr & 0xfff) > 0xffc)
                return agp_dma_readb(addr) | (agp_dma_readb(addr + 1) << 8) | (agp_dma_readb(addr + 2) << 16) |
                       ((uint32_t)agp_dma_readb(addr + 3) << 24);
        if (gart.open && addr >= gart.base && addr - gart.base < gart.size) {
                uint32_t phys = agp_gart_translate(addr);
                return phys == AGP_GART_UNMAPPED ? 0xffffffff : ram_readl(phys);
        }
        return ram_readl(addr);
}
