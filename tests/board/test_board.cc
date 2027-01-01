/* The motherboard slot logic of the configuration dialog (src/wx-ui/board-layout.cc): slot
   layouts from The Retro Web and from the configuration, which card fits which slot, and where
   the cards of a machine go. */

#include "board-layout.h"

#include <stdio.h>

static int failures = 0;

#define CHECK(cond)                                                                                                    \
        do {                                                                                                           \
                if (!(cond)) {                                                                                         \
                        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                         \
                        failures++;                                                                                    \
                }                                                                                                      \
        } while (0)

static const BoardClass XT = {false, false, false, false};
static const BoardClass AT = {true, false, false, false};
static const BoardClass PCI = {true, true, false, false};

static void test_trw_parsing() {
        BoardLayout l = board_layout_from_trw({"1x 16-bit ISA", "4x 32-bit EISA", "4x 32-bit PCI"});
        CHECK(l.known);
        CHECK(board_layout_to_string(l) == "isa16,eisa,eisa,eisa,eisa,pci,pci,pci,pci");

        l = board_layout_from_trw({"3x PCI", "1x AGP", "2x 16-bit ISA", "1x 8-bit ISA"});
        CHECK(board_layout_to_string(l) == "isa8,isa16,isa16,pci,pci,pci,agp");

        l = board_layout_from_trw({"3x VLB", "4x 16-bit ISA"});
        CHECK(board_layout_to_string(l) == "isa16,isa16,isa16,isa16,vlb,vlb,vlb");

        /* Slots MetaPC has no cards for are left out. */
        l = board_layout_from_trw({"1x PCI Express x16", "2x PCI", "1x CNR"});
        CHECK(board_layout_to_string(l) == "pci,pci");

        l = board_layout_from_trw({});
        CHECK(!l.known && l.slots.empty());
}

/* Boards whose slots are on a passive backplane or a riser card: The Retro Web lists their connector. */
static void test_backplane() {
        const int ISA_PCI = BOARD_BUS_ISA16 | BOARD_BUS_PCI;
        static const struct {
                std::vector<std::string> lines;
                const char *form;
                int backplane;
                const char *slots;
        } boards[] = {
                /* NexCom PEAK 6020: the connector is not a PCI slot */
                {{"1x PICMG 1.0 (PCI/ISA)"}, "Single Board Computer (338mm x 122mm)", ISA_PCI,
                 "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
                {{"1x PICMG 1.0 (PCI/ISA)"}, "", ISA_PCI, "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
                {{"1x PICMG 1.2 (PCI/PCI-X)"}, "", BOARD_BUS_PCI, "pci,pci,pci,pci"},
                /* Aaeon HSB-660S, HSB-813S: PC/104 and mini-PCI take no expansion cards */
                {{"1x 16-bit PC/104", "1x PISA"}, "Single Board Computer (185mm x 122mm)", ISA_PCI,
                 "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
                {{"1x 32-bit mini-PCI", "1x PISA"}, "Single Board Computer", ISA_PCI,
                 "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
                /* Aaeon HSB-440I: an ISA card */
                {{"1x 16-bit ISA", "1x 16-bit PC/104"}, "Single Board Computer (185mm x 122mm)", BOARD_BUS_ISA16,
                 "isa16,isa16,isa16,isa16,isa16,isa16,isa16,isa16"},
                {{"1x 8-bit ISA"}, "Single Board Computer", BOARD_BUS_ISA8, "isa8,isa8,isa8,isa8,isa8,isa8,isa8,isa8"},
                {{"1x ISA96 / AT96"}, "", BOARD_BUS_ISA16, "isa16,isa16,isa16,isa16,isa16,isa16,isa16,isa16"},
                {{"1x 16-bit ISA", "1x 32-bit PCI"}, "Single Board Computer", ISA_PCI,
                 "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
                {{}, "Single Board Computer", ISA_PCI, "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
                /* Acer V56LA, Acer V66LT, ASUS P2B-N: a riser card */
                {{"1x PISA"}, "LPX (254mm x 218mm)", ISA_PCI, "isa16,isa16,pci,pci"},
                {{"1x 5V 32-bit PCI"}, "LPX", ISA_PCI, "isa16,isa16,pci,pci"},
                {{"1x NLX"}, "NLX (228mm x 285mm)", ISA_PCI, "isa16,isa16,pci,pci"},
                {{}, "Mini LPX (225mm x 220mm)", ISA_PCI, "isa16,isa16,pci,pci"},
                /* AOpen NX6B: the slots of its riser card are listed too */
                {{"3x 16-bit ISA", "1x 3.3V AGP", "2x 5V 32-bit PCI", "1x NLX"}, "NLX (285 mm x 230 mm)", ISA_PCI,
                 "isa16,isa16,isa16,pci,pci,agp"},
                /* Boards with slots of their own */
                {{"1x 16-bit ISA", "1x 32-bit PCI"}, "microATX (max 244 x 244 mm)", 0, "isa16,pci"},
                {{"1x 32-bit PCI"}, "", 0, "pci"},
                {{"1x 16-bit PC/104"}, "EBX/Little Board/Biscuit SBC 5.25\" (max 203 x 146 mm)", 0, ""},
                {{"4x 16-bit ISA"}, "LPX", 0, "isa16,isa16,isa16,isa16"},
        };
        for (const auto &b : boards) {
                BoardLayout l = board_layout_from_trw(b.lines, b.form);
                if (l.backplane != b.backplane || board_layout_to_string(l) != b.slots) {
                        printf("FAIL %s / %s: backplane %x, slots %s\n", b.lines.empty() ? "-" : b.lines[0].c_str(), b.form,
                               l.backplane, board_layout_to_string(l).c_str());
                        failures++;
                }
        }

        /* Of MetaPC's own boards, the PEAK 6020. */
        BoardLayout peak = board_layout_for_model("peak6020", PCI);
        CHECK(peak.known && peak.backplane == ISA_PCI);
        CHECK(board_slot_count(peak, BOARD_BUS_ISA16) == 4 && board_slot_count(peak, BOARD_BUS_PCI) == 4);
        CHECK(board_layout_for_model("p55t2p4", PCI).backplane == 0);

        /* The number of slots is the user's, within what the emulated board takes. */
        CHECK(board_backplane_max(peak, BOARD_BUS_PCI, "peak6020", PCI) == 4);
        CHECK(board_backplane_max(peak, BOARD_BUS_ISA16, "peak6020", PCI) == 16);
        CHECK(board_backplane_max(peak, BOARD_BUS_PCI, "vs440fx", PCI) == 3);
        CHECK(board_backplane_max(peak, BOARD_BUS_PCI, "ibmat", AT) == 0);
        CHECK(board_backplane_max(board_layout_for_model("p55t2p4", PCI), BOARD_BUS_PCI, "p55t2p4", PCI) == 0);
        BoardLayout l = board_backplane_layout(peak, 6, 2, "peak6020", PCI);
        CHECK(board_layout_to_string(l) == "isa16,isa16,isa16,isa16,isa16,isa16,pci,pci");
        CHECK(l.backplane == ISA_PCI && l.known);
        CHECK(board_layout_to_string(board_backplane_layout(peak, 0, 9, "vs440fx", PCI)) == "pci,pci,pci");
        CHECK(board_backplane_layout(peak, 0, 0, "peak6020", PCI).slots.empty());
        CHECK(board_layout_to_string(board_backplane_layout(peak, -1, 1, "peak6020", PCI)) == "pci");
        /* An ISA card's connector has no PCI; an XT has 8-bit slots. */
        BoardLayout isa = board_layout_from_trw({"1x 16-bit ISA"}, "Single Board Computer");
        CHECK(board_layout_to_string(board_backplane_layout(isa, 2, 2, "sis496", PCI)) == "isa16,isa16");
        CHECK(board_layout_to_string(board_backplane_layout(isa, 2, 0, "genxt", XT)) == "isa8,isa8");
        /* The board's other slots stay. */
        BoardLayout nlx = board_layout_from_trw({"1x AGP", "1x NLX"}, "NLX");
        CHECK(board_layout_to_string(board_backplane_layout(nlx, 1, 1, "ga686bx", PCI)) == "isa16,pci,agp");
        /* A board with slots of its own keeps them. */
        CHECK(board_layout_to_string(board_backplane_layout(board_layout_from_string("isa16,pci"), 5, 2, "peak6020", PCI)) ==
              "isa16,pci");

        /* Cards stay in their slot when it gets another number. */
        CHECK(board_slot_moved(peak, 5, l) == 7); /* the second PCI slot */
        CHECK(board_slot_moved(peak, 3, l) == 3);
        CHECK(board_slot_moved(peak, 7, l) == -1);
        CHECK(board_slot_moved(peak, -1, l) == -1);
}

static void test_strings() {
        BoardLayout l = board_layout_from_string("isa8, ISA16,pci,bogus");
        CHECK(l.slots.size() == 3);
        CHECK(board_layout_to_string(l) == "isa8,isa16,pci");
        CHECK(board_slot_label(l, 1) == "ISA16 - Slot 2");
        CHECK(board_slot_label(l, 3).empty());
        CHECK(board_layout_from_string("").slots.empty());
}

static void test_models() {
        BoardLayout l = board_layout_for_model("ibmxt", XT);
        CHECK(l.known && l.slots.size() == 8);
        l = board_layout_for_model("ibmpcjr", XT);
        CHECK(l.known && l.slots.empty());
        /* An unknown board gets a guess for its kind. */
        l = board_layout_for_model("no-such-board", PCI);
        CHECK(!l.known && l.slots.size() == 7 && l.slots[0] == BOARD_BUS_PCI);
        BoardClass mca = {true, false, true, false};
        l = board_layout_for_model(NULL, mca);
        CHECK(l.slots.size() == 4 && l.slots[0] == BOARD_BUS_MCA);
}

static void test_fits() {
        CHECK(board_card_fits(BOARD_BUS_ISA8, false, BOARD_BUS_ISA8, XT));
        CHECK(board_card_fits(BOARD_BUS_ISA8, false, BOARD_BUS_VLB, AT));
        CHECK(board_card_fits(BOARD_BUS_ISA8, false, BOARD_BUS_EISA, AT));
        /* A 16-bit card in an 8-bit slot: only on an AT board, and only if it can run 8 bits wide. */
        CHECK(!board_card_fits(BOARD_BUS_ISA16, false, BOARD_BUS_ISA8, XT));
        CHECK(board_card_fits(BOARD_BUS_ISA16, false, BOARD_BUS_ISA8, AT));
        CHECK(!board_card_fits(BOARD_BUS_ISA16, true, BOARD_BUS_ISA8, AT));
        CHECK(!board_card_fits(BOARD_BUS_PCI, false, BOARD_BUS_ISA16, PCI));
        CHECK(!board_card_fits(BOARD_BUS_ISA16, false, BOARD_BUS_PCI, PCI));
        CHECK(board_card_fits(BOARD_BUS_VLB | BOARD_BUS_PCI, false, BOARD_BUS_VLB, AT));
        CHECK(!board_card_fits(BOARD_BUS_VLB, false, BOARD_BUS_ISA16, AT));
        CHECK(!board_card_fits(BOARD_BUS_PCI, false, BOARD_BUS_AGP, PCI));
        CHECK(!board_card_fits(BOARD_BUS_ISA16, false, BOARD_BUS_MCA, AT));
}

static void test_card_buses() {
        CHECK(board_card_buses("Sound Blaster 16", false, false, false) == BOARD_BUS_ISA16);
        CHECK(board_card_buses("Some PCI card", true, false, true) == BOARD_BUS_PCI);
        CHECK(board_card_buses("Some MCA card", false, true, true) == BOARD_BUS_MCA);
        CHECK(board_card_buses("Some AT card", false, false, true) == BOARD_BUS_ISA16);
        CHECK(board_card_buses("Some XT card", false, false, false) == BOARD_BUS_ISA8);
        CHECK(board_card_needs_16bit("Standard IDE"));
        CHECK(!board_card_needs_16bit("XTIDE"));
        /* Cards sold for both PCI and AGP: in a PCI slot or in the AGP slot; PCI-only cards not in AGP. */
        for (const char *v3 : {"Voodoo 3 2000 PCI", "Voodoo 3 3000 PCI", "Voodoo Banshee PCI (reference)", "S3 ViRGE/GX2"}) {
                int buses = board_card_buses(v3, true, false, true);
                CHECK(board_card_fits(buses, false, BOARD_BUS_AGP, PCI));
                CHECK(board_card_fits(buses, false, BOARD_BUS_PCI, PCI));
                CHECK(board_card_bus_in_slot(buses, BOARD_BUS_AGP) == BOARD_BUS_AGP);
        }
        CHECK(!board_card_fits(board_card_buses("Creative Labs 3D Blaster Banshee PCI", true, false, true), false, BOARD_BUS_AGP, PCI));
        CHECK(!board_card_fits(board_card_buses("ATI Mach64VT2", true, false, true), false, BOARD_BUS_AGP, PCI));
        CHECK(!board_card_fits(board_card_buses("S3 ViRGE/DX", true, false, true), false, BOARD_BUS_AGP, PCI));
}

static void test_bus_in_slot() {
        CHECK(board_card_bus_in_slot(BOARD_BUS_VLB | BOARD_BUS_PCI, BOARD_BUS_PCI) == BOARD_BUS_PCI);
        CHECK(board_card_bus_in_slot(BOARD_BUS_VLB | BOARD_BUS_PCI, BOARD_BUS_VLB) == BOARD_BUS_VLB);
        CHECK(board_card_bus_in_slot(BOARD_BUS_ISA16 | BOARD_BUS_VLB | BOARD_BUS_PCI, BOARD_BUS_ISA16) == BOARD_BUS_ISA16);
        CHECK(board_card_bus_in_slot(BOARD_BUS_ISA16, BOARD_BUS_VLB) == BOARD_BUS_ISA16);
        CHECK(board_card_bus_in_slot(BOARD_BUS_ISA16, BOARD_BUS_EISA) == BOARD_BUS_ISA16);
        CHECK(board_card_bus_in_slot(BOARD_BUS_ISA8, BOARD_BUS_ISA16) == BOARD_BUS_ISA8);
        CHECK(board_card_bus_in_slot(BOARD_BUS_ISA16, BOARD_BUS_ISA8) == BOARD_BUS_ISA8);
}

static void test_placement() {
        /* 8-bit cards take the 8-bit slots, leaving the 16-bit ones free. */
        BoardLayout at = board_layout_from_string("isa16,isa16,isa8");
        std::vector<int> r = board_place_cards(at, AT, {{BOARD_BUS_ISA8, false, -1}, {BOARD_BUS_ISA16, false, -1}});
        CHECK(r[0] == 2 && r[1] == 0);

        /* A card keeps its slot when it still fits and is free. */
        r = board_place_cards(at, AT, {{BOARD_BUS_ISA16, false, 1}, {BOARD_BUS_ISA16, false, 1}});
        CHECK(r[0] == 1 && r[1] == 0);

        /* A PCI-only card is placed before an ISA card that could take any slot. */
        BoardLayout pci = board_layout_from_string("isa16,pci");
        r = board_place_cards(pci, PCI, {{BOARD_BUS_ISA16, false, -1}, {BOARD_BUS_PCI, false, -1}});
        CHECK(r[0] == 0 && r[1] == 1);

        /* VLB/PCI video on a VLB board takes the VLB slot; an ISA card does not take it first. */
        BoardLayout vlb = board_layout_from_string("isa16,vlb");
        r = board_place_cards(vlb, AT, {{BOARD_BUS_ISA16, false, -1}, {BOARD_BUS_VLB | BOARD_BUS_PCI, false, -1}});
        CHECK(r[0] == 0 && r[1] == 1);

        /* No room: the card is left without a slot. */
        r = board_place_cards(pci, PCI, {{BOARD_BUS_PCI, false, -1}, {BOARD_BUS_PCI, false, -1}});
        CHECK(r[0] == 1 && r[1] == -1);

        /* A preferred slot the card does not fit is not kept. */
        r = board_place_cards(pci, PCI, {{BOARD_BUS_PCI, false, 0}});
        CHECK(r[0] == 1);

        /* A 16-bit card that needs 16 bits does not go in the 8-bit slot. */
        BoardLayout mixed = board_layout_from_string("isa8,isa16");
        r = board_place_cards(mixed, AT, {{BOARD_BUS_ISA16, true, -1}, {BOARD_BUS_ISA16, false, -1}});
        CHECK(r[0] == 1 && r[1] == 0);
}

/* The mouse a machine gets with its board: a PS/2 one on a new machine whose board has a PS/2
   mouse port, the one it had while the board can take it. Mouse types as MetaPC's list:
   serial, serial, PS/2, PS/2 (wheel), Amstrad. */
static void test_mouse() {
        const std::vector<int> types = {BOARD_MOUSE_SERIAL, BOARD_MOUSE_SERIAL, BOARD_MOUSE_PS2, BOARD_MOUSE_PS2,
                                        BOARD_MOUSE_OTHER};
        /* a new machine */
        CHECK(board_mouse_for(types, true, 0, true, true) == 2);
        CHECK(board_mouse_for(types, false, 0, true, true) == 0);
        CHECK(board_mouse_for(types, false, 1, true, true) == 1);
        /* a board change: the mouse stays while it fits */
        CHECK(board_mouse_for(types, true, 1, false, true) == 1);
        CHECK(board_mouse_for(types, true, 3, false, true) == 3);
        /* it does not: a PS/2 mouse if the board has the port, else the first one */
        CHECK(board_mouse_for(types, true, 4, false, false) == 2);
        CHECK(board_mouse_for(types, false, 3, false, false) == 0);
        /* no PS/2 mouse in the list */
        CHECK(board_mouse_for({BOARD_MOUSE_SERIAL, BOARD_MOUSE_OTHER}, true, 0, true, true) == 0);
}

int main() {
        test_trw_parsing();
        test_backplane();
        test_strings();
        test_models();
        test_fits();
        test_card_buses();
        test_bus_in_slot();
        test_placement();
        test_mouse();
        if (failures) {
                printf("%d check(s) failed\n", failures);
                return 1;
        }
        printf("board layout: all checks passed\n");
        return 0;
}
