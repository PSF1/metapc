#include "board-layout.h"

#include <algorithm>
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

static const struct {
        int bus;
        const char *name;
} bus_names[] = {
        {BOARD_BUS_ISA8, "ISA8"}, {BOARD_BUS_ISA16, "ISA16"}, {BOARD_BUS_EISA, "EISA"}, {BOARD_BUS_VLB, "VLB"},
        {BOARD_BUS_PCI, "PCI"},   {BOARD_BUS_AGP, "AGP"},     {BOARD_BUS_MCA, "MCA"},
};

const char *board_bus_name(int bus) {
        for (const auto &b : bus_names)
                if (b.bus == bus)
                        return b.name;
        return "?";
}

static std::string lower(const std::string &s) {
        std::string out = s;
        for (char &c : out)
                c = (char)tolower((unsigned char)c);
        return out;
}

static std::string upper(const std::string &s) {
        std::string out = s;
        for (char &c : out)
                c = (char)toupper((unsigned char)c);
        return out;
}

int board_bus_from_name(const std::string &name) {
        std::string n = upper(name);
        for (const auto &b : bus_names)
                if (n == b.name)
                        return b.bus;
        return 0;
}

std::string board_slot_label(const BoardLayout &layout, int index) {
        if (index < 0 || index >= (int)layout.slots.size())
                return std::string();
        return std::string(board_bus_name(layout.slots[index])) + " - Slot " + std::to_string(index + 1);
}

/* ---------------------------------------------------------------- known boards */

/* The slots of the real machines MetaPC emulates, from The Retro Web and the makers' manuals and
   brochures, listed by type (8-bit, 16-bit, then local bus): where each sits is rarely documented.
   An empty list is a machine with no slots (portables, the PCjr). Models not listed get a guess for
   their kind of board: generic clones have no real board, and for some no reliable source was found. */
static const struct {
        const char *internal_name;
        const char *slots;
        int backplane; /* BoardLayout::backplane */
} known_boards[] = {
        {"ataripc3", "isa8,isa8,isa8,isa8,isa8"},
        {"cbm_pc10", "isa8,isa8,isa8"},
        {"compaq_pip", "isa8,isa8,isa8,isa8,isa8"},
        {"super16t", "isa8,isa8,isa8,isa8,isa8,isa8"},
        {"super16te", "isa8,isa8,isa8,isa8,isa8,isa8"},
        {"ibmpc", "isa8,isa8,isa8,isa8,isa8"},
        {"ibmpcjr", ""},
        {"ibmxt", "isa8,isa8,isa8,isa8,isa8,isa8,isa8,isa8"},
        {"ledge_modelm", "isa8,isa8,isa8,isa8,isa8,isa8"},
        {"europc", "isa8"},
        {"tandy", "isa8,isa8,isa8"},
        {"tandy1000hx", "isa8,isa8,isa8"},
        {"to16_pc", "isa8,isa8"},
        {"t1000", ""},
        {"ltxt", "isa8,isa8,isa8,isa8,isa8,isa8,isa8,isa8"},
        {"zdsupers", ""},
        {"pc1512", "isa8,isa8,isa8"},
        {"pc1640", "isa8,isa8,isa8,isa8"},
        {"pc2086", "isa8,isa8,isa8,isa8"},
        {"pc3086", "isa8,isa8,isa8,isa8"},
        {"pc5086", "isa8,isa8"},
        {"ppc512", ""},
        {"deskpro", "isa8,isa8,isa8,isa8,isa8,isa8,isa8,isa8"},
        {"olivetti_m24", "isa8,isa8,isa8,isa8,isa8,isa8,isa8"},
        {"pc200", "isa8,isa8"},
        {"tandy1000sl2", "isa8,isa8,isa8,isa8,isa8"},
        {"t1200", ""},
        {"lxt3", "isa8,isa8,isa8,isa8,isa8,isa8,isa8,isa8"},
        {"cmdpc30", "isa8,isa16,isa16,isa16"},
        {"compaq_pii", "isa8,isa8,isa16,isa16"},
        {"dells200", "isa8,isa8,isa16,isa16,isa16,isa16"},
        {"epson_pcax", "isa8,isa8,isa8,isa16,isa16,isa16,isa16,isa16,isa16"},
        {"epson_pcax2e", "isa8,isa8,isa8,isa16,isa16,isa16"},
        {"grid1520", ""},
        {"gw286ct", "isa8,isa8,isa16,isa16,isa16,isa16,isa16"},
        {"ibmat", "isa8,isa8,isa16,isa16,isa16,isa16,isa16,isa16"},
        {"ibmps1es", ""},
        {"ibmps2_m30_286", "isa16,isa16,isa16"},
        {"ibmps2_m50", "mca,mca,mca,mca"},
        {"ibmxt286", "isa8,isa8,isa8,isa16,isa16,isa16,isa16,isa16"},
        {"spc4200p", "isa16"},
        {"t3100e", ""},
        {"tg286m", "isa8,isa8,isa16,isa16,isa16,isa16"},
        {"tulip_tc7", "isa8,isa16,isa16,isa16,isa16"},
        {"ama932j", "isa16"},
        {"megapc", "isa16,isa16"},
        {"epson_pcax3", "isa8,isa16,isa16,isa16,isa16"},
        {"ibmps1_2121", "isa16,isa16"},
        {"ibmps2_m55sx", "mca,mca,mca"},
        {"kmxc02", "isa8,isa16,isa16,isa16,isa16,isa16,isa16"},
        {"spc6033p", "isa16"},
        {"deskpro386", "isa8,isa8,isa8,isa16,isa16,isa16,isa16,isa16"},
        {"ecs_386_32", "isa8,isa8,isa16,isa16,isa16,isa16,isa16"},
        {"ibmps2_m70_type3", "mca,mca,mca"},
        {"ibmps2_m80", "mca,mca,mca,mca,mca,mca,mca,mca"},
        {"spc6000a", "isa8,isa8,isa16,isa16,isa16,isa16,isa16,isa16"},
        {"ibmps1_2133", "isa16,isa16,isa16"},
        {"ibmps2_m70_type4", "mca,mca,mca"},
        {"pb410a", "isa16"},
        {"revenge", "isa16,isa16,isa16,isa16,isa16,pci,pci,pci"},
        {"endeavor", "isa16,isa16,isa16,pci,pci,pci"},
        {"zappa", "isa16,isa16,isa16,isa16,pci,pci"},
        {"p55tvp4", "isa16,isa16,isa16,pci,pci,pci,pci"},
        {"p55t2p4", "isa16,isa16,isa16,pci,pci,pci,pci"},
        {"s1564d", "isa16,isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
        {"p55va", "isa16,isa16,isa16,isa16,pci,pci,pci,pci"},
        {"430vx", "isa16,isa16,isa16,pci,pci,pci,pci"},
        {"fic_va503p", "isa16,isa16,isa16,pci,pci,pci,agp"},
        {"vs440fx", "isa16,isa16,isa16,isa16,pci,pci,pci"},
        /* A PICMG card: the slots are the backplane's, up to four of them PCI */
        {"peak6020", "isa16,isa16,isa16,isa16,pci,pci,pci,pci", BOARD_BUS_ISA16 | BOARD_BUS_PCI},
        {"ga686bx", "isa16,isa16,isa16,pci,pci,pci,pci,agp"},
};

static std::vector<std::string> split(const std::string &s, char sep) {
        std::vector<std::string> out;
        size_t start = 0;
        while (start <= s.size()) {
                size_t end = s.find(sep, start);
                if (end == std::string::npos)
                        end = s.size();
                out.push_back(s.substr(start, end - start));
                start = end + 1;
        }
        return out;
}

static std::string trim(const std::string &s) {
        size_t a = 0, b = s.size();
        while (a < b && isspace((unsigned char)s[a]))
                a++;
        while (b > a && isspace((unsigned char)s[b - 1]))
                b--;
        return s.substr(a, b - a);
}

std::string board_layout_to_string(const BoardLayout &layout) {
        std::string out;
        for (int bus : layout.slots) {
                if (!out.empty())
                        out += ",";
                out += lower(board_bus_name(bus));
        }
        return out;
}

BoardLayout board_layout_from_string(const std::string &text) {
        BoardLayout layout;
        layout.known = true;
        if (trim(text).empty())
                return layout;
        for (const std::string &item : split(text, ',')) {
                int bus = board_bus_from_name(trim(item));
                if (bus)
                        layout.slots.push_back(bus);
        }
        return layout;
}

static BoardLayout default_layout(const BoardClass &cls) {
        BoardLayout l;
        l.known = false;
        auto add = [&l](int bus, int count) {
                for (int i = 0; i < count; i++)
                        l.slots.push_back(bus);
        };
        if (cls.mca)
                add(BOARD_BUS_MCA, 4);
        else if (cls.pci) {
                add(BOARD_BUS_PCI, 4);
                add(BOARD_BUS_ISA16, 3);
        } else if (cls.i486) {
                add(BOARD_BUS_VLB, 3);
                add(BOARD_BUS_ISA16, 4);
                add(BOARD_BUS_ISA8, 1);
        } else if (cls.at) {
                add(BOARD_BUS_ISA16, 6);
                add(BOARD_BUS_ISA8, 2);
        } else
                add(BOARD_BUS_ISA8, 8);
        return l;
}

BoardLayout board_layout_for_model(const char *internal_name, const BoardClass &cls) {
        if (internal_name)
                for (const auto &b : known_boards)
                        if (!strcmp(b.internal_name, internal_name)) {
                                BoardLayout l = board_layout_from_string(b.slots);
                                l.backplane = b.backplane;
                                return l;
                        }
        return default_layout(cls);
}

static const int ISA_BUSES = BOARD_BUS_ISA8 | BOARD_BUS_ISA16;

/* The longest passive backplanes had some twenty slots, a few of them PCI or for the CPU card. */
static const int MAX_BACKPLANE_ISA = 16;

int board_slot_count(const BoardLayout &layout, int bus) {
        int buses = (bus & ISA_BUSES) ? ISA_BUSES : bus;
        return (int)std::count_if(layout.slots.begin(), layout.slots.end(), [buses](int b) { return (b & buses) != 0; });
}

int board_backplane_max(const BoardLayout &layout, int bus, const char *internal_name, const BoardClass &cls) {
        if (bus & ISA_BUSES)
                return (layout.backplane & ISA_BUSES) ? MAX_BACKPLANE_ISA : 0;
        if (bus == BOARD_BUS_PCI && (layout.backplane & BOARD_BUS_PCI))
                return board_slot_count(board_layout_for_model(internal_name, cls), BOARD_BUS_PCI);
        return 0;
}

/* Puts so many ISA and PCI slots in the place of those the layout has; the others stay. */
static void set_backplane_slots(BoardLayout &layout, int isa_bus, int isa, int pci) {
        std::vector<int> slots(isa, isa_bus);
        for (int bus : layout.slots)
                if (!(bus & (ISA_BUSES | BOARD_BUS_PCI | BOARD_BUS_AGP)))
                        slots.push_back(bus);
        slots.insert(slots.end(), pci, BOARD_BUS_PCI);
        slots.insert(slots.end(), board_slot_count(layout, BOARD_BUS_AGP), BOARD_BUS_AGP);
        layout.slots = slots;
}

BoardLayout board_backplane_layout(const BoardLayout &layout, int isa, int pci, const char *internal_name, const BoardClass &cls) {
        BoardLayout l = layout;
        if (!l.backplane)
                return l;
        isa = std::max(0, std::min(isa, board_backplane_max(l, BOARD_BUS_ISA16, internal_name, cls)));
        pci = std::max(0, std::min(pci, board_backplane_max(l, BOARD_BUS_PCI, internal_name, cls)));
        set_backplane_slots(l, cls.at && (l.backplane & BOARD_BUS_ISA16) ? BOARD_BUS_ISA16 : BOARD_BUS_ISA8, isa, pci);
        return l;
}

int board_slot_moved(const BoardLayout &from, int slot, const BoardLayout &to) {
        if (slot < 0 || slot >= (int)from.slots.size())
                return -1;
        int bus = from.slots[slot];
        int nth = (int)std::count(from.slots.begin(), from.slots.begin() + slot, bus);
        for (int i = 0; i < (int)to.slots.size(); i++)
                if (to.slots[i] == bus && nth-- == 0)
                        return i;
        return -1;
}

/* The buses of a connector for a backplane or a riser card, as The Retro Web names it (in capitals);
   0 for any other slot. */
static int backplane_connector(const std::string &name) {
        static const struct {
                const char *name;
                int buses;
        } connectors[] = {
                {"PICMG 1.0", BOARD_BUS_ISA16 | BOARD_BUS_PCI}, /* PCI/ISA, PCI-X/ISA */
                {"PICMG 1.2", BOARD_BUS_PCI},                   /* ePCI-X */
                {"PICMG 1.3", BOARD_BUS_PCI},                   /* SHB Express */
                {"PICMG 2", BOARD_BUS_PCI},                     /* CompactPCI */
                {"PISA", BOARD_BUS_ISA16 | BOARD_BUS_PCI},
                {"NLX", BOARD_BUS_ISA16 | BOARD_BUS_PCI},
                {"ISA96", BOARD_BUS_ISA16},
                {"AT96", BOARD_BUS_ISA16},
        };
        for (const auto &c : connectors)
                if (name.find(c.name) != std::string::npos)
                        return c.buses;
        return 0;
}

BoardLayout board_layout_from_trw(const std::vector<std::string> &slot_lines, const std::string &form_factor) {
        BoardLayout layout;
        int connector = 0;
        for (const std::string &line : slot_lines) {
                std::string t = upper(trim(line));
                /* "4x 32-bit PCI": a count, then the slot type. */
                int count = 1;
                size_t x = t.find('X');
                if (x != std::string::npos && x > 0) {
                        bool digits = true;
                        for (size_t i = 0; i < x; i++)
                                digits &= isdigit((unsigned char)t[i]) != 0;
                        if (digits) {
                                count = atoi(t.substr(0, x).c_str());
                                t = trim(t.substr(x + 1));
                        }
                }
                connector |= backplane_connector(t);
                int bus = 0;
                if (backplane_connector(t))
                        bus = 0;
                else if (t.find("PC/104") != std::string::npos || t.find("MINI-PCI") != std::string::npos ||
                         t.find("MINI PCI") != std::string::npos)
                        bus = 0; /* modules, not expansion cards */
                else if (t.find("PCI-E") != std::string::npos || t.find("PCIE") != std::string::npos ||
                    t.find("PCI EXPRESS") != std::string::npos)
                        bus = 0;
                else if (t.find("AGP") != std::string::npos)
                        bus = BOARD_BUS_AGP;
                else if (t.find("PCI") != std::string::npos)
                        bus = BOARD_BUS_PCI;
                else if (t.find("VLB") != std::string::npos || t.find("VESA") != std::string::npos)
                        bus = BOARD_BUS_VLB;
                else if (t.find("EISA") != std::string::npos)
                        bus = BOARD_BUS_EISA;
                else if (t.find("MCA") != std::string::npos || t.find("MICRO CHANNEL") != std::string::npos)
                        bus = BOARD_BUS_MCA;
                else if (t.find("16-BIT ISA") != std::string::npos || t.find("16-BIT") != std::string::npos)
                        bus = BOARD_BUS_ISA16;
                else if (t.find("8-BIT ISA") != std::string::npos || t.find("8-BIT") != std::string::npos)
                        bus = BOARD_BUS_ISA8;
                else if (t.find("ISA") != std::string::npos)
                        bus = BOARD_BUS_ISA16;
                if (!bus || count <= 0 || count > 16)
                        continue;
                for (int i = 0; i < count; i++)
                        layout.slots.push_back(bus);
        }
        /* A card for a backplane, or a board with a riser card, may list its connector as a slot of the
           bus it carries: a single one of each. */
        std::string form = upper(trim(form_factor));
        bool card = form.find("SINGLE BOARD COMPUTER") == 0;
        bool riser = form.find("LPX") == 0 || form.find("MINI LPX") == 0 || form.find("NLX") == 0;
        int isa = board_slot_count(layout, BOARD_BUS_ISA16), pci = board_slot_count(layout, BOARD_BUS_PCI);
        bool slots_listed = isa > 1 || pci > 1;
        if (!slots_listed && !connector && (card || riser)) {
                for (int bus : layout.slots)
                        connector |= bus & (ISA_BUSES | BOARD_BUS_PCI);
                /* The riser cards of both had ISA and PCI slots, whatever the connector is listed as; a card
                   that lists none does not say. */
                if (slot_lines.empty() || (riser && connector))
                        connector = BOARD_BUS_ISA16 | BOARD_BUS_PCI;
        }
        layout.backplane = connector;
        if (connector && !slots_listed) {
                /* Usual ones, for the user to change. */
                int both = riser ? 2 : 4;
                bool has_isa = connector & ISA_BUSES, has_pci = connector & BOARD_BUS_PCI;
                set_backplane_slots(layout, (connector & BOARD_BUS_ISA16) ? BOARD_BUS_ISA16 : BOARD_BUS_ISA8,
                                    !has_isa ? 0 : has_pci ? both : 8, has_pci ? both : 0);
        }

        layout.known = !layout.slots.empty();
        /* Boards list their slots by type: number them from the oldest bus, as the slots usually sit. */
        std::stable_sort(layout.slots.begin(), layout.slots.end(), [](int a, int b) {
                static const int order[] = {BOARD_BUS_MCA, BOARD_BUS_ISA8, BOARD_BUS_ISA16, BOARD_BUS_EISA,
                                            BOARD_BUS_VLB, BOARD_BUS_PCI,  BOARD_BUS_AGP};
                auto rank = [](int bus) {
                        for (int i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++)
                                if (order[i] == bus)
                                        return i;
                        return 99;
                };
                return rank(a) < rank(b);
        });
        return layout;
}

/* ---------------------------------------------------------------- cards */

/* The buses each card was really made for, by its device name. */
static const struct {
        const char *device;
        int buses;
} card_buses[] = {
        /* Video */
        {"ATI Mach64GX", BOARD_BUS_ISA16 | BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"ATI Mach64VT2", BOARD_BUS_PCI},
        {"Voodoo Banshee PCI (reference)", BOARD_BUS_PCI | BOARD_BUS_AGP},
        {"Voodoo 3 2000 PCI", BOARD_BUS_PCI | BOARD_BUS_AGP},
        {"Voodoo 3 3000 PCI", BOARD_BUS_PCI | BOARD_BUS_AGP},
        {"Cirrus Logic GD5428", BOARD_BUS_ISA16 | BOARD_BUS_VLB},
        {"Cirrus Logic GD5429", BOARD_BUS_ISA16 | BOARD_BUS_VLB},
        {"Cirrus Logic GD5430", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Cirrus Logic GD5434", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Diamond Stealth 3D 2000 (S3 ViRGE)", BOARD_BUS_PCI},
        {"S3 ViRGE/DX", BOARD_BUS_PCI},
        {"S3 ViRGE/GX2", BOARD_BUS_PCI | BOARD_BUS_AGP},
        {"Matrox Millennium", BOARD_BUS_PCI},
        {"Matrox Mystique", BOARD_BUS_PCI},
        {"Number 9 9FX (S3 Trio64)", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Paradise Bahamas 64 (S3 Vision864)", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Phoenix S3 Trio32", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Phoenix S3 Trio64", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Trident TGUI 9400CXi", BOARD_BUS_ISA16 | BOARD_BUS_VLB},
        {"Trident TGUI 9440", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Tseng Labs ET4000/w32p", BOARD_BUS_VLB | BOARD_BUS_PCI},
        {"Tseng Labs ET4000AX", BOARD_BUS_ISA16},
        {"Trident TVGA 8900D", BOARD_BUS_ISA16},
        {"Trident TVGA 9000B", BOARD_BUS_ISA16},
        {"ATI-28800", BOARD_BUS_ISA16},
        {"Oak OTI-067", BOARD_BUS_ISA16},
        {"VGA", BOARD_BUS_ISA16},
        {"MDA", BOARD_BUS_ISA8},
        {"CGA", BOARD_BUS_ISA8},
        {"EGA", BOARD_BUS_ISA8},
        {"Hercules", BOARD_BUS_ISA8},
        {"Hercules InColor", BOARD_BUS_ISA8},
        {"Colorplus", BOARD_BUS_ISA8},
        {"Sigma Color 400", BOARD_BUS_ISA8},
        {"Genius VHR", BOARD_BUS_ISA8},
        {"Wyse 700", BOARD_BUS_ISA8},
        {"Image Manager 1024", BOARD_BUS_ISA8},
        {"PGC", BOARD_BUS_ISA8},
        {"ATI EGA Wonder 800+", BOARD_BUS_ISA8},
        {"ATI-18800", BOARD_BUS_ISA16}, /* VGA Edge-16 */
        {"Oak OTI-037", BOARD_BUS_ISA8},
        /* Sound */
        {"Ensoniq AudioPCI (ES1371)", BOARD_BUS_PCI},
        {"Sound Blaster 16", BOARD_BUS_ISA16},
        {"Sound Blaster AWE32", BOARD_BUS_ISA16},
        {"Windows Sound System", BOARD_BUS_ISA16},
        {"AdLib Gold", BOARD_BUS_ISA16},
        {"Aztech Sound Galaxy Pro 16 AB (Washington)", BOARD_BUS_ISA16},
        {"Aztech Sound Galaxy Nova 16 Extra (Clinton)", BOARD_BUS_ISA16},
        {"Pro Audio Spectrum 16", BOARD_BUS_ISA16},
        {"AdLib", BOARD_BUS_ISA8},
        {"Sound Blaster v1.0", BOARD_BUS_ISA8},
        {"Sound Blaster v1.5", BOARD_BUS_ISA8},
        {"Sound Blaster v2.0", BOARD_BUS_ISA8},
        {"Sound Blaster Pro v1", BOARD_BUS_ISA8},
        {"Sound Blaster Pro v2", BOARD_BUS_ISA8},
        {"Creative Music System / Game Blaster", BOARD_BUS_ISA8},
        {"Innovation SSI-2001", BOARD_BUS_ISA8},
        {"Gravis UltraSound", BOARD_BUS_ISA16},
        {"Mindscape Music Board", BOARD_BUS_ISA8},
        /* Network */
        {"Novell NE2000", BOARD_BUS_ISA16},
        {"Realtek RTL8029AS", BOARD_BUS_PCI},
};

/* 16-bit cards that do not work in an 8-bit slot: their data path or DMA is 16 bits wide. */
static const char *needs_16bit[] = {
        "Standard IDE", "IBM PC AT Fixed Disk Adapter", "Western Digital WD1007V-SE1 (ESDI)", "Adaptec AHA-1542C (SCSI)",
        "BusLogic BT-545S (SCSI)",
};

int board_card_known_buses(const char *device_name) {
        if (!device_name)
                return 0;
        for (const auto &c : card_buses)
                if (!strcmp(c.device, device_name))
                        return c.buses;
        return 0;
}

int board_card_buses(const char *device_name, bool pci, bool mca, bool at) {
        int known = board_card_known_buses(device_name);
        if (known)
                return known;
        if (mca)
                return BOARD_BUS_MCA;
        if (pci)
                return BOARD_BUS_PCI;
        return at ? BOARD_BUS_ISA16 : BOARD_BUS_ISA8;
}

bool board_card_needs_16bit(const char *device_name) {
        if (!device_name)
                return false;
        for (const char *n : needs_16bit)
                if (!strcmp(n, device_name))
                        return true;
        return false;
}

bool board_card_fits(int card_buses, bool needs_16bit, int slot_bus, const BoardClass &cls) {
        switch (slot_bus) {
        case BOARD_BUS_PCI:
        case BOARD_BUS_AGP:
        case BOARD_BUS_MCA:
                return (card_buses & slot_bus) != 0;
        case BOARD_BUS_VLB:
                return (card_buses & (BOARD_BUS_VLB | BOARD_BUS_ISA16 | BOARD_BUS_ISA8)) != 0;
        case BOARD_BUS_EISA:
                return (card_buses & (BOARD_BUS_EISA | BOARD_BUS_ISA16 | BOARD_BUS_ISA8)) != 0;
        case BOARD_BUS_ISA16:
                return (card_buses & (BOARD_BUS_ISA16 | BOARD_BUS_ISA8)) != 0;
        case BOARD_BUS_ISA8:
                if (card_buses & BOARD_BUS_ISA8)
                        return true;
                /* A 16-bit card in an 8-bit slot runs 8 bits wide, which needs an AT bus to start with. */
                return (card_buses & BOARD_BUS_ISA16) && cls.at && !needs_16bit;
        }
        return false;
}

int board_card_bus_in_slot(int card_buses, int slot_bus) {
        if (card_buses & slot_bus)
                return slot_bus;
        if (slot_bus == BOARD_BUS_ISA8)
                return BOARD_BUS_ISA8;
        return (card_buses & BOARD_BUS_ISA16) ? BOARD_BUS_ISA16 : BOARD_BUS_ISA8;
}

std::vector<int> board_place_cards(const BoardLayout &layout, const BoardClass &cls, const std::vector<BoardCard> &cards) {
        int nslots = (int)layout.slots.size();
        std::vector<int> result(cards.size(), -1);
        std::vector<bool> used(nslots, false);

        /* A card goes in the plainest slot it fits, leaving the others for cards that need them, and
           a 16-bit card in an 8-bit slot only when nothing else is left. */
        auto cost = [&](const BoardCard &c, int slot) {
                static const int order[] = {BOARD_BUS_ISA8, BOARD_BUS_ISA16, BOARD_BUS_EISA, BOARD_BUS_VLB,
                                            BOARD_BUS_MCA,  BOARD_BUS_PCI,   BOARD_BUS_AGP};
                int bus = layout.slots[slot], rank = 0;
                for (int i = 0; i < (int)(sizeof(order) / sizeof(order[0])); i++)
                        if (order[i] == bus)
                                rank = i;
                bool narrowed = bus == BOARD_BUS_ISA8 && !(c.buses & BOARD_BUS_ISA8);
                return rank + (narrowed ? 100 : 0);
        };
        auto fits = [&](const BoardCard &c, int slot) {
                return board_card_fits(c.buses, c.needs_16bit, layout.slots[slot], cls);
        };

        /* Cards keep the slot they were in first, when it is still theirs to keep. */
        for (size_t i = 0; i < cards.size(); i++) {
                int s = cards[i].preferred_slot;
                if (s >= 0 && s < nslots && !used[s] && fits(cards[i], s)) {
                        result[i] = s;
                        used[s] = true;
                }
        }

        std::vector<size_t> order;
        for (size_t i = 0; i < cards.size(); i++)
                if (result[i] < 0)
                        order.push_back(i);
        std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
                int fa = 0, fb = 0;
                for (int s = 0; s < nslots; s++) {
                        fa += fits(cards[a], s);
                        fb += fits(cards[b], s);
                }
                return fa < fb;
        });
        for (size_t i : order) {
                int best = -1, best_cost = 0;
                for (int s = 0; s < nslots; s++) {
                        if (used[s] || !fits(cards[i], s))
                                continue;
                        int c = cost(cards[i], s);
                        if (best < 0 || c < best_cost) {
                                best = s;
                                best_cost = c;
                        }
                }
                if (best >= 0) {
                        result[i] = best;
                        used[best] = true;
                }
        }
        return result;
}

int board_mouse_for(const std::vector<int> &mouse_types, bool ps2_port, int current, bool new_machine, bool current_valid) {
        int ps2 = -1;
        for (int c = 0; c < (int)mouse_types.size() && ps2 < 0; c++)
                if (mouse_types[c] == BOARD_MOUSE_PS2)
                        ps2 = c;
        if (new_machine && ps2_port && ps2 >= 0)
                return ps2;
        if (current_valid)
                return current;
        return (ps2_port && ps2 >= 0) ? ps2 : 0;
}
