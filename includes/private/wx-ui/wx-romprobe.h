#ifndef _WX_ROMPROBE_H_
#define _WX_ROMPROBE_H_

#include <wx/wxprec.h>
#ifndef WX_PRECOMP
#include <wx/wx.h>
#endif

#include <utility>
#include <vector>

/* The ROM files a machine needs, found by the ROM probe (pcem --probe-roms, see rom_probe.h) in
   another process, so it works without the machine's ROM files. */

struct RomProbeFile {
        wxString name;  /* as the machine opens it, e.g. "pc1512/40043.v1" */
        long bytes;     /* how far the machine reads into it; -1 if unknown */
        wxString role;  /* bios, bios-even, bios-odd, font, checked; video or board for a device's ROM */
        long first;     /* ROM area offsets of a BIOS file, or -1 */
        long last;
        long address;   /* where a device maps it, or -1 */
        bool optional;  /* the machine also starts without it */
};

struct RomProbeVariant {
        long biosmask;
        std::vector<RomProbeFile> files; /* the BIOS loader's files, then those of the board's devices */
};

struct RomProbe {
        std::vector<RomProbeVariant> variants; /* the sets of files the machine accepts; the first is preferred */
};

/* Runs the probe on a model. Returns false with error set if it could not be run. */
bool rom_probe_model(wxWindow *parent, int model_index, RomProbe &probe, wxString &error);

/* What a file is, for people: "BIOS, even bytes (FC000h-FFFFFh)", "Character set", "Video BIOS (C0000h)"... */
wxString rom_probe_describe(const RomProbeVariant &variant, const RomProbeFile &file);

/* Asks for a file for each ROM chip of a model: probes it, offers its sets of chips, checks the sizes.
   Fills chosen with the name the model opens each by and the file chosen. part_numbers, if given,
   are shown as a hint (such as the chips The Retro Web lists for a board). */
bool rom_probe_choose_files(wxWindow *parent, int model_index, std::vector<std::pair<wxString, wxString>> &chosen,
                            const wxString &part_numbers = wxString());

#endif /* _WX_ROMPROBE_H_ */
