#include "wx-trw.h"
#include "wx-bios.h"
#include "wx-romprobe.h"
#include "wx-utils.h"
#include "board-layout.h"

#include <wx/dcmemory.h>
#include <wx/dir.h>
#include <wx/filename.h>
#include <wx/hyperlink.h>
#include <wx/mstream.h>
#include <wx/statline.h>
#include <wx/textfile.h>
#include <wx/wrapsizer.h>
#include <wx/wfstream.h>
#include <wx/zipstrm.h>
#if wxUSE_WEBREQUEST
#include <wx/webrequest.h>
#endif

#include <algorithm>
#include <functional>
#include <memory>
#include <regex>
#include <string>

extern "C" {
#include "ibm.h"
#include "config.h"
#include "cpu.h"
#include "device.h"
#include "mem_bios.h"
#include "model.h"
#include "board_parts.h"
#include "paths.h"
}

/* The Retro Web's robots.txt asks for at least this long between requests. */
#define TRW_REQUEST_INTERVAL_MS 5000
/* Boards fetched within this many days are read from the local cache. */
#define TRW_CACHE_DAYS 30
#define TRW_RESULTS_PER_PAGE 48

wxString TrwBoard::Url() const { return TRW_SITE_URL "/motherboards/s/" + slug; }

/* ---------------------------------------------------------------- HTML parsing */

static std::string decode_entities(const std::string &s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); i++) {
                if (s[i] != '&') {
                        out += s[i];
                        continue;
                }
                size_t end = s.find(';', i);
                if (end == std::string::npos || end - i > 10) {
                        out += s[i];
                        continue;
                }
                std::string ent = s.substr(i + 1, end - i - 1);
                unsigned long code = 0;
                if (ent == "amp")
                        code = '&';
                else if (ent == "lt")
                        code = '<';
                else if (ent == "gt")
                        code = '>';
                else if (ent == "quot")
                        code = '"';
                else if (ent == "apos")
                        code = '\'';
                else if (ent == "nbsp")
                        code = ' ';
                else if (ent.size() > 1 && ent[0] == '#')
                        code = (ent[1] == 'x' || ent[1] == 'X') ? strtoul(ent.c_str() + 2, NULL, 16)
                                                                : strtoul(ent.c_str() + 1, NULL, 10);
                if (!code) {
                        out += s[i];
                        continue;
                }
                wxString ch = wxString(wxUniChar((wxUint32)code));
                out += (const char *)ch.utf8_str();
                i = end;
        }
        return out;
}

/* Text of an HTML fragment: tags removed, entities decoded, white space collapsed. */
static wxString html_text(const std::string &html) {
        std::string s;
        bool in_tag = false;
        for (char c : html) {
                if (c == '<')
                        in_tag = true;
                else if (c == '>' && in_tag) {
                        in_tag = false;
                        s += ' ';
                } else if (!in_tag)
                        s += c;
        }
        s = decode_entities(s);
        std::string out;
        bool space = false;
        for (char c : s) {
                if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
                        space = !out.empty();
                        continue;
                }
                if (space)
                        out += ' ';
                space = false;
                out += c;
        }
        wxString text = wxString::FromUTF8(out.c_str());
        text.Replace(" ,", ",");
        text.Replace("( ", "(");
        text.Replace(" )", ")");
        return text;
}

static bool find_first(const std::string &html, const std::string &pattern, std::string &match, int group = 1) {
        std::smatch m;
        if (!std::regex_search(html, m, std::regex(pattern)))
                return false;
        match = m[group].str();
        return true;
}

static std::vector<wxString> all_texts(const std::string &html, const std::string &pattern) {
        std::vector<wxString> items;
        std::regex re(pattern);
        for (std::sregex_iterator it(html.begin(), html.end(), re), end; it != end; ++it) {
                wxString t = html_text((*it)[1].str());
                if (!t.empty())
                        items.push_back(t);
        }
        return items;
}

/* Entries of one of the "N x item" tables (CPU sockets, expansion slots, I/O ports). */
static std::vector<wxString> list_table(const std::string &html, const std::string &heading) {
        std::string table;
        if (!find_first(html, ">" + heading + R"(\s*</div>\s*<div class="list-table">([\s\S]*?)</div>\s*</div>)", table))
                return {};
        std::vector<wxString> items;
        /* The table was cut at its own closing tags, so the last entry has no "</div>" left. */
        std::regex re(R"(<div class="list-table-head">([\s\S]*?)</div>\s*<div>([\s\S]*?)(?=</div>|$))");
        for (std::sregex_iterator it(table.begin(), table.end(), re), end; it != end; ++it) {
                wxString count = html_text((*it)[1].str());
                wxString name = html_text((*it)[2].str());
                if (name.empty() || name == "Empty")
                        continue;
                items.push_back(count.empty() || count == "?x" ? name : count + " " + name);
        }
        return items;
}

bool trw_parse_search(const wxString &html, std::vector<TrwSearchResult> &results) {
        std::string s = (const char *)html.utf8_str();
        results.clear();
        std::regex re(R"(href="/motherboards/s/([^"?]+)[^"]*">[\s\S]*?<div class="perk-name">([\s\S]*?)</div>)");
        for (std::sregex_iterator it(s.begin(), s.end(), re), end; it != end; ++it) {
                TrwSearchResult r;
                r.slug = wxString::FromUTF8((*it)[1].str().c_str());
                r.title = html_text((*it)[2].str());
                results.push_back(r);
        }
        return s.find("search-form-grid") != std::string::npos;
}

static void parse_bios(const std::string &html, TrwBoard &board) {
        size_t start = html.find("class=\"show-downloads\" id=\"sh-bios\"");
        if (start == std::string::npos)
                return;
        size_t stop = html.find("id=\"sh-driver\"", start);
        std::string section = html.substr(start, stop == std::string::npos ? std::string::npos : stop - start);
        size_t generic_at = section.find("generic BIOS file");

        std::vector<std::pair<size_t, wxString>> vendors;
        std::regex vendor_re(R"(<p class="bios-vendor-header">([\s\S]*?)</p>)");
        for (std::sregex_iterator it(section.begin(), section.end(), vendor_re), end; it != end; ++it) {
                wxString v = html_text((*it)[1].str());
                int dash = v.rfind(" - ") == wxString::npos ? wxNOT_FOUND : (int)v.rfind(" - ");
                vendors.push_back({(size_t)it->position(), dash == wxNOT_FOUND ? v : v.Left(dash)});
        }

        const std::string marker = "<div class=\"list-entry centered";
        size_t pos = section.find(marker);
        while (pos != std::string::npos) {
                size_t next = section.find(marker, pos + marker.size());
                std::string entry = section.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
                size_t entry_pos = pos;
                pos = next;
                if (entry.compare(marker.size(), 6, " head\"") == 0)
                        continue;

                TrwBios bios;
                std::string m;
                if (!find_first(entry, R"(href="(/[^"]+)\")", m))
                        continue; /* nothing to download */
                bios.href = wxString::FromUTF8(m.c_str());
                if (find_first(entry, R"(download="([^"]*)\")", m))
                        bios.filename = html_text(m);
                if (find_first(entry, R"(<div class="monospace">([\s\S]*?)</div>)", m))
                        bios.post_string = html_text(m);
                if (find_first(entry, R"(Core version</div>\s*<div>([\s\S]*?)</div>)", m))
                        bios.core_version = html_text(m);
                if (find_first(entry, R"(<a [^>]*download[^>]*>[\s\S]*?<span>([\s\S]*?)</span>)", m))
                        bios.version = html_text(m);
                for (auto &v : vendors)
                        if (v.first < entry_pos)
                                bios.vendor = v.second;
                bios.generic = generic_at != std::string::npos && entry_pos > generic_at;
                board.bios.push_back(bios);
        }
}

/* A link's path on The Retro Web ("/motherboard/image/x.jpg"), or an empty string if it points
   anywhere else. */
static wxString site_path(const std::string &link) {
        wxString p = wxString::FromUTF8(decode_entities(link).c_str()).Strip(wxString::both);
        if (p.StartsWith(TRW_SITE_URL "/"))
                p = p.Mid(strlen(TRW_SITE_URL));
        if (!p.StartsWith("/") || p.StartsWith("//"))
                return "";
        return p;
}

static void parse_images(const std::string &html, TrwBoard &board) {
        size_t start = html.find("<div class=\"show-images\"");
        if (start == std::string::npos)
                return;
        size_t stop = html.find("<div class=\"disclaimer\"", start);
        std::string section = html.substr(start, stop == std::string::npos ? std::string::npos : stop - start);

        const std::string marker = "<div class=\"show-image\">";
        size_t pos = section.find(marker);
        while (pos != std::string::npos) {
                size_t next = section.find(marker, pos + marker.size());
                std::string entry = section.substr(pos, next == std::string::npos ? std::string::npos : next - pos);
                pos = next;

                TrwImage image;
                std::string m;
                if (!find_first(entry, R"re(<a [^>]*?href="([^"]+)"[^>]*?class="glightbox")re", m))
                        continue;
                image.href = site_path(m);
                if (image.href.empty())
                        continue;
                if (find_first(entry, R"re(<img [^>]*?src="([^"]+)")re", m))
                        image.thumb = site_path(m);
                if (image.thumb.empty())
                        image.thumb = image.href;

                /* The credit is HTML inside the link's data-description attribute. */
                std::string desc;
                if (find_first(entry, R"re(data-description="([^"]*)")re", desc)) {
                        std::regex license_re(R"re(<a [^>]*class=['"]?license-href['"]?[^>]*?href=['"]?([^'" >]+)['"]?[^>]*>([\s\S]*?)</a>)re");
                        std::smatch lm;
                        if (std::regex_search(desc, lm, license_re)) {
                                image.license_name = html_text(lm[2].str());
                                wxString url = wxString::FromUTF8(decode_entities(lm[1].str()).c_str());
                                if (url.StartsWith("https://") || url.StartsWith("http://"))
                                        image.license_url = url;
                                desc = std::regex_replace(desc, license_re, "");
                        }
                        image.author = html_text(desc);
                        if (image.author.StartsWith("Image by "))
                                image.author = image.author.Mid(strlen("Image by "));
                }
                board.images.push_back(image);
        }
}

bool trw_parse_board(const wxString &html, const wxString &slug, TrwBoard &board) {
        std::string s = (const char *)html.utf8_str();
        std::string m;

        board = TrwBoard();
        board.slug = slug;
        if (!find_first(s, R"(<title>([\s\S]*?)</title>)", m))
                return false;
        board.title = html_text(m);
        if (board.title.EndsWith(" - The Retro Web"))
                board.title.RemoveLast(strlen(" - The Retro Web"));
        if (s.find("quick-spec-table") == std::string::npos)
                return false;

        if (find_first(s, R"(>Chipset\s*</div>\s*<div>([\s\S]*?)</div>)", m)) {
                board.chipset = html_text(m);
                if (board.chipset == "Empty" || board.chipset == "Unknown")
                        board.chipset.clear();
        }
        if (find_first(s, R"(>Form factor\s*</div>\s*<div>([\s\S]*?)</div>)", m))
                board.form_factor = html_text(m);
        if (find_first(s, R"(FSB speeds?\s*</div>\s*<div class="tag-container">([\s\S]*?)</div>)", m))
                board.fsb = all_texts(m, R"(<span class="text-block">([\s\S]*?)</span>)");
        if (find_first(s, R"(RAM types?</div>\s*<ul[^>]*>([\s\S]*?)</ul>)", m))
                board.ram_types = all_texts(m, R"(<li>([\s\S]*?)</li>)");
        if (find_first(s, R"(Max RAM size\s*</div>\s*<div class="tag-container">([\s\S]*?)</div>)", m))
                board.max_ram = all_texts(m, R"(<span class="text-block">([\s\S]*?)</span>)");
        board.sockets = list_table(s, "CPU sockets?");
        board.slots = list_table(s, "Expansion slots");
        board.io_ports = list_table(s, "I/O ports");

        size_t chips_at = s.find("<div class=\"chip-list\">");
        if (chips_at != std::string::npos) {
                size_t chips_end = s.find("<!-- CPU family", chips_at);
                std::string chips = s.substr(chips_at, chips_end == std::string::npos ? 20000 : chips_end - chips_at);
                std::regex re(R"(<span>-(?:>|&gt;)\s*([^<]*)</span>\s*<div class="tag-container">([\s\S]*?)</div>)");
                for (std::sregex_iterator it(chips.begin(), chips.end(), re), end; it != end; ++it) {
                        TrwChipGroup group;
                        group.type = html_text((*it)[1].str());
                        group.chips = all_texts((*it)[2].str(), R"(<span class="text-block">([\s\S]*?)</span>)");
                        if (!group.chips.empty())
                                board.chips.push_back(group);
                }
        }

        parse_bios(s, board);
        parse_images(s, board);
        return true;
}

/* ---------------------------------------------------------------- compatibility */

/* The MetaPC models that can stand in for real boards. boards are the normalized titles of the
   boards each model is (see normalize_title); chipsets are keys found in a normalized chipset
   name. The first model whose chipset matches, preferring one with the same Super I/O, provides
   the hardware for another board with that chipset. */
struct TrwBaseModel {
        const char *model;
        const char *chipset_name; /* shown when the user picks the hardware for a board */
        const char *boards[3];
        const char *chipsets[4];
        const char *superio;
        long bios_size; /* as bios_size_wanted(); 0: the model runs only its own ROM set (split or several ROM chips) */
        const char *note;
};

static const char *intel_note = "This MetaPC model emulates Intel's own board logic, so BIOSes made for other "
                                "boards may not start on it.";

static const char *opti802g_note = "MetaPC emulates the chipset (the C plugin opti802g), not the rest of the board: "
                                    "its built-in video, if it has any, is not there, so choose a video card.";

static const char *suntac286_note = "The board's DIP switch that makes the memory past 640 KB extended memory or EMS is in the "
                                    "machine's Board settings.";

static const TrwBaseModel base_models[] = {
        {"p55t2p4", "Intel 430HX", {"asuspip55t2p4"}, {"430hx"}, "w83877f", 0x20000, NULL},
        /* Two Pentiums and an I/O APIC: for this board only, not for other 430HX boards. */
        {"s1564d", "Intel 430HX, dual Pentium", {"tyans1564d"}, {}, "fdc37c669", 0x20000, NULL},
        {"p55tvp4", "Intel 430VX", {"asuspip55tvp4"}, {"430vx"}, "w83877f", 0x20000, NULL},
        {"p55va", "Intel 430VX", {"epoxp55va"}, {"430vx"}, "fdc37c932fr", 0x20000, NULL},
        {"430vx", "Intel 430VX", {"shuttlehot557"}, {"430vx"}, "um8669f", 0x20000, NULL},
        {"endeavor", "Intel 430FX", {"inteladvancedev"}, {"430fx"}, "pc87306", 0x20000, intel_note},
        {"zappa", "Intel 430FX", {"inteladvancedzp"}, {"430fx"}, "pc87306", 0x20000, intel_note},
        {"revenge", "Intel 430LX", {"intelpremierepci"}, {"430lx"}, "fdc37c665", 0x20000, intel_note},
        {"fic_va503p", "VIA Apollo MVP3", {"ficva503"}, {"mvp3"}, "w83877tf", 0x20000, NULL},
        {"vs440fx", "Intel 440FX", {"intelvs440fx"}, {"440fx"}, "pc87307", 0x40000, intel_note},
        /* Two Pentium Pros and an I/O APIC: for this board only. */
        {"peak6020", "Intel 440FX, dual Pentium Pro", {"nexcompeak6020"}, {}, "fdc37c665", 0x20000, NULL},
        {"ga686bx", "Intel 440BX", {"gigabytega686bx"}, {"440bx"}, "w83977tf", 0x40000, NULL},
        {"sis496", "SiS 496/497", {}, {"sis496", "85c496"}, NULL, 0x20000, NULL},
        {"ami486", "ALi M1429", {}, {"m1429", "ali1429"}, NULL, 0x10000, NULL},
        {"ami386dx", "OPTi 82C495", {}, {"82c495", "opti495"}, NULL, 0x10000, NULL},
        {"opti802g", "OPTi 82C802G", {}, {"82c802g", "opti802g"}, NULL, 0x20000, opti802g_note},
        {"dtk386", "C&T NEAT SX", {}, {"neatsx", "cs8281"}, NULL, 0x10000, NULL},
        {"ami286", "C&T NEAT", {}, {"neat", "cs8221"}, NULL, 0x10000, NULL},
        {"kmxc02", "C&T SCAT SX", {}, {"scatsx", "82c836"}, NULL, 0x10000, NULL},
        {"suntac286", "Suntac ST62C00x", {"proteksuntac286"}, {"suntacst62c00x"}, NULL, -0x10000, suntac286_note},
        {"award286", "C&T SCAT", {}, {"scat", "82c235"}, NULL, 0x10000, NULL},
        {"ami386", "Headland HT18/HT21", {}, {"ht18", "ht21"}, NULL, 0x10000, NULL},
        {"tg286m", "Headland HT12", {}, {"ht12"}, NULL, 0x10000, NULL},
        /* No chipset of its own: the IBM XT's logic, for trying XT boards (8088, 8-bit ISA). */
        {"genxt", "XT logic, 8088", {}, {}, NULL, -0x10000, NULL},
        /* Machines whose BIOS spans several ROM chips, so only MetaPC's ROM set fits them. */
        {"pc1512", "Amstrad PC1512", {"amstradpc1512"}, {}, NULL, 0, NULL},
        {"pc1640", "Amstrad PC1640", {"amstradpc1640"}, {}, NULL, 0, NULL},
};

static wxString normalize(const wxString &s, bool drop_parentheses) {
        wxString out;
        int depth = 0;
        for (wxUniChar c : s.Lower()) {
                if (c == '(')
                        depth++;
                else if (c == ')' && depth > 0)
                        depth--;
                else if ((!drop_parentheses || !depth) && ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
                        out += c;
        }
        return out;
}

/* A board title without its revision, e.g. "ASUS P/I-P55T2P4 (REV 2.x)" -> "asuspip55t2p4". */
static wxString normalize_title(const wxString &title) {
        wxString t = normalize(title, true);
        int rev = t.Find("rev");
        if (rev > 0)
                t = t.Left(rev);
        return t;
}

static int find_model(const char *internal_name) {
        for (int c = 0; models[c] != NULL; c++)
                if (!strcmp(models[c]->internal_name, internal_name))
                        return c;
        return -1;
}

long trw_model_bios_size(int model_index) {
        if (model_index < 0)
                return 0;
        for (const TrwBaseModel &b : base_models)
                if (!strcmp(models[model_index]->internal_name, b.model))
                        return b.bios_size;
        return 0;
}

static wxString join(const std::vector<wxString> &items, const wxString &sep = ", ") {
        wxString s;
        for (const wxString &i : items)
                s += (s.empty() ? "" : sep) + i;
        return s;
}

static std::vector<wxString> board_superio(const TrwBoard &board) {
        std::vector<wxString> chips;
        for (const TrwChipGroup &g : board.chips)
                if (g.type.Lower().Contains("super i/o"))
                        chips.insert(chips.end(), g.chips.begin(), g.chips.end());
        return chips;
}

static bool chips_contain(const std::vector<wxString> &chips, const char *part) {
        for (const wxString &c : chips)
                if (normalize(c, false).Contains(part))
                        return true;
        return false;
}

wxString trw_board_part(const TrwBoard &board, int model_index, int kind) {
        if (model_index < 0 || kind != BOARD_PART_SUPERIO) /* The Retro Web does not list flash chips */
                return wxString();
        const char *model = models[model_index]->internal_name;
        std::vector<wxString> chips = board_superio(board);
        for (int i = 1; i < board_part_count(model, kind); i++)
                if (chips_contain(chips, board_part_get(model, kind, i)->internal_name))
                        return board_part_get(model, kind, i)->internal_name;
        return wxString();
}

/* An XT-class board: an 8088/8086 in a DIP40 socket, or only 8-bit slots. With 16-bit ISA slots, what
   goes in the DIP40 socket is the 287 of an AT. */
bool trw_board_is_xt(const TrwBoard &board) {
        for (const wxString &s : board.slots)
                if (s.Lower().Contains("16-bit isa"))
                        return false;
        for (const wxString &s : board.sockets)
                if (s.Lower().Contains("dip40"))
                        return true;
        bool only_8bit = !board.slots.empty();
        for (const wxString &s : board.slots)
                if (!s.Lower().Contains("8-bit"))
                        only_8bit = false;
        return only_8bit;
}

/* The hardware is an XT (no AT bus). */
bool trw_hardware_is_xt(int index) {
        if (index < 0 || index >= trw_hardware_count())
                return false;
        int m = find_model(base_models[index].model);
        return m >= 0 && !(models[m]->flags & MODEL_AT);
}

int trw_hardware_count() { return (int)(sizeof(base_models) / sizeof(base_models[0])); }

wxString trw_hardware_label(int index) {
        if (index < 0 || index >= trw_hardware_count())
                return wxString();
        const TrwBaseModel &b = base_models[index];
        int m = find_model(b.model);
        if (m < 0 || !b.bios_size) /* nothing to run a board BIOS file on */
                return wxString();
        return wxString::Format("%s - as \"%s\" (%s BIOS)", wxString::FromUTF8(b.chipset_name),
                                wxString(models[m]->name), bios_size_text(b.bios_size));
}

TrwCheck trw_check_board(const TrwBoard &board, int forced) {
        TrwCheck check;
        check.verdict = TRW_UNSUPPORTED;
        check.model = -1;
        check.bios_size = 0;
        check.own_rom = false;
        check.rom_set_only = false;

        wxString title = normalize_title(board.title);
        wxString chipset = normalize(board.chipset, false);
        std::vector<wxString> superio = board_superio(board);
        const TrwBaseModel *base = NULL;

        for (const TrwBaseModel &b : base_models) {
                for (const char *key : b.boards)
                        if (key && title == key && find_model(b.model) >= 0) {
                                base = &b;
                                check.verdict = TRW_EXACT;
                        }
                if (base)
                        break;
        }
        if (!base && !chipset.empty()) {
                for (const TrwBaseModel &b : base_models) {
                        bool match = false;
                        for (const char *key : b.chipsets)
                                if (key && chipset.Contains(key))
                                        match = true;
                        if (!match || find_model(b.model) < 0)
                                continue;
                        if (!base || (b.superio && chips_contain(superio, b.superio) &&
                                      !(base->superio && chips_contain(superio, base->superio))))
                                base = &b;
                }
                if (base)
                        check.verdict = TRW_COMPATIBLE;
        }

        if (!base) {
                check.summary = board.chipset.empty()
                                        ? "The Retro Web does not list this board's chipset, so MetaPC cannot tell how to emulate it."
                                        : "MetaPC does not emulate the " + board.chipset + " chipset yet.";
                check.problems.push_back(check.summary);
                if (forced < 0 || forced >= trw_hardware_count() || trw_hardware_label(forced).empty())
                        return check;
                /* The user asked to try the board on hardware of their choice anyway. */
                base = &base_models[forced];
                check.verdict = TRW_FORCED;
        }

        check.model = find_model(base->model);
        check.bios_size = base->bios_size;
        wxString model_name = models[check.model]->name;
        check.own_rom = romspresent[models[check.model]->id] != 0;
        check.rom_set_only = base->bios_size == 0;

        if (check.verdict == TRW_EXACT) {
                check.summary = "MetaPC emulates this board as \"" + model_name + "\".";
                check.good.push_back(check.summary);
                if (check.rom_set_only) {
                        if (check.own_rom)
                                check.good.push_back("Its ROM set is installed. You can use it or ROM files of your own, "
                                                     "one for each of the board's ROM chips.");
                        else
                                check.warnings.push_back("Its ROM set is not installed, so choose ROM files of your own, "
                                                         "one for each of the board's ROM chips.");
                } else if (check.own_rom)
                        check.good.push_back("Its ROM set is installed. You can use it or one of the board's BIOS files.");
                else
                        check.warnings.push_back("Its ROM set is not installed, so choose one of the board's BIOS files.");
        } else if (check.verdict == TRW_FORCED) {
                check.warnings.push_back("You chose to run this board's BIOS on the hardware of \"" + model_name + "\" (" +
                                         wxString::FromUTF8(base->chipset_name) +
                                         "). It will most likely not work: a BIOS only knows how to set up its own "
                                         "board's chipset, and may hang or not start at all.");
        } else {
                check.summary = "The " + board.chipset + " chipset is emulated: MetaPC will run this board's BIOS on the "
                                "hardware of \"" + model_name + "\" (experimental).";
                check.good.push_back(check.summary);
                if (base->superio) {
                        if (chips_contain(superio, base->superio) || !trw_board_part(board, check.model, BOARD_PART_SUPERIO).empty())
                                check.good.push_back("Its Super I/O (" + join(superio) + ") is emulated too.");
                        else
                                check.warnings.push_back(
                                        superio.empty()
                                                ? wxString("The Retro Web does not list its Super I/O chip. The BIOS may not "
                                                           "find the floppy, serial or parallel ports.")
                                                : "Its Super I/O (" + join(superio) +
                                                          ") differs from the emulated board's, so the BIOS may not find "
                                                          "the floppy, serial or parallel ports.");
                } else if (!superio.empty())
                        check.warnings.push_back("Its Super I/O (" + join(superio) +
                                                 ") is not emulated: the floppy, serial and parallel ports stay at their "
                                                 "standard addresses, whatever the BIOS sets them to.");
                if (base->note)
                        check.warnings.push_back(base->note);
        }

        static const char *onboard[] = {"audio", "sound", "video", "graphic", "vga", "scsi", "network", "ethernet", "lan", NULL};
        for (const TrwChipGroup &g : board.chips) {
                wxString type = g.type.Lower();
                for (int i = 0; onboard[i]; i++)
                        if (type.Contains(onboard[i])) {
                                check.warnings.push_back("Onboard " + g.type + " (" + join(g.chips) +
                                                         ") is not emulated; add an expansion card instead.");
                                break;
                        }
        }

        if (!check.rom_set_only && (!check.own_rom || check.verdict != TRW_EXACT)) {
                if (board.bios.empty())
                        check.warnings.push_back("The Retro Web has no BIOS file for this board: choose "
                                                 "a " + bios_size_text(check.bios_size) + " BIOS file of your own.");
                else
                        check.good.push_back("MetaPC needs a " + bios_size_text(check.bios_size) +
                                             " BIOS image; it is checked after downloading, or when you choose a file of your own.");
        }
        return check;
}

/* ---------------------------------------------------------------- local files */

static wxString trw_dir() {
        wxFileName dir = wxFileName::DirName(wxString(pcem_path));
        dir.AppendDir("trw");
        return dir.GetPath(wxPATH_GET_VOLUME | wxPATH_GET_SEPARATOR);
}

static wxString board_dir(const wxString &slug) {
        wxFileName dir = wxFileName::DirName(trw_dir());
        dir.AppendDir(slug);
        return dir.GetPath(wxPATH_GET_VOLUME | wxPATH_GET_SEPARATOR);
}

static bool safe_slug(const wxString &slug) {
        if (slug.empty() || slug.length() > 200 || slug.StartsWith("."))
                return false;
        for (wxUniChar c : slug)
                if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                      c == '_' || c == ','))
                        return false;
        return true;
}

/* The version number changes whenever the format does, so older caches are fetched again. */
static const char *cache_header = "# MetaPC cache (format 3) of a motherboard page on The Retro Web (" TRW_SITE_URL ").";
/* The format before, without the form factor: enough for the slots of a machine made then. */
static const char *old_cache_header = "# MetaPC cache (format 2) of a motherboard page on The Retro Web (" TRW_SITE_URL ").";

/* The parsed board is cached as tab-separated lines, with the source and licence on top. */
static void save_board_cache(const TrwBoard &b) {
        if (!safe_slug(b.slug) || !wxFileName::Mkdir(board_dir(b.slug), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL))
                return;
        wxTextFile f(board_dir(b.slug) + "board.txt");
        if (f.Exists())
                f.Open();
        else
                f.Create();
        f.Clear();
        f.AddLine(cache_header);
        f.AddLine("# Data from The Retro Web, " + b.Url() + ", licensed " TRW_LICENSE_NAME " (" TRW_LICENSE_URL ").");
        f.AddLine("# Adapted by MetaPC into a machine configuration.");
        auto line = [&f](const wxString &key, const std::vector<wxString> &values) {
                wxString s = key;
                for (const wxString &v : values)
                        s += "\t" + v;
                f.AddLine(s);
        };
        line("title", {b.title});
        line("chipset", {b.chipset});
        line("form_factor", {b.form_factor});
        for (const TrwChipGroup &g : b.chips) {
                std::vector<wxString> v = {g.type};
                v.insert(v.end(), g.chips.begin(), g.chips.end());
                line("chips", v);
        }
        line("sockets", b.sockets);
        line("fsb", b.fsb);
        line("ram_types", b.ram_types);
        line("max_ram", b.max_ram);
        line("slots", b.slots);
        line("io_ports", b.io_ports);
        for (const TrwBios &bios : b.bios)
                line("bios", {bios.vendor, bios.post_string, bios.core_version, bios.version, bios.href, bios.filename,
                              bios.generic ? "1" : "0"});
        for (const TrwImage &image : b.images)
                line("image", {image.href, image.thumb, image.author, image.license_name, image.license_url});
        f.Write(wxTextFileType_None, wxConvUTF8);
}

static bool load_board_cache(const wxString &slug, TrwBoard &b, bool old_format = false) {
        if (!safe_slug(slug))
                return false;
        wxFileName fn(board_dir(slug) + "board.txt");
        if (!fn.FileExists() || (wxDateTime::Now() - fn.GetModificationTime()).GetDays() > TRW_CACHE_DAYS)
                return false;
        wxTextFile f(fn.GetFullPath());
        if (!f.Open(wxConvUTF8) || f.GetLineCount() == 0 ||
            (f.GetLine(0) != cache_header && !(old_format && f.GetLine(0) == old_cache_header)))
                return false;
        b = TrwBoard();
        b.slug = slug;
        for (size_t i = 0; i < f.GetLineCount(); i++) {
                wxString l = f.GetLine(i);
                if (l.StartsWith("#"))
                        continue;
                wxArrayString p = wxSplit(l, '\t', 0);
                if (p.empty())
                        continue;
                std::vector<wxString> v(p.begin() + 1, p.end());
                wxString key = p[0];
                if (key == "title" && v.size() > 0)
                        b.title = v[0];
                else if (key == "chipset" && v.size() > 0)
                        b.chipset = v[0];
                else if (key == "form_factor" && v.size() > 0)
                        b.form_factor = v[0];
                else if (key == "chips" && v.size() > 1)
                        b.chips.push_back({v[0], std::vector<wxString>(v.begin() + 1, v.end())});
                else if (key == "sockets")
                        b.sockets = v;
                else if (key == "fsb")
                        b.fsb = v;
                else if (key == "ram_types")
                        b.ram_types = v;
                else if (key == "max_ram")
                        b.max_ram = v;
                else if (key == "slots")
                        b.slots = v;
                else if (key == "io_ports")
                        b.io_ports = v;
                else if (key == "bios" && v.size() >= 7)
                        b.bios.push_back({v[0], v[1], v[2], v[3], v[4], v[5], v[6] == "1"});
                else if (key == "image" && v.size() >= 5)
                        b.images.push_back({v[0], v[1], v[2], v[3], v[4]});
        }
        return !b.title.empty();
}

/* Picks the BIOS image out of a download (a zip, or the image itself) and saves it in the
   board's folder. Returns the saved path, or an empty string and an error. */
static wxString store_bios(const wxMemoryBuffer &data, const TrwBoard &board, const TrwBios &bios, long wanted_size,
                           wxString &error) {
        if (!safe_slug(board.slug)) {
                error = "This board's address on The Retro Web is not one MetaPC can use.";
                return "";
        }
        std::vector<unsigned char> image;
        wxString name;
        if (!bios_extract(data.GetData(), data.GetDataLen(), wanted_size, image, name, error))
                return "";
        if (name.empty())
                name = bios.filename;
        wxString path = bios_save(board_dir(board.slug), name, image, error);
        if (!path.empty()) {
                /* which file each download became, so the machine settings can offer it again */
                wxTextFile f(board_dir(board.slug) + "downloads.txt");
                if (f.Exists() ? f.Open(wxConvUTF8) : f.Create()) {
                        for (size_t i = f.GetLineCount(); i-- > 0;)
                                if (f.GetLine(i).BeforeFirst('\t') == bios.href)
                                        f.RemoveLine(i);
                        f.AddLine(bios.href + "\t" + wxFileName(path).GetFullName());
                        f.Write(wxTextFileType_None, wxConvUTF8);
                }
        }
        return path;
}

wxString trw_downloaded_bios(const TrwBoard &board, int index) {
        if (!safe_slug(board.slug) || index < 0 || index >= (int)board.bios.size())
                return wxString();
        wxTextFile f(board_dir(board.slug) + "downloads.txt");
        if (!f.Exists() || !f.Open(wxConvUTF8))
                return wxString();
        for (size_t i = 0; i < f.GetLineCount(); i++) {
                wxString l = f.GetLine(i);
                if (l.BeforeFirst('\t') != board.bios[index].href)
                        continue;
                /* only a plain name, kept in the board's own folder */
                wxString name = l.AfterFirst('\t');
                if (name.empty() || name != wxFileName(name).GetFullName())
                        return wxString();
                wxString path = board_dir(board.slug) + name;
                return wxFileExists(path) ? path : wxString();
        }
        return wxString();
}

/* The board's slug in its page's address ("https://theretroweb.com/motherboards/s/x" -> "x"). */
static wxString slug_of(const wxString &url) {
        wxString prefix = TRW_SITE_URL "/motherboards/s/";
        return url.StartsWith(prefix) ? url.Mid(prefix.length()) : wxString();
}

bool trw_cached_board(const wxString &url, TrwBoard &board) { return load_board_cache(slug_of(url), board); }

wxString trw_bios_label(const TrwBios &b) {
        wxString label = b.vendor;
        if (!b.core_version.empty())
                label += " " + b.core_version;
        if (!b.version.empty() && b.version != "[unknown]")
                label += " - " + b.version;
        if (!b.post_string.empty())
                label += " (" + b.post_string + ")";
        if (b.generic)
                label += " [generic for the chipset]";
        return label.Strip(wxString::both);
}

/* ---------------------------------------------------------------- attribution */

/* "256MB", "1GB", "512KB (with ...)" -> KB, or 0. */
static long parse_size_kb(const wxString &s) {
        double value;
        wxString t = s.Strip(wxString::both);
        size_t i = 0;
        while (i < t.length() && (wxIsdigit(t[i]) || t[i] == '.'))
                i++;
        if (!i || !t.Left(i).ToCDouble(&value))
                return 0;
        wxString unit = t.Mid(i).Strip(wxString::leading).Upper();
        if (unit.StartsWith("GB"))
                return (long)(value * 1024 * 1024);
        if (unit.StartsWith("MB"))
                return (long)(value * 1024);
        if (unit.StartsWith("KB"))
                return (long)value;
        return 0;
}

/* "66MHz", "33.3MHz" -> MHz, or 0. */
static double parse_mhz(const wxString &s) {
        double value;
        wxString t = s.Strip(wxString::both);
        size_t i = 0;
        while (i < t.length() && (wxIsdigit(t[i]) || t[i] == '.'))
                i++;
        if (!i || !t.Left(i).ToCDouble(&value) || !t.Mid(i).Strip(wxString::leading).Upper().StartsWith("MHZ"))
                return 0;
        return value;
}

static void cfg_set(const char *name, const wxString &value) {
        config_set_string(CFG_MACHINE, (char *)TRW_CONFIG_SECTION, (char *)name, (char *)(const char *)value.utf8_str());
}

static wxString cfg_get(const char *name) {
        char *v = config_get_string(CFG_MACHINE, (char *)TRW_CONFIG_SECTION, (char *)name, NULL);
        return v ? wxString::FromUTF8(v) : wxString();
}

/* What a machine made from a board records about it: its source and licence, and the limits it
   sets on the machine. */
void trw_board_io(const TrwBoard &board, board_io_t *io) {
        std::vector<std::string> items;
        for (const wxString &item : board.io_ports)
                items.push_back(std::string(item.utf8_str()));
        std::vector<const char *> list;
        for (const std::string &item : items)
                list.push_back(item.c_str());
        board_io_from_trw(list.data(), (int)list.size(), io);
}

static BoardLayout trw_layout(const TrwBoard &board) {
        std::vector<std::string> lines;
        for (const wxString &slot : board.slots)
                lines.push_back(std::string(slot.utf8_str()));
        return board_layout_from_trw(lines, std::string(board.form_factor.utf8_str()));
}

static std::vector<std::pair<const char *, wxString>> attribution_values(const TrwBoard &board,
                                                                         const char *model_internal_name) {
        std::vector<std::pair<const char *, wxString>> v;
        v.push_back({"board", board.title});
        v.push_back({"url", board.Url()});
        v.push_back({"license", "Board data from The Retro Web (" TRW_SITE_URL "), " TRW_LICENSE_NAME " (" TRW_LICENSE_URL
                                "), adapted by MetaPC into this machine configuration"});
        v.push_back({"model", model_internal_name});

        wxString fsb;
        for (const wxString &f : board.fsb) {
                double mhz = parse_mhz(f);
                if (mhz > 0)
                        fsb += (fsb.empty() ? "" : ",") + wxString::FromCDouble(mhz);
        }
        v.push_back({"fsb", fsb});

        long max_kb = 0;
        for (const wxString &m : board.max_ram)
                max_kb = std::max(max_kb, parse_size_kb(m));
        v.push_back({"max_ram_kb", max_kb ? wxString::Format("%ld", max_kb) : wxString()});

        /* The board's slots, one by one; empty when The Retro Web lists none. And the buses of its connector
           when they are on a backplane or a riser card ("isa16,pci"), or "none". */
        BoardLayout layout = trw_layout(board), buses;
        for (int bus : {BOARD_BUS_ISA8, BOARD_BUS_ISA16, BOARD_BUS_PCI})
                if (layout.backplane & bus)
                        buses.slots.push_back(bus);
        v.push_back({"slot_layout", wxString::FromUTF8(board_layout_to_string(layout).c_str())});
        v.push_back({"backplane", layout.backplane ? wxString::FromUTF8(board_layout_to_string(buses).c_str()) : wxString("none")});

        /* Its ports (board_io_load reads them): the emulated board gives no more. */
        board_io_t io;
        trw_board_io(board, &io);
        v.push_back({"serial_ports", wxString::Format("%d", io.serial)});
        v.push_back({"parallel_ports", wxString::Format("%d", io.parallel)});
        v.push_back({"game_port", wxString::Format("%d", io.gameport)});
        v.push_back({"keyboard_port", wxString::Format("%d", io.keyboard)});
        v.push_back({"ps2_mouse_port", wxString::Format("%d", io.ps2_mouse)});
        return v;
}

void trw_save_attribution(const TrwBoard &board, const char *model_internal_name) {
        trw_clear_attribution();
        for (const auto &kv : attribution_values(board, model_internal_name))
                cfg_set(kv.first, kv.second);
}

static TrwLimits limits_from(const std::function<wxString(const char *)> &get) {
        TrwLimits l;
        l.active = false;
        l.model = -1;
        l.max_ram_kb = 0;
        l.slots_known = false;
        l.backplane = 0;

        l.board = get("board");
        l.url = get("url");
        wxString model_name = get("model");
        if (l.board.empty() || model_name.empty())
                return l;
        l.model = find_model(model_name.utf8_str());
        l.active = l.model >= 0;

        for (const wxString &f : wxSplit(get("fsb"), ',', 0)) {
                double mhz;
                if (f.ToCDouble(&mhz) && mhz > 0)
                        l.fsb.push_back(mhz);
        }
        if (!get("max_ram_kb").ToLong(&l.max_ram_kb))
                l.max_ram_kb = 0;
        /* Machines made before MetaPC kept every slot have only the slot types ("isa16,pci"), and those made
           before it knew of backplanes have the board's connector as a slot: their board's cached page has the
           slots, if it is still there, or the emulated board if that one is for a backplane. */
        BoardLayout layout = board_layout_from_string(std::string(get("slot_layout").utf8_str()));
        for (int bus : board_layout_from_string(std::string(get("backplane").utf8_str())).slots)
                layout.backplane |= bus;
        if (layout.slots.empty() || get("backplane").empty()) {
                wxString slug = l.url.AfterLast('/');
                TrwBoard cached;
                BoardLayout found;
                if (safe_slug(slug) && load_board_cache(slug, cached, true))
                        found = trw_layout(cached);
                if (!found.backplane && l.active && get("backplane").empty()) {
                        BoardLayout own = board_layout_for_model(models[l.model]->internal_name, BoardClass());
                        if (own.backplane)
                                found = own;
                }
                if (layout.slots.empty() || found.backplane)
                        layout = found;
        }
        if (layout.slots.empty())
                layout = board_layout_from_string(std::string(get("slots").utf8_str()));
        l.slots = layout.slots;
        l.slots_known = !layout.slots.empty();
        l.backplane = layout.backplane;
        return l;
}

TrwLimits trw_load_limits() { return limits_from([](const char *name) { return cfg_get(name); }); }

TrwLimits trw_board_limits(const TrwBoard &board, int model_index) {
        auto values = attribution_values(board, models[model_index]->internal_name);
        return limits_from([&values](const char *name) {
                for (const auto &kv : values)
                        if (!strcmp(kv.first, name))
                                return kv.second;
                return wxString();
        });
}

bool trw_cpu_fits(const TrwLimits &limits, const CPU *cpu) {
        if (!limits.active || limits.fsb.empty())
                return true;
        /* The bus clock is the core clock over the multiplier. MetaPC rounds some multipliers
           (1.5 is stored as 2), so on PCI boards it is also checked as 2 or 3 times the PCI clock. */
        std::vector<double> candidates;
        if (cpu->multi > 0)
                candidates.push_back(cpu->rspeed / 1e6 / cpu->multi);
        if (cpu->pci_speed > 0) {
                candidates.push_back(cpu->pci_speed * 2 / 1e6);
                candidates.push_back(cpu->pci_speed * 3 / 1e6);
        }
        if (candidates.empty())
                candidates.push_back(cpu->rspeed / 1e6);
        for (double bus : candidates)
                for (double f : limits.fsb)
                        if (bus > f * 0.95 && bus < f * 1.05)
                                return true;
        return false;
}

void trw_clear_attribution() { config_free_section(CFG_MACHINE, (char *)TRW_CONFIG_SECTION); }

#if wxUSE_WEBREQUEST

/* ---------------------------------------------------------------- board images */

/* Local copy of an image (or of its thumbnail) in the board's folder. */
static wxString image_file(const wxString &slug, const wxString &path, bool thumb) {
        wxFileName dir = wxFileName::DirName(board_dir(slug));
        dir.AppendDir("images");
        return dir.GetPath(wxPATH_GET_VOLUME | wxPATH_GET_SEPARATOR) + (thumb ? "thumb-" : "") + bios_safe_filename(path);
}

/* Scales an image down to fit in max, keeping its shape. */
static wxImage fit_image(const wxImage &img, const wxSize &max) {
        double scale = std::min((double)max.x / img.GetWidth(), (double)max.y / img.GetHeight());
        if (scale >= 1.0)
                return img;
        return img.Scale(std::max(1, (int)(img.GetWidth() * scale)), std::max(1, (int)(img.GetHeight() * scale)),
                         wxIMAGE_QUALITY_HIGH);
}

#ifdef wxHAS_SVG
/* An SVG drawing, rendered to fit in max. The site shows drawings on white, so the transparent
   background is filled with white. */
static bool decode_svg(const char *data, size_t len, const wxSize &max, wxImage &out) {
        std::string svg(data, len);
        std::string tag, m;
        if (!find_first(svg.substr(0, 65536), R"((<svg[\s>][^>]*>))", tag))
                return false;
        double w = 0, h = 0;
        if (find_first(tag, R"(\swidth=["']([0-9.]+))", m))
                w = atof(m.c_str());
        if (find_first(tag, R"(\sheight=["']([0-9.]+))", m))
                h = atof(m.c_str());
        if ((w <= 0 || h <= 0) && find_first(tag, R"(viewBox=["']\s*[-0-9.]+[\s,]+[-0-9.]+[\s,]+([0-9.]+)[\s,]+[0-9.]+)", m)) {
                w = atof(m.c_str());
                if (find_first(tag, R"(viewBox=["']\s*[-0-9.]+[\s,]+[-0-9.]+[\s,]+[0-9.]+[\s,]+([0-9.]+))", m))
                        h = atof(m.c_str());
        }
        if (w <= 0 || h <= 0) {
                w = 4;
                h = 3;
        }
        double scale = std::min(max.x / w, max.y / h);
        wxSize size(std::max(1, (int)(w * scale)), std::max(1, (int)(h * scale)));
        wxBitmapBundle bundle = wxBitmapBundle::FromSVG(svg.c_str(), size);
        if (!bundle.IsOk())
                return false;
        wxImage img = bundle.GetBitmap(size).ConvertToImage();
        if (!img.IsOk())
                return false;
        if (img.HasAlpha()) {
                unsigned char *rgb = img.GetData(), *alpha = img.GetAlpha();
                for (int i = 0; i < img.GetWidth() * img.GetHeight(); i++)
                        for (int c = 0; c < 3; c++)
                                rgb[i * 3 + c] = (unsigned char)((rgb[i * 3 + c] * alpha[i] + 255 * (255 - alpha[i])) / 255);
                img.ClearAlpha();
        }
        out = img;
        return true;
}
#endif

/* Decodes a downloaded image (a photo, or an SVG drawing) and scales it to fit in max. */
static bool decode_image(const void *data, size_t len, const wxSize &max, wxImage &out) {
        if (!len)
                return false;
        std::string head((const char *)data, std::min(len, (size_t)4096));
        if (head.find("<svg") != std::string::npos) {
#ifdef wxHAS_SVG
                return decode_svg((const char *)data, len, max, out);
#else
                return false;
#endif
        }
        wxLogNull no_log; /* a failed decode is reported by the caller */
        wxMemoryInputStream in(data, len);
        wxImage img;
        if (!img.LoadFile(in, wxBITMAP_TYPE_ANY) || !img.IsOk())
                return false;
        out = fit_image(img, max);
        return true;
}

static bool load_image_file(const wxString &path, const wxSize &max, wxImage &out) {
        if (!wxFileName::FileExists(path))
                return false;
        wxFile f;
        if (!f.Open(path))
                return false;
        wxFileOffset len = f.Length();
        if (len <= 0 || len > 64 * 1024 * 1024)
                return false;
        std::vector<unsigned char> data((size_t)len);
        if (f.Read(data.data(), (size_t)len) != (ssize_t)len)
                return false;
        return decode_image(data.data(), data.size(), max, out);
}

static void save_image_file(const wxString &path, const wxMemoryBuffer &data) {
        if (!wxFileName::Mkdir(wxFileName(path).GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL))
                return;
        wxFile out;
        if (out.Create(path, true))
                out.Write(data.GetData(), data.GetDataLen());
}

/* "By <author>, <licence>", with the licence linked to its text. */
static void add_image_credit(wxWindow *parent, wxSizer *sizer, const TrwImage &image, int flags, int border) {
        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        wxString by = image.author.empty() ? wxString("Author not listed") : "By " + image.author;
        if (!image.license_name.empty())
                by += ",";
        wxStaticText *t = new wxStaticText(parent, wxID_ANY, by);
        t->SetFont(t->GetFont().Smaller());
        row->Add(t, 0, wxALIGN_CENTER_VERTICAL);
        if (!image.license_name.empty()) {
                wxWindow *license = image.license_url.empty()
                                            ? (wxWindow *)new wxStaticText(parent, wxID_ANY, image.license_name)
                                            : (wxWindow *)new wxHyperlinkCtrl(parent, wxID_ANY, image.license_name,
                                                                              image.license_url);
                license->SetFont(license->GetFont().Smaller());
                row->Add(license, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, parent->FromDIP(3));
        }
        sizer->Add(row, 0, flags, border);
}

/* Shows one of the board's images at full size, or as large as the screen allows. */
static void show_image(wxWindow *parent, const wxImage &img, const TrwBoard &board, int index) {
        const TrwImage &info = board.images[index];
        wxDialog dlg(parent, wxID_ANY,
                     wxString::Format("%s - image %d of %d", board.title, index + 1, (int)board.images.size()),
                     wxDefaultPosition, wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);
        int pad = dlg.FromDIP(10);
        sizer->Add(new wxStaticBitmap(&dlg, wxID_ANY, wxBitmap(img)), 1, wxALIGN_CENTER | wxALL, pad);
        wxBoxSizer *bottom = new wxBoxSizer(wxHORIZONTAL);
        add_image_credit(&dlg, bottom, info, wxALIGN_CENTER_VERTICAL, 0);
        wxStaticText *source = new wxStaticText(&dlg, wxID_ANY, "- from");
        source->SetFont(source->GetFont().Smaller());
        bottom->Add(source, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, dlg.FromDIP(4));
        wxHyperlinkCtrl *page = new wxHyperlinkCtrl(&dlg, wxID_ANY, "The Retro Web", board.Url());
        page->SetFont(page->GetFont().Smaller());
        bottom->Add(page, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, dlg.FromDIP(3));
        bottom->AddStretchSpacer();
        bottom->Add(new wxButton(&dlg, wxID_CANCEL, "Close"), 0, wxALIGN_CENTER_VERTICAL);
        sizer->Add(bottom, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
        dlg.SetSizerAndFit(sizer);
        dlg.CentreOnScreen();
        dlg.ShowModal();
}

/* ---------------------------------------------------------------- search dialog */

static wxLongLong last_request_ms = 0;

class MotherboardSearchDialog : public wxDialog {
    public:
        MotherboardSearchDialog(wxWindow *parent, TrwSelection &selection);
        ~MotherboardSearchDialog();

    private:
        enum Kind { KIND_NONE, KIND_SEARCH, KIND_BOARD, KIND_BIOS, KIND_THUMB, KIND_IMAGE };
        enum ThumbState { THUMB_WANTED, THUMB_LOADING, THUMB_DONE, THUMB_FAILED };
        enum { BIOS_OWN_ROM = -1, BIOS_LOCAL_FILE = -2, BIOS_LOCAL_ROMS = -3, BIOS_INSTALLED = -100 };

        TrwSelection &selection;
        wxTextCtrl *search;
        wxButton *search_button;
        wxListBox *results_list;
        wxButton *prev_button, *next_button;
        wxStaticText *page_label;
        wxScrolledWindow *details;
        wxStaticText *status;
        wxButton *page_button, *use_button;
        wxChoice *bios_choice;

        wxTimer wait_timer;
        wxWebRequest request;
        Kind pending_kind;
        wxString pending_url;

        wxString query;
        int page;
        std::vector<TrwSearchResult> results;
        bool have_board;
        TrwBoard board;
        wxString board_url;   /* page of the board being loaded */
        wxString board_error; /* why it could not be loaded, shown in place of its details */
        TrwCheck check;
        int forced_hardware; /* hardware the user chose to try a board MetaPC cannot emulate on, or -1 */
        /* choice item -> board.bios index, BIOS_OWN_ROM, BIOS_LOCAL_FILE, BIOS_LOCAL_ROMS, or
           BIOS_INSTALLED - i for installed_bios[i] */
        std::vector<int> bios_index;
        std::vector<wxString> installed_bios; /* MetaPC's own images, as bios_installed_files() */
        int pending_bios;            /* board.bios index being downloaded */
        bool done;

        /* The gallery: thumbnails are fetched one at a time in the background, after anything the
           user asked for, and kept in the board's folder. */
        wxStaticText *gallery_status;
        std::vector<wxStaticBitmap *> thumb_ctrls;
        std::vector<ThumbState> thumb_state;
        int pending_image; /* board.images index being downloaded */

        void Fetch(Kind kind, const wxString &url);
        void CancelPending();
        void StartPending();
        void OnWaitTimer(wxTimerEvent &);
        void OnWebRequest(wxWebRequestEvent &evt);
        void SetBusy(const wxString &message);
        void SetIdle(const wxString &message);

        void StartSearch(int new_page);
        void SearchDone(const wxString &html);
        void SelectResult();
        void BoardDone(const wxString &html);
        void BoardFailed(const wxString &message);
        void ShowBoard();
        void UseBoard();
        void BiosDone(const wxMemoryBuffer &data);

        wxSize ThumbSize() const { return FromDIP(wxSize(250, 188)); }
        void AddGallery(wxSizer *sizer);
        void SetThumb(int index, const wxImage &img);
        void NextThumb();
        void ThumbDone(const wxMemoryBuffer &data, bool ok);
        void OpenImage(int index);
        void ImageDone(const wxMemoryBuffer &data);
};

MotherboardSearchDialog::MotherboardSearchDialog(wxWindow *parent, TrwSelection &selection)
        : wxDialog(parent, wxID_ANY, "New machine by motherboard", wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
          selection(selection), bios_choice(NULL), wait_timer(this), pending_kind(KIND_NONE), page(1), have_board(false),
          forced_hardware(-1), pending_bios(-1), done(false), gallery_status(NULL), pending_image(-1) {
        wxInitAllImageHandlers();
        wxBoxSizer *main = new wxBoxSizer(wxVERTICAL);

        wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
        row->Add(new wxStaticText(this, wxID_ANY, "Model or part number:"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP(6));
        search = new wxTextCtrl(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
        search->SetHint("e.g. P55T2P4, GA-586HX, 486VL");
        row->Add(search, 1, wxALIGN_CENTER_VERTICAL);
        search_button = new wxButton(this, wxID_ANY, "Search");
        row->Add(search_button, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP(6));
        main->Add(row, 0, wxEXPAND | wxALL, FromDIP(10));

        wxStaticText *hint = new wxStaticText(
                this, wxID_ANY,
                "Searches the motherboards on The Retro Web. Type the model without the manufacturer. Pick a board to "
                "see whether MetaPC can emulate it.");
        hint->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        hint->Wrap(FromDIP(900));
        main->Add(hint, 0, wxLEFT | wxRIGHT | wxBOTTOM, FromDIP(10));

        wxBoxSizer *body = new wxBoxSizer(wxHORIZONTAL);
        wxBoxSizer *left = new wxBoxSizer(wxVERTICAL);
        results_list = new wxListBox(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(320, 380)));
        left->Add(results_list, 1, wxEXPAND);
        wxBoxSizer *pager = new wxBoxSizer(wxHORIZONTAL);
        prev_button = new wxButton(this, wxID_ANY, "< Previous");
        next_button = new wxButton(this, wxID_ANY, "Next >");
        page_label = new wxStaticText(this, wxID_ANY, "");
        pager->Add(prev_button, 0);
        pager->Add(page_label, 1, wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(6));
        pager->Add(next_button, 0);
        left->Add(pager, 0, wxEXPAND | wxTOP, FromDIP(6));
        body->Add(left, 0, wxEXPAND | wxRIGHT, FromDIP(10));

        details = new wxScrolledWindow(this, wxID_ANY, wxDefaultPosition, FromDIP(wxSize(560, 380)), wxVSCROLL | wxBORDER_THEME);
        details->SetScrollRate(0, FromDIP(10));
        body->Add(details, 1, wxEXPAND);
        main->Add(body, 1, wxEXPAND | wxLEFT | wxRIGHT, FromDIP(10));

        status = new wxStaticText(this, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
        main->Add(status, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(10));

        main->Add(new wxStaticLine(this), 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP(10));
        wxBoxSizer *credit = new wxBoxSizer(wxHORIZONTAL);
        credit->Add(new wxStaticText(this, wxID_ANY, "Motherboard data from"), 0, wxALIGN_CENTER_VERTICAL);
        credit->Add(new wxHyperlinkCtrl(this, wxID_ANY, "The Retro Web", TRW_SITE_URL), 0,
                    wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
        credit->Add(new wxStaticText(this, wxID_ANY, "under"), 0, wxALIGN_CENTER_VERTICAL);
        credit->Add(new wxHyperlinkCtrl(this, wxID_ANY, TRW_LICENSE_NAME, TRW_LICENSE_URL), 0,
                    wxALIGN_CENTER_VERTICAL | wxLEFT | wxRIGHT, FromDIP(4));
        credit->Add(new wxStaticText(this, wxID_ANY, "- adapted by MetaPC, which does not include or redistribute it."), 0,
                    wxALIGN_CENTER_VERTICAL);
        main->Add(credit, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(10));

        wxBoxSizer *buttons = new wxBoxSizer(wxHORIZONTAL);
        page_button = new wxButton(this, wxID_ANY, "Open board page");
        buttons->Add(page_button, 0);
        buttons->AddStretchSpacer();
        use_button = new wxButton(this, wxID_OK, "Use this board");
        buttons->Add(use_button, 0, wxRIGHT, FromDIP(6));
        buttons->Add(new wxButton(this, wxID_CANCEL, "Cancel"), 0);
        main->Add(buttons, 0, wxEXPAND | wxALL, FromDIP(10));

        SetSizerAndFit(main);
        CentreOnParent();

        search_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { StartSearch(1); });
        search->Bind(wxEVT_TEXT_ENTER, [this](wxCommandEvent &) { StartSearch(1); });
        prev_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { StartSearch(page - 1); });
        next_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { StartSearch(page + 1); });
        results_list->Bind(wxEVT_LISTBOX, [this](wxCommandEvent &) { SelectResult(); });
        page_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) {
                if (have_board)
                        wxLaunchDefaultBrowser(board.Url());
        });
        use_button->Bind(wxEVT_BUTTON, [this](wxCommandEvent &) { UseBoard(); });
        Bind(wxEVT_TIMER, &MotherboardSearchDialog::OnWaitTimer, this, wait_timer.GetId());
        Bind(wxEVT_WEBREQUEST_STATE, &MotherboardSearchDialog::OnWebRequest, this);

        ShowBoard();
        SetIdle("");
        search->SetFocus();
}

MotherboardSearchDialog::~MotherboardSearchDialog() {
        wait_timer.Stop();
        if (request.IsOk() && request.GetState() == wxWebRequest::State_Active)
                request.Cancel();
}

void MotherboardSearchDialog::SetBusy(const wxString &message) {
        status->SetLabel(message);
        search_button->Disable();
        prev_button->Disable();
        next_button->Disable();
        use_button->Disable();
}

void MotherboardSearchDialog::SetIdle(const wxString &message) {
        status->SetLabel(message);
        search_button->Enable();
        prev_button->Enable(!query.empty() && page > 1);
        next_button->Enable(!query.empty() && (int)results.size() >= TRW_RESULTS_PER_PAGE);
        page_label->SetLabel(query.empty() ? wxString() : wxString::Format("Page %d", page));
        use_button->Enable(have_board && check.Usable());
        page_button->Enable(have_board);
}

/* Starts a request once The Retro Web's crawl delay has passed since the previous one. */
void MotherboardSearchDialog::Fetch(Kind kind, const wxString &url) {
        CancelPending();
        pending_kind = kind;
        pending_url = url;
        wxLongLong wait = last_request_ms + TRW_REQUEST_INTERVAL_MS - wxGetLocalTimeMillis();
        if (wait > 0) {
                if (kind != KIND_THUMB)
                        SetBusy(wxString::Format("Waiting %d s before asking The Retro Web again, as the site asks...",
                                                 (int)((wait.GetValue() + 999) / 1000)));
                wait_timer.StartOnce((int)wait.GetValue());
        } else
                StartPending();
}

/* Drops the request that is waiting or running. A thumbnail it was fetching is fetched later. */
void MotherboardSearchDialog::CancelPending() {
        wait_timer.Stop();
        if (request.IsOk() && request.GetState() == wxWebRequest::State_Active)
                request.Cancel();
        if (pending_kind == KIND_THUMB && pending_image >= 0 && pending_image < (int)thumb_state.size() &&
            thumb_state[pending_image] == THUMB_LOADING)
                thumb_state[pending_image] = THUMB_WANTED;
        pending_kind = KIND_NONE;
}

void MotherboardSearchDialog::OnWaitTimer(wxTimerEvent &) { StartPending(); }

void MotherboardSearchDialog::StartPending() {
        last_request_ms = wxGetLocalTimeMillis();
        request = wxWebSession::GetDefault().CreateRequest(this, pending_url);
        if (!request.IsOk()) {
                if (pending_kind == KIND_THUMB) {
                        ThumbDone(wxMemoryBuffer(), false);
                        return;
                }
                pending_kind = KIND_NONE;
                SetIdle("Could not connect to The Retro Web.");
                return;
        }
        request.SetHeader("User-Agent", "MetaPC/" PCEM_VERSION_STRING " (+https://github.com/PSF1/metapc)");
        if (pending_kind == KIND_BIOS || pending_kind == KIND_THUMB || pending_kind == KIND_IMAGE)
                request.SetHeader("Accept", "*/*");
        if (pending_kind != KIND_THUMB)
                SetBusy(pending_kind == KIND_SEARCH  ? "Searching The Retro Web..."
                        : pending_kind == KIND_BOARD ? "Reading the board's page on The Retro Web..."
                        : pending_kind == KIND_IMAGE ? "Downloading the image from The Retro Web..."
                                                     : "Downloading the BIOS from The Retro Web...");
        request.Start();
}

static wxMemoryBuffer read_response(wxWebResponse &response) {
        wxMemoryBuffer data;
        wxInputStream *in = response.GetStream();
        char buf[16384];
        while (in && in->CanRead()) {
                in->Read(buf, sizeof(buf));
                size_t n = in->LastRead();
                if (!n)
                        break;
                data.AppendData(buf, n);
        }
        return data;
}

void MotherboardSearchDialog::OnWebRequest(wxWebRequestEvent &evt) {
        /* Events of a request that was replaced or dropped meanwhile are of no use. */
        if (!request.IsOk() || evt.GetRequest().GetId() != request.GetId() || pending_kind == KIND_NONE)
                return;
        Kind kind = pending_kind;
        wxWebRequest::State state = evt.GetState();
        if (state != wxWebRequest::State_Completed && state != wxWebRequest::State_Failed &&
            state != wxWebRequest::State_Unauthorized)
                return;
        pending_kind = KIND_NONE;

        if (kind == KIND_THUMB) {
                wxWebResponse response = evt.GetResponse();
                bool ok = state == wxWebRequest::State_Completed && response.IsOk() && response.GetStatus() == 200;
                ThumbDone(ok ? read_response(response) : wxMemoryBuffer(), ok);
                return;
        }

        if (state == wxWebRequest::State_Completed) {
                wxWebResponse response = evt.GetResponse();
                if (!response.IsOk() || response.GetStatus() != 200) {
                        wxString message = wxString::Format("The Retro Web answered with an error (HTTP %d).",
                                                            response.IsOk() ? response.GetStatus() : 0);
                        if (kind == KIND_BOARD)
                                BoardFailed(message);
                        else
                                SetIdle(message);
                }
                else if (kind == KIND_BIOS)
                        BiosDone(read_response(response));
                else if (kind == KIND_IMAGE)
                        ImageDone(read_response(response));
                else if (kind == KIND_SEARCH)
                        SearchDone(response.AsString());
                else
                        BoardDone(response.AsString());
        } else {
                wxString message = state == wxWebRequest::State_Failed
                                           ? "Could not reach The Retro Web: " + evt.GetErrorDescription()
                                           : wxString("The Retro Web refused the request.");
                if (kind == KIND_BOARD)
                        BoardFailed(message);
                else
                        SetIdle(message);
        }

        /* What the user asked for is done: go on with the board's thumbnails. */
        NextThumb();
}

void MotherboardSearchDialog::StartSearch(int new_page) {
        wxString q = search->GetValue().Strip(wxString::both);
        if (q.empty()) {
                SetIdle("Type a model or part number to search.");
                return;
        }
        if (new_page < 1)
                new_page = 1;
        query = q;
        page = new_page;
        wxString encoded;
        wxScopedCharBuffer utf8 = q.utf8_str();
        for (const char *p = utf8.data(); *p; p++) {
                unsigned char c = (unsigned char)*p;
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                    c == '_' || c == '~')
                        encoded += (char)c;
                else
                        encoded += wxString::Format("%%%02X", c);
        }
        wxString url = wxString::Format(TRW_SITE_URL "/motherboards?name=%s&itemsPerPage=%d&page=%d", encoded,
                               TRW_RESULTS_PER_PAGE, page);
        Fetch(KIND_SEARCH, url);
}

void MotherboardSearchDialog::SearchDone(const wxString &html) {
        std::vector<TrwSearchResult> found;
        if (!trw_parse_search(html, found)) {
                results.clear();
                results_list->Clear();
                SetIdle("The Retro Web's search page could not be read; the site may have changed.");
                return;
        }
        results = found;
        results_list->Clear();
        for (const TrwSearchResult &r : results)
                results_list->Append(r.title);
        SetIdle(results.empty() ? wxString("No boards match. Type the model without the manufacturer.")
                                : wxString::Format("%d boards on this page. Pick one to check it.", (int)results.size()));
}

void MotherboardSearchDialog::SelectResult() {
        int sel = results_list->GetSelection();
        if (sel < 0 || sel >= (int)results.size())
                return;
        const TrwSearchResult &r = results[sel];
        board_url = TRW_SITE_URL "/motherboards/s/" + r.slug;
        board_error.clear();
        if (!safe_slug(r.slug)) {
                CancelPending();
                BoardFailed("This board's address on The Retro Web has characters MetaPC does not accept.");
                return;
        }
        TrwBoard cached;
        if (load_board_cache(r.slug, cached)) {
                board = cached;
                forced_hardware = -1;
                have_board = true;
                ShowBoard();
                SetIdle("Board read from the local copy of its page on The Retro Web.");
                NextThumb();
                return;
        }
        have_board = false;
        ShowBoard();
        board.slug = r.slug;
        Fetch(KIND_BOARD, board_url);
}

/* Clears the details of the board shown before and says, there, why this one could not be loaded. */
void MotherboardSearchDialog::BoardFailed(const wxString &message) {
        have_board = false;
        board_error = message;
        ShowBoard();
        SetIdle(message);
}

void MotherboardSearchDialog::BoardDone(const wxString &html) {
        TrwBoard parsed;
        wxString slug = pending_url.AfterLast('/');
        if (!trw_parse_board(html, slug, parsed)) {
                BoardFailed("The board's page could not be read: it does not have the layout MetaPC knows, or the "
                            "site may have changed.");
                return;
        }
        board = parsed;
        forced_hardware = -1;
        have_board = true;
        save_board_cache(board);
        ShowBoard();
        SetIdle("");
}

static void add_field(wxWindow *parent, wxFlexGridSizer *grid, const wxString &label, const wxString &value) {
        if (value.empty())
                return;
        wxStaticText *l = new wxStaticText(parent, wxID_ANY, label);
        l->SetFont(l->GetFont().Bold());
        grid->Add(l, 0, wxALIGN_TOP);
        wxStaticText *v = new wxStaticText(parent, wxID_ANY, value);
        v->Wrap(parent->FromDIP(400));
        grid->Add(v, 1, wxEXPAND);
}

void MotherboardSearchDialog::ShowBoard() {
        CancelPending();
        details->Freeze();
        details->DestroyChildren();
        bios_choice = NULL;
        bios_index.clear();
        gallery_status = NULL;
        thumb_ctrls.clear();
        thumb_state.clear();
        pending_image = -1;
        wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);
        int pad = FromDIP(10);

        if (!have_board) {
                if (!board_error.empty()) {
                        wxStaticText *heading = new wxStaticText(details, wxID_ANY, "The board could not be loaded");
                        heading->SetFont(heading->GetFont().Bold().Scaled(1.15f));
                        heading->SetForegroundColour(wxColour(180, 0, 0));
                        sizer->Add(heading, 0, wxLEFT | wxRIGHT | wxTOP, pad);
                        wxStaticText *t = new wxStaticText(details, wxID_ANY, wxString::FromUTF8("\xE2\x9C\x96 ") + board_error);
                        t->SetForegroundColour(wxColour(180, 0, 0));
                        t->Wrap(FromDIP(520));
                        sizer->Add(t, 0, wxLEFT | wxRIGHT | wxTOP, pad);
                        if (!board_url.empty()) {
                                sizer->Add(new wxStaticText(details, wxID_ANY, "Page:"), 0, wxLEFT | wxRIGHT | wxTOP, pad);
                                sizer->Add(new wxHyperlinkCtrl(details, wxID_ANY, board_url, board_url), 0, wxLEFT | wxRIGHT, pad);
                        }
                } else {
                        wxStaticText *t = new wxStaticText(
                                details, wxID_ANY,
                                board_url.empty() ? wxString("Search for a board and pick it from the list.")
                                                  : "Loading the board from The Retro Web...\n" + board_url);
                        t->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                        sizer->Add(t, 0, wxALL, pad);
                }
                details->SetSizer(sizer, true);
                details->FitInside();
                details->Scroll(0, 0);
                details->Thaw();
                details->Layout();
                details->Refresh();
                use_button->Disable();
                return;
        }

        check = trw_check_board(board, forced_hardware);

        wxStaticText *title = new wxStaticText(details, wxID_ANY, board.title);
        title->SetFont(title->GetFont().Bold().Scaled(1.3f));
        sizer->Add(title, 0, wxLEFT | wxRIGHT | wxTOP, pad);
        sizer->Add(new wxHyperlinkCtrl(details, wxID_ANY, board.Url(), board.Url()), 0, wxLEFT | wxRIGHT, pad);

        /* The verdict comes first, so the answer is visible without scrolling. */
        wxColour colour = check.verdict == TRW_EXACT        ? wxColour(0, 120, 0)
                          : check.verdict == TRW_COMPATIBLE ? wxColour(170, 100, 0)
                                                            : wxColour(180, 0, 0);
        wxString heading = check.verdict == TRW_EXACT        ? "Can be emulated"
                           : check.verdict == TRW_COMPATIBLE ? "Can be emulated (experimental)"
                                                             : "Cannot be emulated";
        wxStaticText *verdict = new wxStaticText(details, wxID_ANY, heading);
        verdict->SetFont(verdict->GetFont().Bold().Scaled(1.15f));
        verdict->SetForegroundColour(colour);
        sizer->Add(verdict, 0, wxLEFT | wxRIGHT | wxTOP, pad);
        auto bullets = [&](const std::vector<wxString> &items, const wxString &mark, const wxColour &c) {
                for (const wxString &i : items) {
                        wxStaticText *t = new wxStaticText(details, wxID_ANY, mark + " " + i);
                        if (c.IsOk())
                                t->SetForegroundColour(c);
                        t->Wrap(FromDIP(520));
                        sizer->Add(t, 0, wxLEFT | wxRIGHT | wxTOP, FromDIP(4) + pad / 2);
                }
        };
        bullets(check.good, wxString::FromUTF8("\xE2\x9C\x94"), wxNullColour);
        bullets(check.warnings, wxString::FromUTF8("\xE2\x9A\xA0"), wxColour(170, 100, 0));
        bullets(check.problems, wxString::FromUTF8("\xE2\x9C\x96"), wxColour(180, 0, 0));

        /* A board MetaPC cannot emulate can still be tried on the hardware of an emulated chipset. */
        if (check.verdict == TRW_UNSUPPORTED || check.verdict == TRW_FORCED) {
                wxStaticText *l = new wxStaticText(details, wxID_ANY, "Try it anyway (unsupported)");
                l->SetFont(l->GetFont().Bold());
                sizer->Add(l, 0, wxLEFT | wxRIGHT | wxTOP, pad);
                wxChoice *hardware = new wxChoice(details, wxID_ANY);
                std::vector<int> hardware_index;
                hardware->Append("No: do not use this board");
                hardware_index.push_back(-1);
                /* only hardware of the board's class: an XT board on XT logic, an AT board on an AT chipset */
                bool xt = trw_board_is_xt(board);
                for (int i = 0; i < trw_hardware_count(); i++) {
                        wxString label = trw_hardware_label(i);
                        if (label.empty() || trw_hardware_is_xt(i) != xt)
                                continue;
                        hardware->Append("Emulated chipset: " + label);
                        hardware_index.push_back(i);
                        if (i == forced_hardware)
                                hardware->SetSelection(hardware->GetCount() - 1);
                }
                if (hardware->GetSelection() == wxNOT_FOUND)
                        hardware->SetSelection(0);
                sizer->Add(hardware, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad / 2 + FromDIP(2));
                wxStaticText *note = new wxStaticText(
                        details, wxID_ANY,
                        "Runs the board's BIOS on the hardware of an emulated chipset. It will most likely not work; "
                        "pick the chipset closest to the board's, with a BIOS of the size it takes.");
                note->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                note->Wrap(FromDIP(520));
                sizer->Add(note, 0, wxLEFT | wxRIGHT | wxTOP, pad / 2);
                hardware->Bind(wxEVT_CHOICE, [this, hardware_index](wxCommandEvent &evt) {
                        int sel = evt.GetSelection();
                        forced_hardware = (sel >= 0 && sel < (int)hardware_index.size()) ? hardware_index[sel] : -1;
                        /* The choice is rebuilt with the rest of the board's details: not from its own event. */
                        CallAfter([this]() {
                                ShowBoard();
                                SetIdle("");
                                NextThumb();
                        });
                });
        }

        if (check.Usable()) {
                wxStaticText *l = new wxStaticText(details, wxID_ANY, "BIOS");
                l->SetFont(l->GetFont().Bold());
                sizer->Add(l, 0, wxLEFT | wxRIGHT | wxTOP, pad);
                bios_choice = new wxChoice(details, wxID_ANY);
                if (check.verdict == TRW_EXACT && check.own_rom) {
                        bios_choice->Append("MetaPC's ROM set for " + wxString(models[check.model]->name));
                        bios_index.push_back(BIOS_OWN_ROM);
                }
                for (int pass = 0; pass < 2 && !check.rom_set_only; pass++)
                        for (size_t i = 0; i < board.bios.size(); i++) {
                                const TrwBios &b = board.bios[i];
                                if (b.generic != (pass == 1))
                                        continue;
                                bios_choice->Append(trw_bios_label(b));
                                bios_index.push_back((int)i);
                        }
                /* MetaPC's own images (its test BIOS) load on any board that takes a BIOS file */
                installed_bios = check.rom_set_only ? std::vector<wxString>() : bios_installed_files();
                for (size_t i = 0; i < installed_bios.size(); i++) {
                        bios_choice->Append("MetaPC: " + wxFileName(installed_bios[i]).GetFullName());
                        bios_index.push_back(BIOS_INSTALLED - (int)i);
                }
                if (check.rom_set_only) {
                        bios_choice->Append("Custom: ROM files on this computer...");
                        bios_index.push_back(BIOS_LOCAL_ROMS);
                } else {
                        bios_choice->Append("Custom: a BIOS file on this computer...");
                        bios_index.push_back(BIOS_LOCAL_FILE);
                }
                if (bios_choice->GetCount())
                        bios_choice->SetSelection(0);
                sizer->Add(bios_choice, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, pad / 2 + FromDIP(2));
                wxStaticText *note = new wxStaticText(
                        details, wxID_ANY,
                        "Board BIOS files are downloaded from The Retro Web when you use the board and kept in MetaPC's "
                        "trw folder. A file of your own (an image or a zip) is copied into MetaPC's bios folder. BIOS "
                        "images belong to their makers.");
                note->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
                note->Wrap(FromDIP(520));
                sizer->Add(note, 0, wxLEFT | wxRIGHT | wxTOP, pad / 2);
        }

        wxStaticText *spec = new wxStaticText(details, wxID_ANY, "Specifications (from The Retro Web)");
        spec->SetFont(spec->GetFont().Bold());
        sizer->Add(spec, 0, wxLEFT | wxRIGHT | wxTOP, pad);
        wxFlexGridSizer *grid = new wxFlexGridSizer(2, FromDIP(4), FromDIP(10));
        grid->AddGrowableCol(1, 1);
        add_field(details, grid, "Chipset", board.chipset.empty() ? wxString("Not listed") : board.chipset);
        for (const TrwChipGroup &g : board.chips)
                add_field(details, grid, g.type, join(g.chips));
        add_field(details, grid, "CPU socket", join(board.sockets));
        add_field(details, grid, "FSB", join(board.fsb));
        add_field(details, grid, "RAM", join(board.ram_types));
        add_field(details, grid, "Max RAM", join(board.max_ram));
        if (!board.form_factor.empty())
                add_field(details, grid, "Form factor", board.form_factor);
        add_field(details, grid, "Expansion slots",
                  join(board.slots) + (trw_layout(board).backplane ? wxString(board.slots.empty() ? "" : "\n") +
                                                                             "On a backplane or riser card: choose how many in "
                                                                             "the motherboard's settings."
                                                                   : wxString()));
        add_field(details, grid, "I/O ports", join(board.io_ports));
        sizer->Add(grid, 0, wxEXPAND | wxALL, pad);

        AddGallery(sizer);

        details->SetSizer(sizer, true);
        details->FitInside();
        details->Scroll(0, 0);
        details->Thaw();
        details->Layout();
}

void MotherboardSearchDialog::UseBoard() {
        if (!have_board || !check.Usable())
                return;
        selection.board = board;
        selection.model = check.model;
        selection.bios_path.clear();
        selection.rom_files.clear();

        int sel = bios_choice ? bios_choice->GetSelection() : wxNOT_FOUND;
        if (sel == wxNOT_FOUND || sel >= (int)bios_index.size()) {
                wx_messagebox(this, "Choose a BIOS for the board.", "MetaPC", wxOK | wxICON_INFORMATION);
                return;
        }
        if (bios_index[sel] == BIOS_OWN_ROM) {
                done = true;
                EndModal(wxID_OK);
                return;
        }
        if (bios_index[sel] == BIOS_LOCAL_ROMS) {
                /* The chips The Retro Web lists for the board help tell the files apart. */
                wxString parts;
                for (const TrwChipGroup &g : board.chips)
                        if (g.type.Lower() == "rom")
                                parts += (parts.empty() ? "" : ", ") + join(g.chips);
                if (!rom_probe_choose_files(this, check.model, selection.rom_files, parts))
                        return;
                done = true;
                EndModal(wxID_OK);
                return;
        }
        if (bios_index[sel] <= BIOS_INSTALLED) {
                selection.bios_path = installed_bios[BIOS_INSTALLED - bios_index[sel]];
                done = true;
                EndModal(wxID_OK);
                return;
        }
        if (bios_index[sel] == BIOS_LOCAL_FILE) {
                wxString path;
                if (!bios_import_dialog(this, check.bios_size, path))
                        return;
                selection.bios_path = path;
                done = true;
                EndModal(wxID_OK);
                return;
        }
        const TrwBios &bios = board.bios[bios_index[sel]];
        /* Only follow links on The Retro Web itself. */
        if (!bios.href.StartsWith("/") || bios.href.StartsWith("//")) {
                SetIdle("This BIOS link does not point to The Retro Web.");
                return;
        }
        pending_bios = bios_index[sel];
        Fetch(KIND_BIOS, TRW_SITE_URL + bios.href);
}

void MotherboardSearchDialog::BiosDone(const wxMemoryBuffer &data) {
        if (pending_bios < 0 || pending_bios >= (int)board.bios.size()) {
                SetIdle("");
                return;
        }
        wxString error;
        wxString path = store_bios(data, board, board.bios[pending_bios], check.bios_size, error);
        if (path.empty()) {
                SetIdle("This BIOS cannot be used.");
                wx_messagebox(this, error + "\n\nChoose another BIOS for the board.", "MetaPC", wxOK | wxICON_WARNING);
                return;
        }
        selection.bios_path = path;
        SetIdle("");
        done = true;
        EndModal(wxID_OK);
}

/* Photos and drawings of the board, each with its credit; a click shows it full size. */
void MotherboardSearchDialog::AddGallery(wxSizer *sizer) {
        int pad = FromDIP(10);
        wxStaticText *heading = new wxStaticText(details, wxID_ANY, "Images (from The Retro Web)");
        heading->SetFont(heading->GetFont().Bold());
        sizer->Add(heading, 0, wxLEFT | wxRIGHT, pad);
        gallery_status = new wxStaticText(details, wxID_ANY,
                                          board.images.empty() ? "The Retro Web has no images of this board." : "");
        gallery_status->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
        sizer->Add(gallery_status, 0, wxLEFT | wxRIGHT | wxTOP, pad / 2);
        if (board.images.empty()) {
                sizer->AddSpacer(pad);
                return;
        }

        wxWrapSizer *gallery = new wxWrapSizer(wxHORIZONTAL);
        wxSize thumb = ThumbSize();
        wxBitmap blank(thumb);
        {
                wxMemoryDC dc(blank);
                dc.SetBackground(wxBrush(wxSystemSettings::GetColour(wxSYS_COLOUR_BTNFACE)));
                dc.Clear();
        }
        for (size_t i = 0; i < board.images.size(); i++) {
                const TrwImage &image = board.images[i];
                wxBoxSizer *cell = new wxBoxSizer(wxVERTICAL);
                wxStaticBitmap *bmp = new wxStaticBitmap(details, wxID_ANY, blank);
                bmp->SetCursor(wxCursor(wxCURSOR_HAND));
                bmp->SetToolTip("Click to see the image full size");
                bmp->Bind(wxEVT_LEFT_UP, [this, i](wxMouseEvent &) { OpenImage((int)i); });
                cell->Add(bmp, 0);
                add_image_credit(details, cell, image, wxTOP, FromDIP(2));
                gallery->Add(cell, 0, wxRIGHT | wxBOTTOM, pad);
                thumb_ctrls.push_back(bmp);

                wxImage img;
                bool cached = load_image_file(image_file(board.slug, image.thumb, true), thumb, img);
                thumb_state.push_back(cached ? THUMB_DONE : THUMB_WANTED);
                if (cached)
                        bmp->SetBitmap(wxBitmap(img));
        }
        sizer->Add(gallery, 0, wxLEFT | wxRIGHT | wxTOP, pad);
}

void MotherboardSearchDialog::SetThumb(int index, const wxImage &img) {
        if (index < 0 || index >= (int)thumb_ctrls.size())
                return;
        thumb_ctrls[index]->SetBitmap(wxBitmap(img));
        details->Layout();
        details->FitInside();
}

/* Starts fetching the next thumbnail that is not on disk, unless a request is waiting or running. */
void MotherboardSearchDialog::NextThumb() {
        if (done || !have_board || !gallery_status || pending_kind != KIND_NONE || wait_timer.IsRunning() ||
            (request.IsOk() && request.GetState() == wxWebRequest::State_Active))
                return;
        int failed = 0;
        for (size_t i = 0; i < thumb_state.size(); i++) {
                if (thumb_state[i] == THUMB_FAILED)
                        failed++;
                if (thumb_state[i] != THUMB_WANTED)
                        continue;
                const wxString &path = board.images[i].thumb;
                if (!path.StartsWith("/") || path.StartsWith("//")) {
                        thumb_state[i] = THUMB_FAILED;
                        failed++;
                        continue;
                }
                thumb_state[i] = THUMB_LOADING;
                pending_image = (int)i;
                gallery_status->SetLabel(wxString::Format("Loading image %d of %d from The Retro Web...", (int)i + 1,
                                                          (int)thumb_state.size()));
                Fetch(KIND_THUMB, TRW_SITE_URL + path);
                return;
        }
        if (thumb_state.empty())
                return;
        gallery_status->SetLabel(failed ? wxString::Format("%d of the images could not be loaded.", failed)
                                        : wxString("Click an image to see it full size."));
}

void MotherboardSearchDialog::ThumbDone(const wxMemoryBuffer &data, bool ok) {
        pending_kind = KIND_NONE;
        int i = pending_image;
        pending_image = -1;
        if (i >= 0 && i < (int)thumb_state.size()) {
                wxImage img;
                if (ok && decode_image(data.GetData(), data.GetDataLen(), ThumbSize(), img)) {
                        save_image_file(image_file(board.slug, board.images[i].thumb, true), data);
                        SetThumb(i, img);
                        thumb_state[i] = THUMB_DONE;
                } else {
                        thumb_state[i] = THUMB_FAILED;
                        thumb_ctrls[i]->SetToolTip("This image could not be loaded. Click to try the full-size image.");
                }
        }
        NextThumb();
}

/* The largest an image is shown: most of the screen. */
static wxSize viewer_size() {
        wxRect screen = wxGetClientDisplayRect();
        return wxSize(std::max(200, screen.width * 9 / 10 - 40), std::max(150, screen.height * 85 / 100 - 120));
}

void MotherboardSearchDialog::OpenImage(int index) {
        if (!have_board || index < 0 || index >= (int)board.images.size())
                return;
        const TrwImage &image = board.images[index];
        wxImage img;
        if (load_image_file(image_file(board.slug, image.href, false), viewer_size(), img)) {
                show_image(this, img, board, index);
                return;
        }
        if (!image.href.StartsWith("/") || image.href.StartsWith("//")) {
                SetIdle("This image's link does not point to The Retro Web.");
                return;
        }
        Fetch(KIND_IMAGE, TRW_SITE_URL + image.href);
        pending_image = index;
}

void MotherboardSearchDialog::ImageDone(const wxMemoryBuffer &data) {
        int i = pending_image;
        pending_image = -1;
        if (i < 0 || i >= (int)board.images.size()) {
                SetIdle("");
                return;
        }
        wxImage img;
        if (!decode_image(data.GetData(), data.GetDataLen(), viewer_size(), img)) {
                SetIdle("The image could not be read; MetaPC may not know its format.");
                return;
        }
        save_image_file(image_file(board.slug, board.images[i].href, false), data);
        SetIdle("");
        show_image(this, img, board, i);
}

bool trw_choose_motherboard(wxWindow *parent, TrwSelection &selection) {
        MotherboardSearchDialog dlg(parent, selection);
        return dlg.ShowModal() == wxID_OK;
}

/* One request to The Retro Web outside the search dialog, after the pause the site asks for
   since the previous one. It deletes itself when done; owner going away drops the answer. */
class TrwFetch : public wxEvtHandler {
      public:
        TrwFetch(wxWindow *owner, const wxString &url, bool binary,
                 std::function<void(bool, const wxMemoryBuffer &, const wxString &)> done)
            : owner(owner), url(url), binary(binary), done(done), timer(this) {
                Bind(wxEVT_WEBREQUEST_STATE, &TrwFetch::OnState, this);
                Bind(wxEVT_TIMER, [this](wxTimerEvent &) { Start(); });
                wxLongLong wait = last_request_ms + TRW_REQUEST_INTERVAL_MS - wxGetLocalTimeMillis();
                if (wait > 0)
                        timer.StartOnce((int)wait.GetValue());
                else
                        Start();
        }

      private:
        wxWeakRef<wxWindow> owner;
        wxString url;
        bool binary;
        std::function<void(bool, const wxMemoryBuffer &, const wxString &)> done;
        wxTimer timer;
        wxWebRequest request;

        void Start() {
                last_request_ms = wxGetLocalTimeMillis();
                request = wxWebSession::GetDefault().CreateRequest(this, url);
                if (!request.IsOk()) {
                        Finish(false, wxMemoryBuffer(), "Could not connect to The Retro Web.");
                        return;
                }
                request.SetHeader("User-Agent", "MetaPC/" PCEM_VERSION_STRING " (+https://github.com/PSF1/metapc)");
                if (binary)
                        request.SetHeader("Accept", "*/*");
                request.Start();
        }
        void OnState(wxWebRequestEvent &evt) {
                wxWebRequest::State state = evt.GetState();
                if (state == wxWebRequest::State_Completed) {
                        wxWebResponse response = evt.GetResponse();
                        if (response.IsOk() && response.GetStatus() == 200)
                                Finish(true, read_response(response), wxString());
                        else
                                Finish(false, wxMemoryBuffer(),
                                       wxString::Format("The Retro Web answered with an error (HTTP %d).",
                                                        response.IsOk() ? response.GetStatus() : 0));
                } else if (state == wxWebRequest::State_Failed || state == wxWebRequest::State_Unauthorized)
                        Finish(false, wxMemoryBuffer(),
                               state == wxWebRequest::State_Failed ? "Could not reach The Retro Web: " + evt.GetErrorDescription()
                                                                   : wxString("The Retro Web refused the request."));
        }
        void Finish(bool ok, const wxMemoryBuffer &data, const wxString &error) {
                if (owner)
                        done(ok, data, error);
                wxTheApp->ScheduleForDestruction(this);
        }
};

void trw_fetch_board(wxWindow *owner, const wxString &url,
                     std::function<void(bool, const TrwBoard &, const wxString &)> done) {
        wxString slug = slug_of(url);
        if (!safe_slug(slug)) {
                done(false, TrwBoard(), "This board's address on The Retro Web is not one MetaPC can use.");
                return;
        }
        new TrwFetch(owner, url, false, [slug, done](bool ok, const wxMemoryBuffer &data, const wxString &error) {
                TrwBoard board;
                if (!ok) {
                        done(false, board, error);
                        return;
                }
                wxString html = wxString::FromUTF8((const char *)data.GetData(), data.GetDataLen());
                if (!trw_parse_board(html, slug, board)) {
                        done(false, board, "MetaPC could not read the board's page on The Retro Web.");
                        return;
                }
                save_board_cache(board);
                done(true, board, wxString());
        });
}

void trw_fetch_bios(wxWindow *owner, const TrwBoard &board, int index, long wanted_size,
                    std::function<void(bool, const wxString &, const wxString &)> done) {
        if (index < 0 || index >= (int)board.bios.size()) {
                done(false, wxString(), "There is no such BIOS file.");
                return;
        }
        const TrwBios &bios = board.bios[index];
        /* Only follow links on The Retro Web itself. */
        if (!bios.href.StartsWith("/") || bios.href.StartsWith("//")) {
                done(false, wxString(), "This BIOS link does not point to The Retro Web.");
                return;
        }
        new TrwFetch(owner, TRW_SITE_URL + bios.href, true,
                     [board, bios, wanted_size, done](bool ok, const wxMemoryBuffer &data, const wxString &error) {
                             if (!ok) {
                                     done(false, wxString(), error);
                                     return;
                             }
                             wxString why;
                             wxString path = store_bios(data, board, bios, wanted_size, why);
                             done(!path.empty(), path, why);
                     });
}

#else

bool trw_choose_motherboard(wxWindow *parent, TrwSelection &selection) {
        wx_messagebox(parent, "This build of MetaPC cannot connect to The Retro Web (wxWidgets was built without web requests).",
                      "MetaPC", wxOK | wxICON_WARNING);
        return false;
}

void trw_fetch_board(wxWindow *owner, const wxString &url,
                     std::function<void(bool, const TrwBoard &, const wxString &)> done) {
        done(false, TrwBoard(), "This build of MetaPC cannot connect to The Retro Web.");
}

void trw_fetch_bios(wxWindow *owner, const TrwBoard &board, int index, long wanted_size,
                    std::function<void(bool, const wxString &, const wxString &)> done) {
        done(false, wxString(), "This build of MetaPC cannot connect to The Retro Web.");
}

#endif
