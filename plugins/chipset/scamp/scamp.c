/*
  scamp.c - VLSI SCAMP (VL82C311) chipset, a C chipset plugin for MetaPC (see
  README.md).

  A copy of src/models/scamp.c, the chipset of the Commodore SL386SX-25 and
  the Samsung SPC-6033P: it behaves the same, access for access (tests/chipset
  checks the two against each other).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  The registers

  Port ECh takes a register's number and port EDh reads and writes it. 00h-16h
  read back (the rest FFh), 02h-16h are writable. Those that do something:
    00h  the chip's ID, D6h (VL82C311)
    02h  SLTPTR: where the expansion slots start, in 64 KB units; the RAM
         above it is not seen. A0h-FFh count as 100h, and FEh is the most
    03h  RAMMAP: bits 0-3 the DRAMs in the two pairs of banks (dram_map[]);
         bit 4 moves the 384 KB from A0000h to the top of the RAM, which
         turns all of the shadow RAM off
    0Bh  EMSEN1: bit 7 EMS on; bit 4 the EMS pages are at A0000h, B0000h and
         D0000h, clear at C0000h, D0000h and E0000h (it changes what the
         shadow RAM leaves to EMS, not where the pages are mapped); bits 0-3
         pages 8-11 on
    0Ch  EMSEN2: pages 0-7 on
    0Eh  ABAXS: the shadow RAM of A0000h, A8000h, B0000h and B8000h, two bits
         each from bit 0: bit 0 (of the two) writes go to the RAM, bit 1
         reads come from it
    0Fh  CAXS: the same for C0000h, C4000h, C8000h and CC000h
    10h  DAXS: the same for D0000h, D4000h, D8000h and DC000h
    11h  FEAXS: the same for E0000h, E8000h, F0000h and F8000h

  EMS: port E8h takes a page's number (bits 0-4), bit 6 moving to the next one
  after each access to EBh; EAh and EBh have bits 0-7 and 8-9 of the page's
  RAM address, in 16 KB units. Pages 0-11 are the 16 KB from C0000h on.

  Port 92h: bit 1 the A20 gate, bit 0 resets the CPU. A read of EEh turns A20
  on and a write turns it off; a read of EFh resets the CPU.

  The DRAMs

  A BIOS finds the RAM by setting RAMMAP to DRAMs larger than there may be and
  looking for where the RAM repeats, so the RAM is seen as the chipset would
  address the DRAMs there are: while RAMMAP is not the right one for the RAM,
  the reads and writes go through handlers here that split the address in row
  and column as RAMMAP says, keep the bits the DRAMs have, and find the byte
  in the RAM. With the right one, the RAM is read as on any other machine.
*/
#include <stdint.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"
#include "x86.h"

#define CFG_ID 0x00
#define CFG_SLTPTR 0x02
#define CFG_RAMMAP 0x03
#define CFG_EMSEN1 0x0b
#define CFG_EMSEN2 0x0c
#define CFG_ABAXS 0x0e
#define CFG_CAXS 0x0f
#define CFG_DAXS 0x10
#define CFG_FEAXS 0x11
#define CFG_LAST 0x16

#define ID_VL82C311 0xd6

#define RAMMAP_REMP386 (1 << 4)

#define EMSEN1_EMSMAP (1 << 4)
#define EMSEN1_EMSENAB (1 << 7)

#define NR_ELEMS(x) ((int)(sizeof(x) / sizeof(x[0])))

/*Port E8h's pages, and the 16 KB areas from A0000h to EFFFFh.*/
#define EMS_REGS 0x24
#define EMS_PAGES 12
#define SEGMENTS 20
#define SEGMENT_BASE(segment) (0xa0000 + (segment) * 0x4000)
#define EMS_FIRST_SEGMENT 8 /*C0000h*/

static struct {
        int cfg_index;
        uint8_t cfg_regs[256];

        int ems_index;
        int ems_autoinc;
        uint16_t ems[EMS_REGS];
        mem_mapping_t ems_mappings[SEGMENTS]; /*a0000-effff*/
        uint32_t mappings[SEGMENTS];

        int ram_config;

        mem_mapping_t ram_mapping[2];
        uint32_t ram_virt_base[2], ram_phys_base[2];
        uint32_t ram_mask[2];
        int row_virt_shift[2], row_phys_shift[2];
        int ram_interleaved[2];

        uint8_t port_92;
} scamp;

/* ---- The DRAMs ---- */

/*What a pair of banks may have. The Commodore SL386SX requires proper memory
  slot decoding to detect memory size, so only the DRAM combinations supported
  by the actual chip are possible.*/
enum { BANK_NONE, BANK_256K, BANK_256K_INTERLEAVED, BANK_1M, BANK_1M_INTERLEAVED, BANK_4M, BANK_4M_INTERLEAVED };

static const struct {
        uint32_t size;
        int row_shift; /*where the row starts in the address, not interleaved*/
        int interleaved;
} dram[] = {{0, 0, 0},
            {512 * 1024, 10, 0},
            {1024 * 1024, 10, 1},
            {2048 * 1024, 11, 0},
            {4096 * 1024, 11, 1},
            {8192 * 1024, 12, 0},
            {16384 * 1024, 12, 1}};

/*The DRAMs for each amount of RAM, and their RAMMAP.*/
static const struct {
        int size_kb;
        int rammap;
        int bank[2];
} ram_configs[] = {
        {512, 0x0, {BANK_256K, BANK_NONE}},
        {1024, 0x1, {BANK_256K_INTERLEAVED, BANK_NONE}},
        {1536, 0x2, {BANK_256K_INTERLEAVED, BANK_256K}},
        {2048, 0x3, {BANK_256K_INTERLEAVED, BANK_256K_INTERLEAVED}},
        {3072, 0xc, {BANK_256K_INTERLEAVED, BANK_1M}},
        {4096, 0x5, {BANK_1M_INTERLEAVED, BANK_NONE}},
        {5120, 0xd, {BANK_256K_INTERLEAVED, BANK_1M_INTERLEAVED}},
        {6144, 0x6, {BANK_1M_INTERLEAVED, BANK_1M}},
        {8192, 0x7, {BANK_1M_INTERLEAVED, BANK_1M_INTERLEAVED}},
        {12288, 0xe, {BANK_1M_INTERLEAVED, BANK_4M}},
        {16384, 0x9, {BANK_4M_INTERLEAVED, BANK_NONE}},
};

/*The DRAMs each value of RAMMAP is for.*/
static const int dram_map[16][2] = {
        {BANK_256K, BANK_NONE},
        {BANK_256K_INTERLEAVED, BANK_NONE},
        {BANK_256K_INTERLEAVED, BANK_256K},
        {BANK_256K_INTERLEAVED, BANK_256K_INTERLEAVED},

        {BANK_1M, BANK_NONE},
        {BANK_1M_INTERLEAVED, BANK_NONE},
        {BANK_1M_INTERLEAVED, BANK_1M},
        {BANK_1M_INTERLEAVED, BANK_1M_INTERLEAVED},

        {BANK_4M, BANK_NONE},
        {BANK_4M_INTERLEAVED, BANK_NONE},
        {BANK_NONE, BANK_4M},             /*Bank 2 remapped to 0*/
        {BANK_NONE, BANK_4M_INTERLEAVED}, /*Banks 2/3 remapped to 0/1*/

        {BANK_256K_INTERLEAVED, BANK_1M},
        {BANK_256K_INTERLEAVED, BANK_1M_INTERLEAVED},
        {BANK_1M_INTERLEAVED, BANK_4M},
        {BANK_1M_INTERLEAVED, BANK_4M_INTERLEAVED}, /*Undocumented - probably wrong!*/
};

/*Where an address is in the RAM, for each way RAMMAP and the DRAMs may
  differ. NO_RAM: nowhere, in an interleaved setting the half of the bank that
  is not there.*/
#define NO_RAM 0xffffffff

static uint32_t mirrored_addr(uint32_t addr, int bank) {
        uint32_t row, column, byte;

        addr -= scamp.ram_virt_base[bank];
        byte = addr & 1;
        column = (addr >> 1) & scamp.ram_mask[bank];
        row = (addr >> scamp.row_virt_shift[bank]) & scamp.ram_mask[bank];

        return scamp.ram_phys_base[bank] + (byte | (column << 1) | (row << scamp.row_phys_shift[bank]));
}

/*Interleaved memory banks. We must keep CPU and ram array mapping linear,
  otherwise we won't be able to execute code from interleaved banks*/
static uint32_t interleaved_addr(uint32_t addr, int bank) {
        uint32_t row, column, byte;

        addr -= scamp.ram_virt_base[bank];
        byte = addr & 1;
        if (!scamp.ram_interleaved[bank]) {
                if (addr & 0x400)
                        return NO_RAM;

                addr = (addr & 0x3ff) | ((addr & ~0x7ff) >> 1);
                column = (addr >> 1) & scamp.ram_mask[bank];
                row = (addr >> scamp.row_virt_shift[bank]) & scamp.ram_mask[bank];

                addr = byte | (column << 1) | (row << scamp.row_phys_shift[bank]);
        } else {
                column = (addr >> 1) & ((scamp.ram_mask[bank] << 1) | 1);
                row = (addr >> (scamp.row_virt_shift[bank] + 1)) & scamp.ram_mask[bank];

                addr = byte | (column << 1) | (row << (scamp.row_phys_shift[bank] + 1));
        }

        return scamp.ram_phys_base[bank] + addr;
}

/*The column bits masked when using 256kbit DRAMs in 4Mbit mode aren't contiguous,
  so that special case is apart. The row has 9 bits: 8 in a row and one two
  bits further up*/
static uint32_t dram_256k_in_4mi_addr(uint32_t addr, int bank) {
        uint32_t row, column, byte;

        addr -= scamp.ram_virt_base[bank];
        byte = addr & 1;
        if (!scamp.ram_interleaved[bank]) {
                if (addr & 0x400)
                        return NO_RAM;

                addr = (addr & 0x3ff) | ((addr & ~0x7ff) >> 1);
                column = (addr >> 1) & scamp.ram_mask[bank];
                row = ((addr & 0xff000) >> 12) | (((addr & 0x200000) >> 21) << 8);

                addr = byte | (column << 1) | (row << scamp.row_phys_shift[bank]);
        } else {
                column = (addr >> 1) & ((scamp.ram_mask[bank] << 1) | 1);
                row = ((addr & 0x1fe000) >> 13) | (((addr & 0x400000) >> 22) << 8);

                addr = byte | (column << 1) | (row << (scamp.row_phys_shift[bank] + 1));
        }

        return scamp.ram_phys_base[bank] + addr;
}

/*The handlers of the RAM's mappings; p is the pair of banks.*/
static uint8_t ram_get(uint32_t addr) { return (addr == NO_RAM) ? 0xff : ram[addr]; }
static void ram_set(uint32_t addr, uint8_t val) {
        if (addr != NO_RAM)
                ram[addr] = val;
}

static uint8_t mirrored_read(uint32_t addr, void *p) { return ram_get(mirrored_addr(addr, (intptr_t)p)); }
static void mirrored_write(uint32_t addr, uint8_t val, void *p) { ram_set(mirrored_addr(addr, (intptr_t)p), val); }
static uint8_t interleaved_read(uint32_t addr, void *p) { return ram_get(interleaved_addr(addr, (intptr_t)p)); }
static void interleaved_write(uint32_t addr, uint8_t val, void *p) { ram_set(interleaved_addr(addr, (intptr_t)p), val); }
static uint8_t dram_256k_in_4mi_read(uint32_t addr, void *p) { return ram_get(dram_256k_in_4mi_addr(addr, (intptr_t)p)); }
static void dram_256k_in_4mi_write(uint32_t addr, uint8_t val, void *p) {
        ram_set(dram_256k_in_4mi_addr(addr, (intptr_t)p), val);
}

static void recalc_mappings(void) {
        uint32_t virt_base = 0;
        uint8_t cur_rammap = scamp.cfg_regs[CFG_RAMMAP] & 0xf;
        intptr_t bank_nr;
        int c;

        for (c = 0; c < 2; c++)
                mem_mapping_disable(&scamp.ram_mapping[c]);

        /*Once the BIOS programs the correct DRAM configuration, switch to regular
          linear memory mapping*/
        if (cur_rammap == ram_configs[scamp.ram_config].rammap) {
                mem_mapping_set_handler(&ram_low_mapping, mem_read_ram, mem_read_ramw, mem_read_raml, mem_write_ram,
                                        mem_write_ramw, mem_write_raml);
                mem_mapping_set_addr(&ram_low_mapping, 0, 0xa0000);
                mem_mapping_enable(&ram_high_mapping);
                return;
        }
        mem_mapping_set_handler(&ram_low_mapping, mirrored_read, NULL, NULL, mirrored_write, NULL, NULL);
        mem_mapping_disable(&ram_low_mapping);

        for (bank_nr = (dram_map[cur_rammap][0] == BANK_NONE) ? 1 : 0; bank_nr < 2; bank_nr++) {
                mem_mapping_t *mapping = &scamp.ram_mapping[bank_nr];
                uint8_t *phys = &ram[scamp.ram_phys_base[bank_nr]];
                int set = dram_map[cur_rammap][bank_nr]; /*the DRAMs RAMMAP is for*/
                int there = ram_configs[scamp.ram_config].bank[bank_nr];
                uint32_t size = dram[set].size;
                uint8_t (*read)(uint32_t addr, void *p) = mirrored_read;
                void (*write)(uint32_t addr, uint8_t val, void *p) = mirrored_write;

                scamp.ram_virt_base[bank_nr] = virt_base;
                if (set == BANK_NONE)
                        break;
                scamp.row_virt_shift[bank_nr] = dram[set].row_shift;

                if (there != BANK_NONE) {
                        if (!virt_base) {
                                /*The first banks: the low RAM, and what they have above 1 MB*/
                                mem_mapping_set_addr(&ram_low_mapping, 0, (size < 0xa0000) ? size : 0xa0000);
                                mem_mapping_set_p(&ram_low_mapping, (void *)bank_nr);
                                if (size > 0x100000) {
                                        mem_mapping_set_addr(mapping, 0x100000, size - 0x100000);
                                        mem_mapping_set_exec(mapping, phys + 0x100000);
                                }
                        } else {
                                mem_mapping_set_addr(mapping, virt_base, size);
                                mem_mapping_set_exec(mapping, phys);
                        }
                }

                if (set == BANK_4M_INTERLEAVED && (there == BANK_256K || there == BANK_256K_INTERLEAVED)) {
                        read = dram_256k_in_4mi_read;
                        write = dram_256k_in_4mi_write;
                } else if (dram[set].interleaved) {
                        read = interleaved_read;
                        write = interleaved_write;
                }
                mem_mapping_set_handler(mapping, read, NULL, NULL, write, NULL, NULL);
                if (!virt_base)
                        mem_mapping_set_handler(&ram_low_mapping, read, NULL, NULL, write, NULL, NULL);
                virt_base += size;
        }
}

static void recalc_sltptr(void) {
        uint32_t sltptr = scamp.cfg_regs[CFG_SLTPTR] << 16;

        if (sltptr >= 0xa0000 && sltptr < 0x100000)
                sltptr = 0x100000;
        if (sltptr > 0xfe0000)
                sltptr = 0xfe0000;

        if (sltptr >= 0xa0000) {
                mem_set_mem_state(0, 0xa0000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                mem_set_mem_state(0x100000, sltptr - 0x100000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                mem_set_mem_state(sltptr, 0x1000000 - sltptr, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        } else {
                mem_set_mem_state(0, sltptr, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
                mem_set_mem_state(sltptr, 0xa0000 - sltptr, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
                mem_set_mem_state(0x100000, 0xf00000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);
        }
}

/* ---- EMS ---- */

static uint8_t ems_read(uint32_t addr, void *p) { return ram[(addr & 0x3fff) | scamp.mappings[(intptr_t)p]]; }
static void ems_write(uint32_t addr, uint8_t val, void *p) { ram[(addr & 0x3fff) | scamp.mappings[(intptr_t)p]] = val; }

/*Every area reads its own RAM, but those of the EMS pages that are on.*/
static void recalc_ems(void) {
        uint32_t ram_bytes = mem_size * 1024;
        uint32_t new_mappings[SEGMENTS];
        uint16_t ems_enable = 0;
        int c;

        for (c = 0; c < SEGMENTS; c++)
                new_mappings[c] = SEGMENT_BASE(c);

        if (scamp.cfg_regs[CFG_EMSEN1] & EMSEN1_EMSENAB)
                ems_enable = scamp.cfg_regs[CFG_EMSEN2] | ((scamp.cfg_regs[CFG_EMSEN1] & 0xf) << 8);

        for (c = 0; c < EMS_PAGES; c++) {
                if (ems_enable & (1 << c)) {
                        uint32_t phys_addr = scamp.ems[c] << 14;

                        /*If physical address is in remapped memory then adjust down to a0000-fffff range*/
                        if ((scamp.cfg_regs[CFG_RAMMAP] & RAMMAP_REMP386) && phys_addr >= ram_bytes &&
                            phys_addr < ram_bytes + 384 * 1024)
                                phys_addr = (phys_addr - ram_bytes) + 0xa0000;
                        new_mappings[EMS_FIRST_SEGMENT + c] = phys_addr;
                }
        }

        for (c = 0; c < SEGMENTS; c++) {
                if (new_mappings[c] == scamp.mappings[c])
                        continue;
                scamp.mappings[c] = new_mappings[c];
                if (new_mappings[c] < ram_bytes) {
                        mem_mapping_set_exec(&scamp.ems_mappings[c], ram + scamp.mappings[c]);
                        mem_mapping_enable(&scamp.ems_mappings[c]);
                } else
                        mem_mapping_disable(&scamp.ems_mappings[c]);
        }
}

/* ---- Shadow RAM ---- */

/*state: bit 0 writes go to the RAM, bit 1 reads come from it. An area EMS has
  is RAM.*/
static void shadow_control(uint32_t addr, uint32_t size, int state, int ems_enable) {
        if (ems_enable)
                state = 3;
        mem_set_mem_state(addr, size,
                          ((state & 2) ? MEM_READ_INTERNAL : MEM_READ_EXTERNAL) |
                                  ((state & 1) ? MEM_WRITE_INTERNAL : MEM_WRITE_EXTERNAL));
        flushmmucache_nopc();
}

static void shadow_recalc(void) {
        int remapped = scamp.cfg_regs[CFG_RAMMAP] & RAMMAP_REMP386;
        uint8_t abaxs = remapped ? 0 : scamp.cfg_regs[CFG_ABAXS];
        uint8_t caxs = remapped ? 0 : scamp.cfg_regs[CFG_CAXS];
        uint8_t daxs = remapped ? 0 : scamp.cfg_regs[CFG_DAXS];
        uint8_t feaxs = remapped ? 0 : scamp.cfg_regs[CFG_FEAXS];
        uint8_t emsen1 = scamp.cfg_regs[CFG_EMSEN1], emsen2 = scamp.cfg_regs[CFG_EMSEN2];
        uint32_t ems_enable = 0; /*a bit for each 16 KB from A0000h*/
        int c;

        if (emsen1 & EMSEN1_EMSENAB) {
                if (emsen1 & EMSEN1_EMSMAP) /*Axxx/Bxxx/Dxxx*/
                        ems_enable = (emsen2 & 0xf) | ((emsen1 & 0xf) << 4) | ((emsen2 & 0xf0) << 8);
                else /*Cxxx/Dxxx/Exxx*/
                        ems_enable = (emsen2 << 8) | ((emsen1 & 0xf) << 16);
        }

        /*Enabling remapping will disable all shadowing*/
        if (remapped)
                mem_remap_top_384k();

        /*A0000h and B0000h are set 32 KB at a time, but only the first 16 KB of
          each are, twice, as in the C code*/
        for (c = 0; c < 8; c++)
                shadow_control(0xa0000 + (c >> 1) * 0x8000, 0x4000, (abaxs >> (c & ~1)) & 3, ems_enable & (1 << c));
        for (c = 0; c < 4; c++)
                shadow_control(0xc0000 + c * 0x4000, 0x4000, (caxs >> (c * 2)) & 3, ems_enable & (0x100 << c));
        for (c = 0; c < 4; c++)
                shadow_control(0xd0000 + c * 0x4000, 0x4000, (daxs >> (c * 2)) & 3, ems_enable & (0x1000 << c));
        for (c = 0; c < 4; c++)
                shadow_control(0xe0000 + c * 0x4000, 0x4000, (feaxs >> (c & ~1)) & 3, ems_enable & (0x10000 << c));

        shadow_control(0xf0000, 0x8000, (feaxs >> 4) & 3, 0);
        shadow_control(0xf8000, 0x8000, (feaxs >> 6) & 3, 0);
}

/* ---- The ports ---- */

static void cfg_write(uint8_t val) {
        if (scamp.cfg_index < CFG_SLTPTR || scamp.cfg_index > CFG_LAST)
                return;
        scamp.cfg_regs[scamp.cfg_index] = val;
        switch (scamp.cfg_index) {
        case CFG_SLTPTR:
                recalc_sltptr();
                break;

        case CFG_RAMMAP:
                recalc_mappings();
                mem_mapping_disable(&ram_remapped_mapping);
                shadow_recalc();
                break;

        case CFG_EMSEN1:
        case CFG_EMSEN2:
                shadow_recalc();
                recalc_ems();
                break;

        case CFG_ABAXS:
        case CFG_CAXS:
        case CFG_DAXS:
        case CFG_FEAXS:
                shadow_recalc();
                break;
        }
}

static void scamp_write(uint16_t addr, uint8_t val, void *p) {
        switch (addr) {
        case 0x92:
                if ((mem_a20_alt ^ val) & 2) {
                        mem_a20_alt = val & 2;
                        mem_a20_recalc();
                }
                if ((~scamp.port_92 & val) & 1) {
                        softresetx86();
                        cpu_set_edx();
                }
                scamp.port_92 = val;
                break;

        case 0xe8:
                scamp.ems_index = val & 0x1f;
                scamp.ems_autoinc = val & 0x40;
                break;

        case 0xea:
                if (scamp.ems_index < EMS_REGS) {
                        scamp.ems[scamp.ems_index] = (scamp.ems[scamp.ems_index] & 0x300) | val;
                        recalc_ems();
                }
                break;
        case 0xeb:
                if (scamp.ems_index < EMS_REGS) {
                        scamp.ems[scamp.ems_index] = (scamp.ems[scamp.ems_index] & 0x0ff) | ((val & 3) << 8);
                        recalc_ems();
                }
                if (scamp.ems_autoinc)
                        scamp.ems_index = (scamp.ems_index + 1) & 0x3f;
                break;

        case 0xec:
                scamp.cfg_index = val;
                break;
        case 0xed:
                cfg_write(val);
                break;

        case 0xee:
                if (mem_a20_alt) {
                        scamp.port_92 &= ~2;
                        mem_a20_alt = 0;
                        mem_a20_recalc();
                }
                break;
        }
}

static uint8_t scamp_read(uint16_t addr, void *p) {
        uint8_t ret = 0xff;

        switch (addr) {
        case 0x92:
                ret = scamp.port_92;
                break;

        case 0xe8:
                ret = scamp.ems_index | scamp.ems_autoinc;
                break;

        case 0xea:
                if (scamp.ems_index < EMS_REGS)
                        ret = scamp.ems[scamp.ems_index] & 0xff;
                break;
        case 0xeb:
                if (scamp.ems_index < EMS_REGS)
                        ret = (scamp.ems[scamp.ems_index] >> 8) | 0xfc;
                if (scamp.ems_autoinc)
                        scamp.ems_index = (scamp.ems_index + 1) & 0x3f;
                break;

        case 0xed:
                if (scamp.cfg_index <= CFG_LAST)
                        ret = scamp.cfg_regs[scamp.cfg_index];
                break;

        case 0xee:
                if (!mem_a20_alt) {
                        scamp.port_92 |= 2;
                        mem_a20_alt = 1;
                        mem_a20_recalc();
                }
                break;

        case 0xef:
                softresetx86();
                cpu_set_edx();
                break;
        }

        return ret;
}

/*The machine starts, or is reset, with the SCAMP.*/
int metapc_chipset_start(const char *name) {
        static const uint16_t ports[][2] = {{0x92, 1}, {0xe8, 1}, {0xea, 6}, {0xf4, 2}, {0xf9, 1}, {0xfb, 1}};
        uint32_t addr = 0;
        intptr_t c;

        memset(&scamp, 0, sizeof(scamp));
        scamp.cfg_regs[CFG_ID] = ID_VL82C311;

        for (c = 0; c < NR_ELEMS(ports); c++)
                io_sethandler(ports[c][0], ports[c][1], scamp_read, NULL, NULL, scamp_write, NULL, NULL, NULL);

        /*Find best fit configuration for the requested memory size*/
        for (c = 0; c < NR_ELEMS(ram_configs) && mem_size >= ram_configs[c].size_kb; c++)
                scamp.ram_config = c;

        mem_mapping_set_handler(&ram_low_mapping, mirrored_read, NULL, NULL, mirrored_write, NULL, NULL);
        mem_mapping_disable(&ram_high_mapping);
        mem_mapping_set_addr(&ram_mid_mapping, 0xf0000, 0x10000);
        mem_mapping_set_exec(&ram_mid_mapping, ram + 0xf0000);

        for (c = 0; c < 4; c++)
                mem_mapping_disable(&bios_mapping[c]);

        for (c = 0; c < 2; c++) {
                int bank = ram_configs[scamp.ram_config].bank[c];

                mem_mapping_add(&scamp.ram_mapping[c], 0, 0, mirrored_read, NULL, NULL, mirrored_write, NULL, NULL, &ram[addr],
                                MEM_MAPPING_INTERNAL, (void *)c);
                mem_mapping_disable(&scamp.ram_mapping[c]);

                scamp.ram_phys_base[c] = addr;
                if (bank == BANK_NONE)
                        continue;
                /*as many rows as columns, of 16 bits*/
                scamp.ram_mask[c] = (1 << (dram[bank].row_shift - 1)) - 1;
                scamp.row_phys_shift[c] = dram[bank].row_shift;
                scamp.ram_interleaved[c] = dram[bank].interleaved;
                addr += dram[bank].size;
        }

        mem_set_mem_state(0xfe0000, 0x20000, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL);

        for (c = 0; c < SEGMENTS; c++) {
                mem_mapping_add(&scamp.ems_mappings[c], SEGMENT_BASE(c), 0x4000, ems_read, NULL, NULL, ems_write, NULL, NULL,
                                ram + SEGMENT_BASE(c), MEM_MAPPING_INTERNAL, (void *)c);
                scamp.mappings[c] = SEGMENT_BASE(c);
        }
        return 0;
}
