#ifndef _AGP_H_
#define _AGP_H_

#include <stdint.h>

/* AGP: the graphics aperture the chipset's host bridge decodes, and the graphics address remapping
   table (GART, also called GATT) that turns each 4 KB page of the aperture into a page of system
   RAM. The card in the AGP slot itself is a PCI device on the bus behind the chipset's PCI-to-AGP
   bridge (pci_add_agp, pci.h). */

/* Starts the aperture, closed, for a chipset whose table entries are valid only when they have
   the bits of valid_mask set (0: every entry is valid). */
void agp_gart_init(uint32_t valid_mask);
/* Opens the aperture at base, size bytes, when open is non-zero and base and size are not 0;
   closes it otherwise. */
void agp_gart_set_aperture(uint32_t base, uint32_t size, int open);
/* The table: one 32-bit entry per page of the aperture, in RAM at base (4 KB aligned); 0 = none. */
void agp_gart_set_table(uint32_t base);
/* The system RAM address an aperture address stands for, or AGP_GART_UNMAPPED when the address
   is outside the open aperture or its page has no valid entry. */
uint32_t agp_gart_translate(uint32_t addr);
#define AGP_GART_UNMAPPED 0xffffffff

/* What a card reads from AGP memory: system RAM, or the aperture through the table (FFh where
   nothing is). Unlike mem_read*_phys these are safe on the card's own threads (a command FIFO):
   they read RAM directly and leave the CPU's page lookups alone. */
uint8_t agp_dma_readb(uint32_t addr);
uint32_t agp_dma_readl(uint32_t addr);

/* The AGP capability a card on the AGP bus has in its PCI configuration space: a block of 12
   bytes (ID 02h, the next capability, the revision, AGP status, AGP command). */
#define AGP_CAP_ID 0x02
#define AGP_CAP_SIZE 12

/* AGP status bits. */
#define AGP_STATUS_RATE_1X 0x00000001
#define AGP_STATUS_RATE_2X 0x00000002
#define AGP_STATUS_SBA 0x00000200
#define AGP_STATUS_RQ(n) ((uint32_t)((n)-1) << 24)
/* AGP command bits. */
#define AGP_COMMAND_AGP_ENABLE 0x00000100
#define AGP_COMMAND_SBA_ENABLE 0x00000200

typedef struct agp_cap_t {
        uint32_t status;
        uint32_t command;
} agp_cap_t;

/* A byte of the capability block (offset 0 to AGP_CAP_SIZE - 1), whose next capability is at next
   (0: the last one). */
uint8_t agp_cap_read(const agp_cap_t *cap, int offset, uint8_t next);
/* A write to the block: only the command's request depth, sideband, enable and rate bits change. */
void agp_cap_write(agp_cap_t *cap, int offset, uint8_t val);

#endif /* _AGP_H_ */
