#include "wx-romprobe.h"
#include "wx-utils.h"

#include <wx/busyinfo.h>
#include <wx/filename.h>
#include <wx/filepicker.h>
#include <wx/stdpaths.h>
#include <wx/textfile.h>
#include <wx/utils.h>

#include <algorithm>

extern "C" {
#include "ibm.h"
#include "model.h"
}

static long parse_hex(const wxString &s) {
        unsigned long v;
        return s.ToULong(&v, 16) ? (long)v : -1;
}

static long parse_long(const wxString &s) {
        long v;
        return s.ToLong(&v) ? v : -1;
}

/* Reads the probe's result (its format is in rom_probe.h). */
static bool parse_probe(const wxString &path, RomProbe &probe) {
        wxTextFile f;
        if (!wxFileExists(path) || !f.Open(path))
                return false;
        std::vector<RomProbeFile> devices;
        bool started = false;
        for (size_t i = 0; i < f.GetLineCount(); i++) {
                wxString line = f[i];
                line.Replace("\r", "");
                wxArrayString v = wxSplit(line, '\t', 0);
                if (v.empty())
                        continue;
                if (v[0] == "probe")
                        started = true;
                else if (v[0] == "variant" && v.size() >= 3) {
                        RomProbeVariant variant;
                        variant.biosmask = parse_hex(v[2]);
                        probe.variants.push_back(variant);
                } else if (v[0] == "file" && v.size() >= 8) {
                        long n = parse_long(v[1]);
                        if (n < 0 || n >= (long)probe.variants.size())
                                continue;
                        RomProbeFile file;
                        file.name = v[2];
                        file.bytes = parse_long(v[3]);
                        file.role = v[4];
                        file.first = v[5] == "-" ? -1 : parse_hex(v[5]);
                        file.last = v[6] == "-" ? -1 : parse_hex(v[6]);
                        file.address = -1;
                        file.optional = v[7] == "optional";
                        probe.variants[n].files.push_back(file);
                } else if (v[0] == "device" && v.size() >= 5) {
                        RomProbeFile file;
                        file.name = v[1];
                        file.bytes = parse_long(v[2]);
                        file.role = v[3];
                        file.first = file.last = -1;
                        file.address = v[4] == "-" ? -1 : parse_hex(v[4]);
                        file.optional = false;
                        devices.push_back(file);
                }
        }
        if (!started)
                return false;
        /* The board's devices load their ROMs whichever set of BIOS files is used. */
        for (RomProbeVariant &variant : probe.variants)
                for (const RomProbeFile &d : devices) {
                        bool found = false;
                        for (RomProbeFile &file : variant.files)
                                if (file.name == d.name) {
                                        found = true;
                                        file.bytes = std::max(file.bytes, d.bytes);
                                        /* Opened by the BIOS loader only to see that it is there: the device says what it is. */
                                        if (file.role == "checked") {
                                                file.role = d.role;
                                                file.address = d.address;
                                        }
                                }
                        if (!found)
                                variant.files.push_back(d);
                }
        return true;
}

bool rom_probe_model(wxWindow *parent, int model_index, RomProbe &probe, wxString &error) {
        probe = RomProbe();
        wxString cfg = wxFileName::CreateTempFileName("metapc-probe");
        wxString out = wxFileName::CreateTempFileName("metapc-probe-out");
        if (cfg.empty() || out.empty()) {
                error = "Could not create a temporary file.";
                return false;
        }
        wxRemoveFile(out);
        bool ok = false;
        {
                wxFile f(cfg, wxFile::write);
                ok = f.IsOpened() && f.Write(wxString("model = ") + models[model_index]->internal_name + "\n");
        }
        long result = -1;
        if (ok) {
                wxWindowDisabler disable;
                wxBusyInfo busy("Finding out which ROM files the machine needs...", parent);
                wxString exe = wxStandardPaths::Get().GetExecutablePath();
                wxWCharBuffer exe_w = exe.wc_str(), cfg_w = cfg.wc_str(), out_w = out.wc_str();
                const wchar_t *argv[] = {exe_w.data(), L"--config", cfg_w.data(), L"--probe-roms", out_w.data(), NULL};
                result = wxExecute(argv, wxEXEC_SYNC | wxEXEC_NOEVENTS);
        }
        ok = result == 0 && parse_probe(out, probe) && !probe.variants.empty();
        wxRemoveFile(cfg);
        wxRemoveFile(out);
        if (!ok)
                error = wxString::Format("Could not find out which ROM files %s needs.", models[model_index]->name);
        return ok;
}

static wxString hex_address(long a) { return wxString::Format("%05lXh", a); }

wxString rom_probe_describe(const RomProbeVariant &variant, const RomProbeFile &file) {
        wxString what;
        wxString where;
        if (file.first >= 0 && variant.biosmask > 0) {
                long base = 0x100000 - (variant.biosmask + 1);
                long first = base + (file.first & variant.biosmask);
                long last = base + (file.last & variant.biosmask);
                if (file.role == "bios-even" || file.role == "bios-odd")
                        last |= 1;
                where = hex_address(first & ~1) + "-" + hex_address(last);
        } else if (file.address >= 0)
                where = hex_address(file.address);

        if (file.role == "bios")
                what = "BIOS";
        else if (file.role == "bios-even")
                what = "BIOS, even bytes";
        else if (file.role == "bios-odd")
                what = "BIOS, odd bytes";
        else if (file.role == "font")
                what = "Character set";
        else if (file.role == "video")
                what = "Video BIOS";
        else if (file.role == "board")
                what = "Board ROM";
        else
                what = "ROM the BIOS loader looks for";
        if (!where.empty())
                what += " at " + where;
        return what;
}

/* ---------------------------------------------------------------- the dialog */

class RomFilesDialog : public wxDialog {
    public:
        RomFilesDialog(wxWindow *parent, int model_index, const RomProbe &probe, const wxString &part_numbers);
        std::vector<std::pair<wxString, wxString>> chosen;

    private:
        const RomProbe &probe;
        wxChoice *variant_choice;
        wxPanel *rows;
        std::vector<wxFilePickerCtrl *> pickers;
        int variant;

        void ShowVariant(int n);
        void OnOk(wxCommandEvent &);
};

static wxString variant_label(const RomProbeVariant &v) {
        wxString s;
        int count = 0;
        for (const RomProbeFile &f : v.files) {
                s += (s.empty() ? "" : ", ") + wxFileName(f.name).GetFullName();
                count++;
        }
        return wxString::Format("%d file%s: %s", count, count == 1 ? "" : "s", s);
}

RomFilesDialog::RomFilesDialog(wxWindow *parent, int model_index, const RomProbe &probe, const wxString &part_numbers)
        : wxDialog(parent, wxID_ANY, wxString("ROM files for ") + models[model_index]->name, wxDefaultPosition, wxDefaultSize,
                   wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER),
          probe(probe), variant_choice(NULL), variant(0) {
        int pad = FromDIP(10);
        wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);
        wxString intro_text = "Choose a dump of each ROM chip. They are copied into the machine's own ROM folder, so only "
                              "this machine uses them.";
        if (!part_numbers.empty())
                intro_text += "\n\nThe board's ROM chips: " + part_numbers + ".";
        wxStaticText *intro = new wxStaticText(this, wxID_ANY, intro_text);
        intro->Wrap(FromDIP(560));
        sizer->Add(intro, 0, wxALL, pad);
        if (probe.variants.size() > 1) {
                wxBoxSizer *row = new wxBoxSizer(wxHORIZONTAL);
                row->Add(new wxStaticText(this, wxID_ANY, "The machine takes"), 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, pad);
                variant_choice = new wxChoice(this, wxID_ANY);
                for (const RomProbeVariant &v : probe.variants)
                        variant_choice->Append(variant_label(v));
                variant_choice->SetSelection(0);
                row->Add(variant_choice, 1, wxALIGN_CENTER_VERTICAL);
                sizer->Add(row, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, pad);
                variant_choice->Bind(wxEVT_CHOICE, [this](wxCommandEvent &) { ShowVariant(variant_choice->GetSelection()); });
        }
        rows = new wxPanel(this);
        sizer->Add(rows, 1, wxEXPAND | wxLEFT | wxRIGHT, pad);
        sizer->Add(CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, pad);
        SetSizer(sizer);
        Bind(wxEVT_BUTTON, &RomFilesDialog::OnOk, this, wxID_OK);
        ShowVariant(0);
        CentreOnParent();
}

void RomFilesDialog::ShowVariant(int n) {
        if (n < 0 || n >= (int)probe.variants.size())
                return;
        variant = n;
        Freeze();
        rows->DestroyChildren();
        pickers.clear();
        wxFlexGridSizer *grid = new wxFlexGridSizer(2, FromDIP(6), FromDIP(10));
        grid->AddGrowableCol(1, 1);
        for (const RomProbeFile &f : probe.variants[n].files) {
                wxString label = rom_probe_describe(probe.variants[n], f) + "\n" + f.name;
                if (f.bytes > 0)
                        label += wxString::Format(", %ld KB", f.bytes / 1024);
                if (f.optional)
                        label += " (optional)";
                grid->Add(new wxStaticText(rows, wxID_ANY, label), 0, wxALIGN_CENTER_VERTICAL);
                wxFilePickerCtrl *picker = new wxFilePickerCtrl(rows, wxID_ANY, wxEmptyString, "ROM file for " + f.name,
                                                                "All files (*.*)|*.*", wxDefaultPosition,
                                                                FromDIP(wxSize(320, -1)),
                                                                wxFLP_OPEN | wxFLP_FILE_MUST_EXIST | wxFLP_USE_TEXTCTRL);
                grid->Add(picker, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL);
                pickers.push_back(picker);
        }
        rows->SetSizer(grid, true);
        Thaw();
        GetSizer()->SetSizeHints(this);
        Fit();
        Layout();
}

void RomFilesDialog::OnOk(wxCommandEvent &) {
        const RomProbeVariant &v = probe.variants[variant];
        std::vector<std::pair<wxString, wxString>> files;
        wxString sizes;
        for (size_t i = 0; i < v.files.size(); i++) {
                const RomProbeFile &f = v.files[i];
                wxString path = pickers[i]->GetPath();
                if (path.empty() && f.optional)
                        continue;
                if (path.empty() || !wxFileExists(path)) {
                        wx_messagebox(this, "Choose a file for " + f.name + " (" + rom_probe_describe(v, f) + ").", "MetaPC",
                                      wxOK | wxICON_INFORMATION);
                        return;
                }
                wxULongLong size = wxFileName::GetSize(path);
                if (f.bytes > 0 && size != wxULongLong((unsigned long)f.bytes))
                        sizes += wxString::Format("\n%s is %s bytes; the machine reads %ld bytes of %s.",
                                                  wxFileName(path).GetFullName(), size.ToString(), f.bytes, f.name);
                files.push_back({f.name, path});
        }
        if (!sizes.empty() &&
            wx_messagebox(this,
                          "Some files are not the size the machine reads:" + sizes +
                                  "\n\nA shorter file reads as blank past its end; a longer one is used only in part. "
                                  "Use them anyway?",
                          "MetaPC", wxYES_NO | wxICON_WARNING) != wxYES)
                return;
        chosen = files;
        EndModal(wxID_OK);
}

bool rom_probe_choose_files(wxWindow *parent, int model_index, std::vector<std::pair<wxString, wxString>> &chosen,
                            const wxString &part_numbers) {
        RomProbe probe;
        wxString error;
        if (!rom_probe_model(parent, model_index, probe, error)) {
                wx_messagebox(parent, error, "MetaPC", wxOK | wxICON_WARNING);
                return false;
        }
        RomFilesDialog dlg(parent, model_index, probe, part_numbers);
        if (dlg.ShowModal() != wxID_OK)
                return false;
        chosen = dlg.chosen;
        return true;
}
