#ifndef _BOARD_LAYOUT_H_
#define _BOARD_LAYOUT_H_

/* The expansion slots of a motherboard and the cards that go in them. This is plain C++ with no
   emulator or wxWidgets state, so the unit tests (tests/board) check it on its own: the
   configuration dialog fills in the boards and cards from the emulator's tables. */

#include <string>
#include <vector>

/* Slot types, and as a mask, the buses a card was made for. */
enum {
        BOARD_BUS_ISA8 = 1,
        BOARD_BUS_ISA16 = 2,
        BOARD_BUS_EISA = 4,
        BOARD_BUS_VLB = 8,
        BOARD_BUS_PCI = 0x10,
        BOARD_BUS_AGP = 0x20,
        BOARD_BUS_MCA = 0x40
};

/* What the emulator says about a model, for its default slots. */
struct BoardClass {
        bool at;  /* has a 16-bit (AT) bus */
        bool pci;
        bool mca;
        bool i486; /* a 486 or later board without PCI: those mostly had VESA local bus slots */
};

struct BoardLayout {
        std::vector<int> slots; /* one BOARD_BUS_* per slot, in the order the board numbers them */
        bool known;             /* the real board's slots, not a guess for its kind of board */
        /* The board itself has no slots: it plugs into a passive backplane (a single board computer) or
           takes a riser card (LPX, NLX), and those have them, as many as the one chosen. The buses its
           connector carries (BOARD_BUS_ISA8, _ISA16, _PCI), or 0 for a board with slots of its own. */
        int backplane = 0;
};

/* Short name of a slot type: "ISA8", "PCI"... */
const char *board_bus_name(int bus);
/* The slot type a short name stands for (as board_bus_name gives, in any case), or 0. */
int board_bus_from_name(const std::string &name);
/* "ISA16 - Slot 2": slot index counted from 0. */
std::string board_slot_label(const BoardLayout &layout, int index);

/* The slots of a known emulated model, by its internal name, or a guess for its kind of board. */
BoardLayout board_layout_for_model(const char *internal_name, const BoardClass &cls);
/* The slots of a board as The Retro Web lists them ("4x 32-bit PCI", "1x 16-bit ISA"...). Slot types
   MetaPC has no cards for (PCI Express, CNR...) are left out. known is false if no slot was found.
   A board for a backplane or a riser card lists its connector there ("1x PICMG 1.0 (PCI/ISA)",
   "1x PISA", or "1x 16-bit ISA" on a "Single Board Computer"): it gets usual slots for one. */
BoardLayout board_layout_from_trw(const std::vector<std::string> &slot_lines, const std::string &form_factor = "");

/* The most slots of a bus (BOARD_BUS_PCI, or ISA: BOARD_BUS_ISA8 or _ISA16) the backplane of this
   layout can have on a model: PCI ones, those the emulated board has. 0 without a backplane. */
int board_backplane_max(const BoardLayout &layout, int bus, const char *internal_name, const BoardClass &cls);
/* How many slots of a bus a layout has; ISA counts the 8 and 16-bit ones together. */
int board_slot_count(const BoardLayout &layout, int bus);
/* The layout with so many ISA and PCI slots on its backplane, within what the model takes. */
BoardLayout board_backplane_layout(const BoardLayout &layout, int isa, int pci, const char *internal_name, const BoardClass &cls);
/* Where a slot of a layout is in another: the same one counting those of its bus, or -1. */
int board_slot_moved(const BoardLayout &from, int slot, const BoardLayout &to);
/* A layout as stored in a machine's configuration ("isa16,isa16,pci") and back. */
std::string board_layout_to_string(const BoardLayout &layout);
BoardLayout board_layout_from_string(const std::string &text);

/* The buses a card was made for, by its device name, if MetaPC knows them; else 0. */
int board_card_known_buses(const char *device_name);
/* The buses of a card from what the emulator says about its device: the real card's buses when
   known, else its device flags (pci, mca, at: a 16-bit ISA card; none: an 8-bit ISA card). */
int board_card_buses(const char *device_name, bool pci, bool mca, bool at);
/* Whether a 16-bit ISA card is known not to work in an 8-bit slot. */
bool board_card_needs_16bit(const char *device_name);

/* Whether a card made for these buses goes in a slot of this type on a board of this class.
   An ISA card fits any slot that carries the ISA bus (ISA, EISA, VLB); a 16-bit card also fits an
   8-bit slot of an AT board, unless needs_16bit. */
bool board_card_fits(int card_buses, bool needs_16bit, int slot_bus, const BoardClass &cls);

/* The bus a card works on in a slot it fits: the slot's own if the card was made for it, else ISA
   (an ISA card in a VLB or EISA slot, a 16-bit card in an 8-bit slot). */
int board_card_bus_in_slot(int card_buses, int slot_bus);

/* A card to place: the buses it fits and the slot it was in (-1 if none). */
struct BoardCard {
        int buses;
        bool needs_16bit;
        int preferred_slot;
};

/* Gives each card a slot: its preferred one if it fits and is free, else the free slot it fits
   with the fewest other uses. Cards that fit fewest slots are placed first. Returns the slot of
   each card, -1 for a card with no free slot left. */
std::vector<int> board_place_cards(const BoardLayout &layout, const BoardClass &cls, const std::vector<BoardCard> &cards);

/* What connector a mouse takes, for board_mouse_for(). */
enum { BOARD_MOUSE_SERIAL, BOARD_MOUSE_PS2, BOARD_MOUSE_OTHER };

/* The mouse a machine gets with its board, as an index in mouse_types (the connector of each
   mouse MetaPC has, in its order): on a new machine whose board has a PS/2 mouse port, the first
   PS/2 mouse; else the current one while the board takes it (current_valid); else the first PS/2
   mouse if the board has the port, or the first mouse. */
int board_mouse_for(const std::vector<int> &mouse_types, bool ps2_port, int current, bool new_machine, bool current_valid);

#endif /* _BOARD_LAYOUT_H_ */
