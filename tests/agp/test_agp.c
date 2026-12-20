/* AGP on the chipsets that have it (src/bus/pci.c, src/bus/agp.c, src/models/i440bx.c and
   src/models/mvp3.c): the bus behind the PCI-to-AGP bridge, where the card in the AGP slot is;
   the bridge and the host bridge as a BIOS and an AGP driver see them through configuration
   cycles; the aperture and its remapping table; and the AGP capability of a card. */

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "io.h"
#include "mem.h"
#include "pic.h"
#include "x86.h"

#include "agp.h"
#include "i440bx.h"
#include "mvp3.h"
#include "pci.h"
#include "vid_voodoo_agp.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

/* ------------------------------------------------------------ stand-ins */

void pclog(const char *format, ...) {}
void warning(const char *format, ...) {}
char *current_device_name;
int PCI;
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX]; /*the CPU's variables, cpu_cur_status among them (cpu_ctx.h)*/
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
void (*smram_enable)(void);
void (*smram_disable)(void);

static int irq_raised;
void picint(uint16_t num) { irq_raised |= num; }
void picintc(uint16_t num) { irq_raised &= ~num; }

/* Ports 0CF8h-0CFFh, as pci_init asks for them. */
static void (*cf8_write)(uint16_t port, uint32_t val, void *p);
static void (*cfc_write)(uint16_t port, uint8_t val, void *p);
static uint8_t (*cfc_read)(uint16_t port, void *p);

void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv) {
        if (base == 0xcf8 && outl)
                cf8_write = outl;
        if (base == 0xcfc) {
                cfc_write = outb;
                cfc_read = inb;
        }
}
void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv), void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv) {}

void mem_set_mem_state(uint32_t base, uint32_t size, int state) {}
void flushmmucache_nopc() {}

/* System RAM: 4 MB. */
#define RAM_SIZE (4 << 20)
static uint8_t test_ram[RAM_SIZE];
uint8_t *ram = test_ram;
int mem_size = RAM_SIZE / 1024;
/* The CPU's memory paths used: agp_dma_* must not use them (they are not thread safe). */
static int phys_reads;

uint8_t mem_readb_phys(uint32_t addr) {
        phys_reads++;
        return addr < RAM_SIZE ? test_ram[addr] : 0xff;
}
uint16_t mem_readw_phys(uint32_t addr) { return mem_readb_phys(addr) | (mem_readb_phys(addr + 1) << 8); }
uint32_t mem_readl_phys(uint32_t addr) { return mem_readw_phys(addr) | ((uint32_t)mem_readw_phys(addr + 2) << 16); }
void mem_writeb_phys(uint32_t addr, uint8_t val) {
        if (addr < RAM_SIZE)
                test_ram[addr] = val;
}
void mem_writew_phys(uint32_t addr, uint16_t val) {
        mem_writeb_phys(addr, val);
        mem_writeb_phys(addr + 1, val >> 8);
}
void mem_writel_phys(uint32_t addr, uint32_t val) {
        mem_writew_phys(addr, val);
        mem_writew_phys(addr + 2, val >> 16);
}

/* The memory mappings added: the CPU's accesses go to the last enabled one that holds the address. */
#define MAPPINGS_MAX 8
static mem_mapping_t *mappings[MAPPINGS_MAX];
static int mappings_n;

void mem_mapping_add(mem_mapping_t *mapping, uint32_t base, uint32_t size, uint8_t (*read_b)(uint32_t addr, void *p),
                     uint16_t (*read_w)(uint32_t addr, void *p), uint32_t (*read_l)(uint32_t addr, void *p),
                     void (*write_b)(uint32_t addr, uint8_t val, void *p), void (*write_w)(uint32_t addr, uint16_t val, void *p),
                     void (*write_l)(uint32_t addr, uint32_t val, void *p), uint8_t *exec, uint32_t flags, void *p) {
        mapping->enable = size != 0;
        mapping->base = base;
        mapping->size = size;
        mapping->read_b = read_b;
        mapping->read_w = read_w;
        mapping->read_l = read_l;
        mapping->write_b = write_b;
        mapping->write_w = write_w;
        mapping->write_l = write_l;
        mapping->exec = exec;
        mapping->flags = flags;
        mapping->p = p;
        if (mappings_n < MAPPINGS_MAX)
                mappings[mappings_n++] = mapping;
}
void mem_mapping_set_addr(mem_mapping_t *mapping, uint32_t base, uint32_t size) {
        mapping->enable = 1;
        mapping->base = base;
        mapping->size = size;
}
void mem_mapping_disable(mem_mapping_t *mapping) { mapping->enable = 0; }
void mem_mapping_enable(mem_mapping_t *mapping) { mapping->enable = 1; }

static mem_mapping_t *mapping_at(uint32_t addr) {
        for (int i = mappings_n - 1; i >= 0; i--)
                if (mappings[i]->enable && addr >= mappings[i]->base && addr - mappings[i]->base < mappings[i]->size)
                        return mappings[i];
        return NULL;
}
static uint32_t cpu_readl(uint32_t addr) {
        mem_mapping_t *m = mapping_at(addr);
        return m ? m->read_l(addr, m->p) : 0xffffffff;
}
static uint8_t cpu_readb(uint32_t addr) {
        mem_mapping_t *m = mapping_at(addr);
        return m ? m->read_b(addr, m->p) : 0xff;
}
static void cpu_writel(uint32_t addr, uint32_t val) {
        mem_mapping_t *m = mapping_at(addr);
        if (m)
                m->write_l(addr, val, m->p);
}

/* ------------------------------------------------------------ configuration cycles */

static void cf8(int bus, int dev, int func, int reg) {
        cf8_write(0xcf8, 0x80000000 | (bus << 16) | (dev << 11) | (func << 8) | (reg & 0xfc), NULL);
}
static uint8_t cfg_readb(int bus, int dev, int func, int reg) {
        cf8(bus, dev, func, reg);
        return cfc_read(0xcfc + (reg & 3), NULL);
}
static void cfg_writeb(int bus, int dev, int func, int reg, uint8_t val) {
        cf8(bus, dev, func, reg);
        cfc_write(0xcfc + (reg & 3), val, NULL);
}
static uint16_t cfg_readw(int bus, int dev, int func, int reg) {
        return cfg_readb(bus, dev, func, reg) | (cfg_readb(bus, dev, func, reg + 1) << 8);
}
static uint32_t cfg_readl(int bus, int dev, int func, int reg) {
        return cfg_readw(bus, dev, func, reg) | ((uint32_t)cfg_readw(bus, dev, func, reg + 2) << 16);
}
static void cfg_writel(int bus, int dev, int func, int reg, uint32_t val) {
        for (int i = 0; i < 4; i++)
                cfg_writeb(bus, dev, func, reg + i, val >> (8 * i));
}

/* A card for the AGP slot: its configuration space is 256 bytes of RAM, ID 1234h:5678h. */
static uint8_t card_regs[256];
static uint8_t card_read(int func, int addr, void *priv) { return func ? 0xff : card_regs[addr]; }
static void card_write(int func, int addr, uint8_t val, void *priv) {
        if (!func && addr >= 0x10)
                card_regs[addr] = val;
}

/* A board with the chipset, an AGP slot or not, and a card in that slot or not. */
static void board_with(void (*chipset_init)(void), int agp_slot, int card) {
        mappings_n = 0;
        memset(test_ram, 0, sizeof(test_ram));
        memset(card_regs, 0, sizeof(card_regs));
        card_regs[0] = 0x34;
        card_regs[1] = 0x12;
        card_regs[2] = 0x78;
        card_regs[3] = 0x56;
        pci_init(PCI_CONFIG_TYPE_1);
        pci_slot(8);
        if (agp_slot)
                pci_agp_slot();
        chipset_init();
        if (agp_slot && card)
                CHECK(pci_add_agp(card_read, card_write, NULL) == PCI_AGP_CARD, "the card is not in the AGP slot");
}
static void board(void (*chipset_init)(void), int agp_slot) { board_with(chipset_init, agp_slot, 1); }

/* ------------------------------------------------------------ tests */

/* The card in the AGP slot is device 0 of the bus behind the bridge (bus 0, device 1), seen once
   the BIOS has given that bus its number; nothing else is on that bus or past it. */
static void test_bus_behind_bridge(void (*chipset_init)(void), const char *name) {
        board(chipset_init, 1);
        CHECK(cfg_readl(1, 0, 0, 0) == 0xffffffff, "%s: bus 1 answers before the bridge has a bus number", name);

        cfg_writeb(0, 1, 0, 0x18, 0); /*primary*/
        cfg_writeb(0, 1, 0, 0x19, 1); /*secondary*/
        cfg_writeb(0, 1, 0, 0x1a, 1); /*subordinate*/
        CHECK(cfg_readb(0, 1, 0, 0x19) == 1 && cfg_readb(0, 1, 0, 0x1a) == 1, "%s: bus numbers %d %d", name,
              cfg_readb(0, 1, 0, 0x19), cfg_readb(0, 1, 0, 0x1a));
        CHECK(cfg_readl(1, 0, 0, 0) == 0x56781234, "%s: card on bus 1 reads %08x", name, cfg_readl(1, 0, 0, 0));
        CHECK(cfg_readl(1, 1, 0, 0) == 0xffffffff, "%s: a device 1 answers on bus 1", name);
        CHECK(cfg_readl(1, 0, 1, 0) == 0x56781234 || cfg_readl(1, 0, 1, 0) == 0xffffffff, "%s: function 1", name);
        CHECK(cfg_readl(2, 0, 0, 0) == 0xffffffff, "%s: bus 2 answers", name);
        CHECK(cfg_readl(0, 0, 0, 0) != 0xffffffff, "%s: the host bridge is gone", name);

        cfg_writel(1, 0, 0, 0x10, 0xe8000000);
        CHECK(card_regs[0x13] == 0xe8, "%s: a write to the card does not reach it", name);

        /* The BIOS moves the bus. */
        cfg_writeb(0, 1, 0, 0x19, 2);
        cfg_writeb(0, 1, 0, 0x1a, 2);
        CHECK(cfg_readl(1, 0, 0, 0) == 0xffffffff, "%s: the card stays on bus 1", name);
        CHECK(cfg_readl(2, 0, 0, 0) == 0x56781234, "%s: the card is not on bus 2", name);

        /* A board without a card: the bridge is there, the bus behind it empty. */
        CHECK(pci_agp_slot_used(), "%s: the AGP slot is not in use", name);
        board_with(chipset_init, 0, 0);
        CHECK(pci_add_agp(card_read, card_write, NULL) == -1, "%s: an AGP card fits a board without AGP slot", name);
        CHECK(!pci_agp_slot_used(), "%s: a board without AGP slot has its slot in use", name);
        board_with(chipset_init, 1, 0);
        CHECK(!pci_agp_slot_used(), "%s: an empty AGP slot is in use", name);
        cfg_writeb(0, 1, 0, 0x19, 1);
        cfg_writeb(0, 1, 0, 0x1a, 1);
        CHECK(cfg_readl(1, 0, 0, 0) == 0xffffffff, "%s: an empty AGP slot answers", name);
}

/* The AGP slot's INTA goes to an interrupt line as the board routes it, apart from bus 0's device 0. */
static void test_agp_irq(void) {
        board(i440bx_init, 1);
        pci_set_irq_routing(PCI_INTA, 11);
        pci_set_irq_routing(PCI_INTB, 10);
        pci_set_card_routing(PCI_AGP_CARD, PCI_INTA);
        irq_raised = 0;
        pci_set_irq(PCI_AGP_CARD, PCI_INTA);
        CHECK(irq_raised == (1 << 11), "AGP INTA raised %04x", irq_raised);
        pci_clear_irq(PCI_AGP_CARD, PCI_INTA);
        CHECK(irq_raised == 0, "AGP INTA not cleared: %04x", irq_raised);
        pci_set_irq(0, PCI_INTA);
        CHECK(irq_raised == 0, "device 0 of bus 0 shares the AGP slot's routing");
}

/* The bridge's own header: a type 1 header with the windows a BIOS programs. */
static void test_bridge_header(void (*chipset_init)(void), const char *name, uint32_t id) {
        board(chipset_init, 1);
        CHECK(cfg_readl(0, 1, 0, 0) == id, "%s: bridge ID %08x, not %08x", name, cfg_readl(0, 1, 0, 0), id);
        CHECK((cfg_readl(0, 1, 0, 8) >> 8) == 0x060400, "%s: bridge class %06x", name, cfg_readl(0, 1, 0, 8) >> 8);
        CHECK((cfg_readb(0, 1, 0, 0x0e) & 0x7f) == 1, "%s: bridge header type %02x", name, cfg_readb(0, 1, 0, 0x0e));
        CHECK(cfg_readb(0, 0, 0, 0x0e) == 0, "%s: the host bridge says it has more functions", name);
        CHECK(cfg_readl(0, 0, 1, 0) == 0xffffffff, "%s: the host bridge has a function 1", name);

        cfg_writeb(0, 1, 0, 0x20, 0x00);
        cfg_writeb(0, 1, 0, 0x21, 0xe0);
        cfg_writeb(0, 1, 0, 0x22, 0x00);
        cfg_writeb(0, 1, 0, 0x23, 0xe1);
        CHECK(cfg_readw(0, 1, 0, 0x20) == 0xe000 && cfg_readw(0, 1, 0, 0x22) == 0xe100, "%s: memory window %04x-%04x", name,
              cfg_readw(0, 1, 0, 0x20), cfg_readw(0, 1, 0, 0x22));
        cfg_writeb(0, 1, 0, 0x1c, 0xd0);
        cfg_writeb(0, 1, 0, 0x1d, 0xd0);
        CHECK(cfg_readb(0, 1, 0, 0x1c) == 0xd0 && cfg_readb(0, 1, 0, 0x1d) == 0xd0, "%s: I/O window", name);
        cfg_writeb(0, 1, 0, 0x3e, 0x08);
        CHECK(cfg_readb(0, 1, 0, 0x3e) & 0x08, "%s: VGA enable does not stick", name);
        cfg_writeb(0, 1, 0, 0x04, 0x07);
        CHECK((cfg_readb(0, 1, 0, 0x04) & 0x07) == 0x07, "%s: bridge command %02x", name, cfg_readb(0, 1, 0, 0x04));
        cfg_writel(0, 1, 0, 0, 0);
        CHECK(cfg_readl(0, 1, 0, 0) == id, "%s: bridge ID is writable", name);
}

/* The host bridge's AGP capability, found the way a driver finds it. */
static void test_host_capability(void (*chipset_init)(void), const char *name) {
        board(chipset_init, 1);
        CHECK(cfg_readw(0, 0, 0, 0x06) & 0x10, "%s: host bridge status has no capability list", name);
        int ptr = cfg_readb(0, 0, 0, 0x34), found = 0;
        for (int i = 0; ptr && i < 16; i++) {
                if (cfg_readb(0, 0, 0, ptr) == AGP_CAP_ID) {
                        found = ptr;
                        break;
                }
                ptr = cfg_readb(0, 0, 0, ptr + 1);
        }
        CHECK(found, "%s: no AGP capability", name);
        if (!found)
                return;
        CHECK(cfg_readb(0, 0, 0, found + 2) == 0x10, "%s: AGP revision %02x", name, cfg_readb(0, 0, 0, found + 2));
        uint32_t status = cfg_readl(0, 0, 0, found + 4);
        CHECK((status & 3) == 3, "%s: AGP status %08x lacks 1x and 2x", name, status);
        cfg_writel(0, 0, 0, found + 8, AGP_COMMAND_AGP_ENABLE | 2);
        CHECK((cfg_readl(0, 0, 0, found + 8) & 0x307) == (AGP_COMMAND_AGP_ENABLE | 2), "%s: AGP command %08x", name,
              cfg_readl(0, 0, 0, found + 8));
        cfg_writel(0, 0, 0, found + 4, 0);
        CHECK(cfg_readl(0, 0, 0, found + 4) == status, "%s: AGP status is writable", name);
}

/* The aperture base: a prefetchable memory BAR whose size the aperture size register sets. */
static void aperture_bar(const char *name, int apsize_reg, uint8_t apsize, uint32_t size) {
        cfg_writeb(0, 0, 0, apsize_reg, apsize);
        cfg_writel(0, 0, 0, 0x10, 0xffffffff);
        uint32_t bar = cfg_readl(0, 0, 0, 0x10);
        CHECK(bar == ((~(size - 1)) | 8), "%s: APSIZE %02x: BAR reads %08x, not %08x", name, apsize, bar, (~(size - 1)) | 8);
}

static void test_aperture_size(void) {
        board(i440bx_init, 1);
        aperture_bar("i440BX", 0xb4, 0x3f, 4 << 20);
        aperture_bar("i440BX", 0xb4, 0x3c, 16 << 20);
        aperture_bar("i440BX", 0xb4, 0x30, 64 << 20);
        aperture_bar("i440BX", 0xb4, 0x00, 256 << 20);
        board(mvp3_init, 1);
        aperture_bar("MVP3", 0x84, 0xfc, 4 << 20);
        aperture_bar("MVP3", 0x84, 0xf0, 16 << 20);
        aperture_bar("MVP3", 0x84, 0x80, 128 << 20);
        aperture_bar("MVP3", 0x84, 0x00, 256 << 20);
}

/* The CPU reads and writes RAM through the aperture, page by page as the table says. */
static void test_gart(void (*chipset_init)(void), const char *name, int apsize_reg, uint8_t apsize, int table_reg,
                      uint32_t valid) {
        board(chipset_init, 1);
        uint32_t table = 0x100000;
        /* Page 0 of the aperture is RAM 200000h, page 1 is 3FF000h, page 2 has no entry. */
        test_ram[table + 0] = 0x00 | valid;
        test_ram[table + 1] = 0x00;
        test_ram[table + 2] = 0x20;
        test_ram[table + 3] = 0x00;
        test_ram[table + 4] = 0x00 | valid;
        test_ram[table + 5] = 0xf0;
        test_ram[table + 6] = 0x3f;
        test_ram[table + 7] = 0x00;
        test_ram[0x200004] = 0x11;
        test_ram[0x200005] = 0x22;
        test_ram[0x200006] = 0x33;
        test_ram[0x200007] = 0x44;

        cfg_writeb(0, 0, 0, apsize_reg, apsize);
        cfg_writel(0, 0, 0, 0x10, 0xe0000000);
        cfg_writel(0, 0, 0, table_reg, table);
        cfg_writeb(0, 0, 0, 0x04, cfg_readb(0, 0, 0, 0x04) | 0x02);

        CHECK(cpu_readl(0xe0000004) == 0x44332211, "%s: aperture page 0 reads %08x", name, cpu_readl(0xe0000004));
        CHECK(agp_gart_translate(0xe0001010) == 0x3ff010, "%s: page 1 is at %08x", name, agp_gart_translate(0xe0001010));
        cpu_writel(0xe0001ffc, 0xcafef00d);
        CHECK(mem_readl_phys(0x3ffffc) == 0xcafef00d, "%s: aperture write reached %08x", name, mem_readl_phys(0x3ffffc));
        if (valid) {
                CHECK(agp_gart_translate(0xe0002000) == AGP_GART_UNMAPPED, "%s: page 2 has no valid entry but maps to %08x",
                      name, agp_gart_translate(0xe0002000));
                CHECK(cpu_readb(0xe0002000) == 0xff, "%s: a page with no entry reads %02x", name, cpu_readb(0xe0002000));
        }
        CHECK(agp_gart_translate(0xdffff000) == AGP_GART_UNMAPPED, "%s: below the aperture maps", name);
        CHECK(agp_gart_translate(0xe0000000 + (4 << 20)) == AGP_GART_UNMAPPED, "%s: past the aperture maps", name);

        /* The table is read when the aperture is used, so a driver can change it at any time. */
        test_ram[table + 2] = 0x30;
        CHECK(agp_gart_translate(0xe0000000) == 0x300000, "%s: changed entry gives %08x", name, agp_gart_translate(0xe0000000));

        /* The aperture moves with its BAR. */
        cfg_writel(0, 0, 0, 0x10, 0xd0000000);
        CHECK(agp_gart_translate(0xd0001000) == 0x3ff000, "%s: moved aperture gives %08x", name, agp_gart_translate(0xd0001000));
        CHECK(mapping_at(0xe0000000) == NULL, "%s: the old aperture is still mapped", name);
}

/* The card's own threads (its command FIFO) read AGP memory with agp_dma_readb/l: RAM, and the
   aperture through the table, without the CPU's memory paths, which fill in the CPU's page lookups
   and are not thread safe. */
static void test_agp_dma_read(void) {
        board(i440bx_init, 1);
        uint32_t table = 0x100000;
        test_ram[table + 0] = 0x01; /* page 0 of the aperture: RAM 2FF000h */
        test_ram[table + 1] = 0xf0;
        test_ram[table + 2] = 0x2f;
        test_ram[table + 3] = 0x00;
        test_ram[table + 4] = 0x01; /* page 1: RAM 120000h */
        test_ram[table + 5] = 0x00;
        test_ram[table + 6] = 0x12;
        test_ram[table + 7] = 0x00;
        test_ram[0x2ffffe] = 0xa0; /* across the end of page 0 */
        test_ram[0x2fffff] = 0xa1;
        test_ram[0x120000] = 0xa2;
        test_ram[0x120001] = 0xa3;
        test_ram[0x5000] = 0x78;
        test_ram[0x5001] = 0x56;
        test_ram[0x5002] = 0x34;
        test_ram[0x5003] = 0x12;
        cfg_writeb(0, 0, 0, 0xb4, 0x3f);
        cfg_writel(0, 0, 0, 0x10, 0xe0000000);
        cfg_writel(0, 0, 0, 0xb8, table);
        cfg_writeb(0, 0, 0, 0x04, cfg_readb(0, 0, 0, 0x04) | 0x02);

        phys_reads = 0;
        CHECK(agp_dma_readl(0x5000) == 0x12345678, "agp_dma_readl of RAM gives %08x", agp_dma_readl(0x5000));
        CHECK(agp_dma_readb(0x5002) == 0x34, "agp_dma_readb of RAM gives %02x", agp_dma_readb(0x5002));
        CHECK(agp_dma_readl(0xe0000ffe) == 0xa3a2a1a0, "agp_dma_readl across aperture pages gives %08x",
              agp_dma_readl(0xe0000ffe));
        CHECK(agp_dma_readb(0xe0001001) == 0xa3, "agp_dma_readb in aperture page 1 gives %02x", agp_dma_readb(0xe0001001));
        CHECK(agp_dma_readl(0xe0002000) == 0xffffffff, "a page with no entry gives %08x", agp_dma_readl(0xe0002000));
        CHECK(agp_dma_readl(RAM_SIZE) == 0xffffffff, "past the end of RAM gives %08x", agp_dma_readl(RAM_SIZE));
        CHECK(agp_dma_readl(RAM_SIZE - 2) == 0xffff0000, "the end of RAM gives %08x", agp_dma_readl(RAM_SIZE - 2));
        CHECK(phys_reads == 0, "agp_dma_* went through the CPU's memory paths %d times", phys_reads);
}

/* On the i440BX, the aperture is decoded only with the host bridge's memory access enable bit set,
   and AGP_DIS (register 7Ah, bit 1) takes the bridge away. */
static void test_i440bx_switches(void) {
        board(i440bx_init, 1);
        CHECK(cfg_readl(0, 0, 0, 0) == 0x71908086, "i440BX host bridge ID %08x", cfg_readl(0, 0, 0, 0));
        cfg_writeb(0, 0, 0, 0xb4, 0x3f);
        cfg_writel(0, 0, 0, 0x10, 0xe0000000);
        cfg_writeb(0, 0, 0, 0x04, 0x04);
        CHECK(mapping_at(0xe0000000) == NULL, "i440BX aperture decoded without MAE");
        cfg_writeb(0, 0, 0, 0x04, 0x06);
        CHECK(mapping_at(0xe0000000) != NULL, "i440BX aperture not decoded with MAE");

        cfg_writeb(0, 0, 0, 0x7a, cfg_readb(0, 0, 0, 0x7a) | 0x02);
        CHECK(cfg_readl(0, 1, 0, 0) == 0xffffffff, "i440BX bridge still there with AGP_DIS");
        CHECK(cfg_readl(0, 0, 0, 0) == 0x71928086, "i440BX ID with AGP_DIS is %08x", cfg_readl(0, 0, 0, 0));
        cfg_writeb(0, 0, 0, 0x7a, cfg_readb(0, 0, 0, 0x7a) & ~0x02);
        CHECK(cfg_readl(0, 1, 0, 0) == 0x71918086, "i440BX bridge not back without AGP_DIS");
}

static void test_mvp3_ids(void) {
        board(mvp3_init, 1);
        CHECK(cfg_readl(0, 0, 0, 0) == 0x05981106, "MVP3 host bridge ID %08x", cfg_readl(0, 0, 0, 0));
}

/* A card's AGP capability block. */
static void test_card_capability(void) {
        agp_cap_t cap = {AGP_STATUS_RQ(8) | AGP_STATUS_RATE_1X | AGP_STATUS_RATE_2X, 0};
        CHECK(agp_cap_read(&cap, 0, 0x60) == AGP_CAP_ID, "capability ID");
        CHECK(agp_cap_read(&cap, 1, 0x60) == 0x60, "next capability");
        CHECK(agp_cap_read(&cap, 2, 0) == 0x10, "revision");
        CHECK(agp_cap_read(&cap, 4, 0) == 0x03 && agp_cap_read(&cap, 7, 0) == 0x07, "status %02x %02x", agp_cap_read(&cap, 4, 0),
              agp_cap_read(&cap, 7, 0));
        for (int i = 0; i < 4; i++)
                agp_cap_write(&cap, 8 + i, 0xff);
        CHECK(cap.command == 0xff000307, "command %08x", cap.command);
        agp_cap_write(&cap, 4, 0);
        CHECK(cap.status == (AGP_STATUS_RQ(8) | 3), "status is writable");
        CHECK(agp_cap_read(&cap, 9, 0) == 0x03, "command byte 1 reads %02x", agp_cap_read(&cap, 9, 0));
}

/* The Banshee/Voodoo3 command FIFO in AGP memory: JMP AGP and packet type 6 (3dfx Avenger
   specification, revision 1.0, sections 12.1.3 and 12.1.9). */
static void test_cmdfifo_jmp_agp(void) {
        /* Address bits 24:2 in header bits 28:6, function 100b in bits 5:3, packet type 0. */
        uint32_t target = 0x0abcdef0;
        uint32_t header = (((target >> 2) & 0x7fffff) << 6) | (4 << 3);
        uint32_t word1 = target >> 25;
        CHECK(voodoo_cmdfifo_jmp_agp(header, word1) == target, "JMP AGP to %08x", voodoo_cmdfifo_jmp_agp(header, word1));
        CHECK(voodoo_cmdfifo_jmp_agp(0xe0000000 | header, 0xfffff800 | word1) == target, "reserved bits taken: %08x",
              voodoo_cmdfifo_jmp_agp(0xe0000000 | header, 0xfffff800 | word1));
        CHECK(voodoo_cmdfifo_jmp_agp((0x7fffff << 6) | (4 << 3), 0x7f) == 0xfffffffc, "the highest address");
}

struct move_row {
        uint32_t src, dst, len;
};
static struct move_row rows[8];
static int rows_n;
static void move_copy(void *ctx, uint32_t src, uint32_t dst, uint32_t len) {
        if (rows_n < 8)
                rows[rows_n] = (struct move_row){src, dst, len};
        rows_n++;
}

static void test_agp_move(void) {
        /* 1000 bytes into the 3D LFB, rows of 38 quadwords (304 bytes) 512 quadwords (4096 bytes) apart in
           AGP memory, 640 bytes apart in the frame buffer. */
        uint32_t header = (1000 << 5) | (2 << 3) | 6;
        uint32_t words[4] = {0xe0100000, (0x5u << 28) | (512 << 14) | 38, 0xfc123456, 0xffff8000 | 640};
        voodoo_agp_move_t move;
        voodoo_agp_move_decode(header, words, &move);
        CHECK(move.bytes == 1000 && move.space == 2, "bytes %u space %d", move.bytes, move.space);
        CHECK(move.agp_addr == 0xe0100000 && move.agp_high == 5, "AGP address %x:%08x", move.agp_high, move.agp_addr);
        CHECK(move.agp_stride == 512 && move.width == 38, "AGP stride %u width %u", move.agp_stride, move.width);
        CHECK(move.fb_offset == 0x0123456 && move.fb_stride == 640, "frame buffer %08x stride %u", move.fb_offset,
              move.fb_stride);

        rows_n = 0;
        voodoo_agp_move_rows(&move, move_copy, NULL);
        CHECK(rows_n == 4, "%d rows", rows_n);
        CHECK(rows[0].src == 0xe0100000 && rows[0].dst == 0x123456 && rows[0].len == 304, "row 0: %u bytes", rows[0].len);
        CHECK(rows[1].src == 0xe0101000 && rows[1].dst == 0x123456 + 640 && rows[1].len == 304, "row 1");
        CHECK(rows[3].src == 0xe0103000 && rows[3].dst == 0x123456 + 3 * 640 && rows[3].len == 88, "row 3: %08x %08x %u",
              rows[3].src, rows[3].dst, rows[3].len);

        /* Width 0: one row. */
        move.width = 0;
        rows_n = 0;
        voodoo_agp_move_rows(&move, move_copy, NULL);
        CHECK(rows_n == 1 && rows[0].len == 1000, "width 0 gives %d rows", rows_n);
        /* Nothing to move. */
        move.bytes = 0;
        rows_n = 0;
        voodoo_agp_move_rows(&move, move_copy, NULL);
        CHECK(rows_n == 0, "an empty move copies");

        /* The same move from the AGP transfer registers: agpReqSize keeps bits 19:0, agpMoveCMD gives the
           space in bits 4:3. */
        voodoo_agp_move_t regs;
        voodoo_agp_move_from_regs(0xfff00000 | 1000, 0xe0100000, (0x5u << 28) | (512 << 14) | 38, 0xfc123456,
                                  0xffff8000 | 640, (3 << 3) | 0x20, &regs);
        CHECK(regs.bytes == 1000 && regs.space == 3, "registers: bytes %u space %d", regs.bytes, regs.space);
        CHECK(regs.agp_addr == 0xe0100000 && regs.agp_high == 5 && regs.agp_stride == 512 && regs.width == 38,
              "registers: source");
        CHECK(regs.fb_offset == 0x123456 && regs.fb_stride == 640, "registers: destination");
}

int main(void) {
        test_bus_behind_bridge(i440bx_init, "i440BX");
        test_bus_behind_bridge(mvp3_init, "MVP3");
        test_agp_irq();
        test_bridge_header(i440bx_init, "i440BX", 0x71918086);
        test_bridge_header(mvp3_init, "MVP3", 0x85981106);
        test_host_capability(i440bx_init, "i440BX");
        test_host_capability(mvp3_init, "MVP3");
        test_aperture_size();
        test_gart(i440bx_init, "i440BX", 0xb4, 0x3f, 0xb8, 1);
        test_gart(mvp3_init, "MVP3", 0x84, 0xfc, 0x88, 0);
        test_agp_dma_read();
        test_i440bx_switches();
        test_mvp3_ids();
        test_card_capability();
        test_cmdfifo_jmp_agp();
        test_agp_move();

        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "AGP: all tests passed\n");
        return 0;
}
