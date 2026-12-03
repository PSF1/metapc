#ifndef _CARD_BUS_H_
#define _CARD_BUS_H_

/* The bus a card is plugged into. Cards made for more than one bus (a video card sold in VLB and PCI
   versions) work as the version for the slot the machine's settings put them in. The values match
   BOARD_BUS_* of the settings (board-layout.h). */
enum {
        CARD_BUS_ISA8 = 1,
        CARD_BUS_ISA16 = 2,
        CARD_BUS_EISA = 4,
        CARD_BUS_VLB = 8,
        CARD_BUS_PCI = 0x10,
        CARD_BUS_AGP = 0x20,
        CARD_BUS_MCA = 0x40
};

/* Kinds of card, as the machine's [Slots] section names them. */
#define CARD_KIND_VIDEO "video"

/* The bus of the card of this kind: its slot's, saved by the settings as "<kind>_bus". A machine
   saved without it gets what MetaPC did before slots: PCI on a PCI board, MCA on an MCA board,
   VLB with a 486-class CPU, else 16-bit ISA. */
int card_bus(const char *kind);
static inline int card_bus_is_pci(const char *kind) { return card_bus(kind) == CARD_BUS_PCI; }
static inline int card_bus_is_vlb(const char *kind) { return card_bus(kind) == CARD_BUS_VLB; }

#endif /* _CARD_BUS_H_ */
