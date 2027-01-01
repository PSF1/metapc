/* What the motherboard search says of a board of The Retro Web (trw_check_board(),
   src/wx-ui/wx-trw.cc) about its Super I/O chip. The boards are made here: nothing is
   downloaded. */
#include "wx-trw.h"
#include "wx-bios.h"
#include "wx-romprobe.h"

#include <SDL.h> /* paths.c uses it; it renames main() */
#include <stdio.h>
#include <wx/init.h>

extern "C" {
#include "ibm.h"
#include "device.h"
#include "model.h"
#include "config.h"
}

static int failures;
#define CHECK(x)                                                                                                                 \
        do {                                                                                                                     \
                if (!(x)) {                                                                                                      \
                        fprintf(stdout, "%s:%d: %s\n", __FILE__, __LINE__, #x);                                                           \
                        failures++;                                                                                              \
                }                                                                                                                \
        } while (0)

/* The models trw_check_board() can choose here. */
static MODEL make_model(const char *name) {
        MODEL m = {};
        snprintf(m.name, sizeof(m.name), "%s", name);
        snprintf(m.internal_name, sizeof(m.internal_name), "%s", name);
        return m;
}
static MODEL list[] = {make_model("p55t2p4"), make_model("p55tvp4"),  make_model("p55va"),    make_model("sis496"),
                       make_model("ami486"),  make_model("ami386dx"), make_model("opti802g"), make_model("ami286"),
                       make_model("award286"), make_model("suntac286"), make_model("s1564d"),
                       make_model("vs440fx"), make_model("peak6020")};
extern "C" {
MODEL *models[ROM_MAX];
int romspresent[ROM_MAX];
char *model_get_internal_name() { return list[0].internal_name; }
void pclog(const char *, ...) {}
}

/* What the dialog also uses, but not trw_check_board(). */
bool bios_extract(const void *, size_t, long, std::vector<unsigned char> &, wxString &, wxString &) { return false; }
wxString bios_size_text(long) { return "128 KB"; }
bool bios_import_dialog(wxWindow *, long, wxString &) { return false; }
wxString bios_safe_filename(const wxString &name) { return name; }
std::vector<wxString> bios_installed_files() { return {}; }
wxString bios_save(const wxString &, const wxString &, const std::vector<unsigned char> &, wxString &) { return wxString(); }
bool rom_probe_choose_files(wxWindow *, int, std::vector<std::pair<wxString, wxString>> &, const wxString &) { return false; }
int wx_messagebox(wxWindow *, const wxString &, const wxString &, int) { return wxOK; }

static TrwCheck check(const char *title, const char *chipset, const std::vector<wxString> &superio) {
        TrwBoard board;
        board.title = title;
        board.chipset = chipset;
        if (!superio.empty())
                board.chips.push_back({"Super I/O", superio});
        return trw_check_board(board);
}

/* The warnings that name this text. */
static int warnings(const TrwCheck &c, const char *text) {
        int n = 0;
        for (const wxString &w : c.warnings)
                n += w.Contains(text);
        return n;
}

static bool on(const TrwCheck &c, const char *model) {
        return c.verdict == TRW_COMPATIBLE && c.model >= 0 && !strcmp(models[c.model]->internal_name, model);
}

int main(int argc, char **argv) {
        wxInitializer init;
        for (size_t i = 0; i < sizeof(list) / sizeof(list[0]); i++)
                models[i] = &list[i];

        /* Hardware with no Super I/O of its own: the board's is not there. */
        static const struct {
                const char *chipset, *model;
        } plain[] = {{"SiS 85C496/497", "sis496"}, {"ALi M1429G", "ami486"},     {"OPTi 82C495SLC", "ami386dx"},
                     {"OPTi 82C802G", "opti802g"}, {"C&T NEAT CS8221", "ami286"}, {"C&T 82C235 SCAT", "award286"},
                     {"Suntac ST62C00x (C006) (286)", "suntac286"}, {"Suntac ST62C00x (C008) (286)", "suntac286"}};
        for (const auto &p : plain) {
                TrwCheck c = check("Some board", p.chipset, {"Winbond W83787F"});
                CHECK(on(c, p.model));
                CHECK(warnings(c, "Super I/O") == 1);
                CHECK(warnings(c, "Winbond W83787F") == 1);
                CHECK(warnings(c, "not emulated") == 1);
                /* No Super I/O listed: many of these boards have none. */
                c = check("Some board", p.chipset, {});
                CHECK(on(c, p.model));
                CHECK(warnings(c, "Super I/O") == 0);
        }
        TrwCheck c = check("Some board", "SiS 85C496/497", {"Winbond W83787F", "SMSC FDC37C665"});
        CHECK(warnings(c, "Winbond W83787F, SMSC FDC37C665") == 1);

        /* Hardware with one: the same chip, another, or not listed. */
        c = check("Some board", "Intel 430VX", {"Winbond W83877F"});
        CHECK(on(c, "p55tvp4") && warnings(c, "Super I/O") == 0);
        c = check("Some board", "Intel 430VX", {"SMSC FDC37C932FR"});
        CHECK(on(c, "p55va") && warnings(c, "Super I/O") == 0);
        c = check("Some board", "Intel 430VX", {"ITE IT8671F"});
        CHECK(on(c, "p55tvp4") && warnings(c, "ITE IT8671F") == 1);
        c = check("Some board", "Intel 430VX", {});
        CHECK(on(c, "p55tvp4") && warnings(c, "does not list its Super I/O") == 1);

        /* The very board: it has its own. */
        c = check("ASUS P/I-P55T2P4 (REV 2.x)", "Intel 430HX", {"Winbond W83877F"});
        CHECK(c.verdict == TRW_EXACT && warnings(c, "Super I/O") == 0);

        c = check("NexCom PEAK 6020", "Intel 440FX (Natoma)", {"SMSC FDC37C665GT"});
        CHECK(c.verdict == TRW_EXACT && c.model >= 0 && !strcmp(models[c.model]->internal_name, "peak6020"));
        CHECK(warnings(c, "Super I/O") == 0 && c.bios_size == 0x20000);
        /* It has two Pentium Pros: other boards with the chipset do not run on it. */
        c = check("Some board", "Intel 440FX (Natoma)", {"SMSC FDC37C665GT"});
        CHECK(on(c, "vs440fx"));

        c = check("Protek Suntac 286", "Suntac ST62C00x (C006) (286)", {});
        CHECK(c.verdict == TRW_EXACT && c.model >= 0 && !strcmp(models[c.model]->internal_name, "suntac286"));
        /* Its BIOS is 32 KB; other boards with the chipset have one of 64 KB. */
        CHECK(c.bios_size == -0x10000);
        /* Suntac's other chipsets are other chips. */
        c = check("Some board", "Suntac ST62C201/ST62C203", {});
        CHECK(c.verdict == TRW_UNSUPPORTED);

        /* An XT: its CPU is in a DIP40 socket. So is the 287 of an AT, which has 16-bit slots. */
        static const struct {
                std::vector<wxString> sockets, slots;
                bool xt;
        } buses[] = {{{"1x DIP40"}, {"8x 8-bit ISA"}, true},
                     {{"2x DIP40"}, {}, true},
                     {{"1x PLCC68"}, {"3x 8-bit ISA"}, true},
                     {{"1x DIP40", "1x PLCC68"}, {"6x 16-bit ISA", "2x 8-bit ISA"}, false},
                     {{"1x PLCC68"}, {"6x 16-bit ISA", "2x 8-bit ISA"}, false},
                     {{"1x Socket 7"}, {}, false}};
        for (const auto &b : buses) {
                TrwBoard board;
                board.sockets = b.sockets;
                board.slots = b.slots;
                CHECK(trw_board_is_xt(board) == b.xt);
        }

        /* A board for a backplane (the NexCom PEAK 6020's page): its connector is not a slot. */
        TrwBoard sbc;
        CHECK(trw_parse_board("<title>NexCom PEAK 6020 - The Retro Web</title><div class=\"quick-spec-table\">"
                              "<div>Form factor</div>\n<div>Single Board Computer (338mm x 122mm)</div>"
                              "<div>Expansion slots</div>\n<div class=\"list-table\"><div class=\"list-table-head\">1x&nbsp;</div>"
                              "<div>PICMG 1.0 (PCI/ISA)</div></div></div>",
                              "nexcom-peak-6020", sbc));
        CHECK(sbc.form_factor == "Single Board Computer (338mm x 122mm)");
        CHECK(sbc.slots.size() == 1 && sbc.slots[0] == "1x PICMG 1.0 (PCI/ISA)");
        int peak = -1;
        for (int i = 0; models[i]; i++)
                if (!strcmp(models[i]->internal_name, "peak6020"))
                        peak = i;
        TrwLimits l = trw_board_limits(sbc, peak);
        CHECK(l.slots_known && l.slots.size() == 8 && l.backplane == (2 | 0x10)); /* ISA16, PCI */
        /* and from the machine's configuration */
        trw_save_attribution(sbc, "peak6020");
        l = trw_load_limits();
        CHECK(l.active && l.slots.size() == 8 && l.backplane == (2 | 0x10));
        /* A machine made before: one PCI slot. */
        config_set_string(CFG_MACHINE, (char *)TRW_CONFIG_SECTION, (char *)"slot_layout", (char *)"pci");
        config_set_string(CFG_MACHINE, (char *)TRW_CONFIG_SECTION, (char *)"backplane", (char *)"");
        l = trw_load_limits();
        CHECK(l.slots.size() == 8 && l.backplane == (2 | 0x10));
        /* A board with slots of its own. */
        TrwBoard plain_board;
        plain_board.title = "Some board";
        plain_board.slug = "some-board";
        plain_board.slots = {"1x 16-bit ISA", "1x 32-bit PCI"};
        trw_save_attribution(plain_board, "peak6020");
        l = trw_load_limits();
        CHECK(l.slots.size() == 2 && l.backplane == 0);

        if (failures) {
                fprintf(stdout, "%d check(s) failed\n", failures);
                return 1;
        }
        fprintf(stdout, "motherboard search: all checks passed\n");
        return 0;
}
