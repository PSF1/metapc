#ifndef _WX_TRW_H_
#define _WX_TRW_H_

#include <wx/wxprec.h>
#ifndef WX_PRECOMP
#include <wx/wx.h>
#endif

#include <vector>

/* Motherboard lookups on The Retro Web (https://theretroweb.com), used to create a machine
   from a real board. MetaPC ships none of its data: everything is fetched when the user asks
   for it, cached on the user's computer and credited to The Retro Web under CC BY-SA 4.0. */

#define TRW_SITE_URL "https://theretroweb.com"
#define TRW_LICENSE_NAME "CC BY-SA 4.0"
#define TRW_LICENSE_URL "https://creativecommons.org/licenses/by-sa/4.0/"
/* Section of a machine's configuration that records the board it was created from. */
#define TRW_CONFIG_SECTION "The Retro Web"

struct TrwSearchResult {
        wxString slug;
        wxString title;
};

struct TrwBios {
        wxString vendor;
        wxString post_string;
        wxString core_version;
        wxString version;
        wxString href;     /* download path on the site */
        wxString filename; /* name the site gives the download */
        bool generic;      /* a generic BIOS for the board's chipset, not one for this board */
};

struct TrwChipGroup {
        wxString type;
        std::vector<wxString> chips;
};

/* A photo or drawing of the board. Each one has its own author and licence. */
struct TrwImage {
        wxString href;         /* full-size image path on the site */
        wxString thumb;        /* thumbnail path on the site */
        wxString author;
        wxString license_name; /* empty if the site lists none */
        wxString license_url;
};

struct TrwBoard {
        wxString slug;
        wxString title;
        wxString chipset;
        std::vector<TrwChipGroup> chips;
        std::vector<wxString> sockets;
        std::vector<wxString> fsb;
        std::vector<wxString> ram_types;
        std::vector<wxString> max_ram;
        std::vector<wxString> slots;
        std::vector<wxString> io_ports;
        std::vector<TrwBios> bios;
        std::vector<TrwImage> images;

        wxString Url() const;
};

bool trw_parse_search(const wxString &html, std::vector<TrwSearchResult> &results);
bool trw_parse_board(const wxString &html, const wxString &slug, TrwBoard &board);

enum TrwVerdict {
        TRW_EXACT,      /* MetaPC emulates this very board */
        TRW_COMPATIBLE, /* MetaPC emulates its chipset, and runs its BIOS on a board with that chipset */
        TRW_UNSUPPORTED,
        TRW_FORCED /* MetaPC cannot emulate it, but the user chose hardware to try its BIOS on anyway */
};

/* One ROM chip of a model that runs only its own ROM set, under the name the model opens it by. */
struct TrwRomFile {
        const char *path; /* in the ROM folders, e.g. "pc1512/40043.v1" */
        long size;
        const char *label;
};

struct TrwCheck {
        TrwVerdict verdict;
        int model;           /* index in models[] of the hardware MetaPC uses, or -1 */
        long bios_size;      /* BIOS image size that hardware takes */
        bool own_rom;        /* the model's own ROM set is installed (TRW_EXACT only) */
        bool rom_set_only;   /* the model runs only its own ROM set, never a board BIOS file */
        std::vector<TrwRomFile> rom_files; /* that ROM set's files (rom_set_only only) */
        wxString summary;
        std::vector<wxString> good;
        std::vector<wxString> warnings;
        std::vector<wxString> problems;

        bool Usable() const { return verdict != TRW_UNSUPPORTED; }
};

/* forced: for a board MetaPC cannot emulate, the hardware (0 .. trw_hardware_count() - 1) the user
   chose to try it on anyway, or -1. It is ignored for a board MetaPC can emulate. */
TrwCheck trw_check_board(const TrwBoard &board, int forced = -1);
/* The hardware a board can be tried on: an emulated chipset and the MetaPC model that has it.
   The label is empty for a model this build does not include. */
int trw_hardware_count();
wxString trw_hardware_label(int index);
/* The size of BIOS image the hardware of a model that stands in for real boards takes, or 0 if
   the model is not one of them or runs only its own ROM set. */
long trw_model_bios_size(int model_index);

/* What the user picked in the motherboard search. */
struct TrwSelection {
        TrwBoard board;
        int model;          /* index in models[] */
        wxString bios_path; /* BIOS image to use, or empty for the model's own ROM set */
        /* ROM files the user chose for a model that runs only its own ROM set: the name the model opens
           each by, and the file to copy into the machine's own ROM folder. Empty for the installed set. */
        std::vector<std::pair<wxString, wxString>> rom_files;
};

/* Shows the motherboard search. Returns true and fills selection when the user picks a board
   MetaPC can use. */
bool trw_choose_motherboard(wxWindow *parent, TrwSelection &selection);

/* Records the board in the loaded machine configuration, with its source and licence, and the
   limits it sets on the machine: the emulated model, bus speeds, maximum RAM and slot types. */
void trw_save_attribution(const TrwBoard &board, const char *model_internal_name);
void trw_clear_attribution();

/* The limits a board from The Retro Web sets on its machine, read from the loaded configuration. */
struct TrwLimits {
        bool active;             /* the machine was created from a board */
        wxString board;          /* the board's name */
        int model;               /* index in models[] the board is emulated with, or -1 */
        std::vector<double> fsb; /* bus speeds in MHz; empty if unknown */
        long max_ram_kb;         /* 0 if unknown */
        bool slots_known;
        bool isa8, isa16, vlb, pci, agp;
};

TrwLimits trw_load_limits();
/* Whether the CPU runs at one of the board's bus speeds. */
bool trw_cpu_fits(const TrwLimits &limits, const struct CPU *cpu);
/* Whether a card with these device flags (DEVICE_AT, DEVICE_PCI...) fits one of the board's slots. */
bool trw_bus_fits(const TrwLimits &limits, int device_flags);
/* Whether a card fits one of the board's slots, by the buses the real card was made for when
   MetaPC knows them (its device flags alone do not say, e.g., that a card was PCI or VLB only). */
bool trw_device_fits(const TrwLimits &limits, const struct device_t *device);

#endif /* _WX_TRW_H_ */
