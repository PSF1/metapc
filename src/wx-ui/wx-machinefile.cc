#include "wx-machinefile.h"
#include "wx-utils.h"

#include <wx/busyinfo.h>
#include <wx/checklst.h>
#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/progdlg.h>
#include <wx/stdpaths.h>

#include <memory>
#include <vector>

extern "C" {
#include "ibm.h"
#include "config.h"
#include "paths.h"
#include "model.h"
}

/* ---------------------------------------------------------------- the machine's own media */

std::vector<wxString> machine_media_get(MachineMediaKind kind) {
        std::vector<wxString> media;
        for (int i = 1;; i++) {
                /* One left out of an export has an empty value; the list ends where there is no key. */
                const char *value = wx_config_get_string(CFG_MACHINE, MACHINE_MEDIA_SECTION,
                                                         wxString::Format("%s%d", MACHINE_MEDIA_KEYS[kind], i).mb_str(), NULL);
                if (!value)
                        return media;
                char path[1024];
                machine_path_from_config(path, value, sizeof(path));
                if (path[0])
                        media.push_back(wxString(path));
        }
}

void machine_media_set(const std::vector<wxString> (&media)[MACHINE_MEDIA_KINDS]) {
        wx_config_free_section(CFG_MACHINE, MACHINE_MEDIA_SECTION);
        for (int kind = 0; kind < MACHINE_MEDIA_KINDS; kind++) {
                int n = 0;
                for (const wxString &file : media[kind]) {
                        char value[1024];
                        machine_path_to_config(value, file.mb_str(), sizeof(value));
                        wx_config_set_string(CFG_MACHINE, MACHINE_MEDIA_SECTION,
                                             wxString::Format("%s%d", MACHINE_MEDIA_KEYS[kind], ++n).mb_str(), value);
                }
        }
}

bool machine_media_path_fits(const wxString &path) {
        wxScopedCharBuffer local = path.mb_str();
        if (!local.data() || !local.length())
                return false;
        char value[1024];
        machine_path_to_config(value, local.data(), sizeof(value));
        /* The configuration loader reads lines of up to 254 characters: "floppy123 = <value>" and its end. */
        return strlen(value) <= 235;
}

/* ---------------------------------------------------------------- progress */

/* The progress dialog of an operation, opened when its first step says how much there is to do. */
class Progress {
    public:
        Progress(wxWindow *parent, const wxString &title) : parent(parent), title(title) {}

        MachineProgress Report() {
                return [this](const wxString &message, wxULongLong done, wxULongLong total) {
                        if (!dlg)
                                dlg.reset(new wxProgressDialog(title, "Preparing...", 1000, parent,
                                                               wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE |
                                                                       wxPD_ELAPSED_TIME | wxPD_REMAINING_TIME));
                        int value = total > 0 ? (int)((done.ToDouble() * 1000.0) / total.ToDouble()) : 0;
                        return dlg->Update(value > 999 ? 999 : value, message);
                };
        }

    private:
        wxWindow *parent;
        wxString title;
        std::unique_ptr<wxProgressDialog> dlg;
};

/* ---------------------------------------------------------------- export */

/* The ROM files the machine opens when it starts, found by starting its setup in another process
   (--list-roms): which ones depends on the motherboard, the cards and their settings. */
static bool machine_rom_files(wxWindow *parent, const wxString &cfg_path, wxString &text) {
        wxString list = wxFileName::CreateTempFileName("metapc-roms");
        if (list.empty())
                return false;
        long result;
        {
                wxWindowDisabler disable;
                wxBusyInfo busy("Finding the ROM files the machine uses...", parent);
                wxString exe = wxStandardPaths::Get().GetExecutablePath();
                wxWCharBuffer exe_w = exe.wc_str(), cfg_w = cfg_path.wc_str(), list_w = list.wc_str();
                const wchar_t *argv[] = {exe_w.data(), L"--config", cfg_w.data(), L"--list-roms", list_w.data(), NULL};
                result = wxExecute(argv, wxEXEC_SYNC | wxEXEC_NOEVENTS);
        }
        bool ok = result == 0 && machine_file_read_text(list, text);
        wxRemoveFile(list);
        return ok;
}

/* Lets the user choose which of the machine's files go into the archive. False if cancelled. */
static bool choose_export_files(wxWindow *parent, const wxString &name, std::vector<MachineExportFile> &files,
                                std::vector<bool> &chosen) {
        wxDialog dlg(parent, wxID_ANY, "Export machine", wxDefaultPosition, wxDefaultSize,
                     wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
        wxBoxSizer *sizer = new wxBoxSizer(wxVERTICAL);
        wxStaticText *intro = new wxStaticText(
                &dlg, wxID_ANY,
                wxString::Format("\"%s\" will be saved to a .metapc file with its configuration and its CMOS/NVR "
                                 "settings, ready to import in MetaPC " PCEM_VERSION_STRING " or newer.\n\n"
                                 "Choose the files it uses that go along. A file left out is not set in the "
                                 "imported machine.",
                                 name));
        intro->Wrap(dlg.FromDIP(460));
        sizer->Add(intro, 0, wxALL, dlg.FromDIP(12));

        wxArrayString items;
        for (const MachineExportFile &f : files)
                if (f.roms.empty())
                        items.Add(wxString::Format("%s: %s (%s)", f.label, wxFileName(f.path).GetFullName(),
                                                   machine_file_format_size(f.size)));
                else
                        items.Add(wxString::Format("%s: %d file%s, so the imported machine runs the same firmware (%s)",
                                                   f.label, (int)f.roms.size(), f.roms.size() == 1 ? "" : "s",
                                                   machine_file_format_size(f.size)));
        wxCheckListBox *list = new wxCheckListBox(&dlg, wxID_ANY, wxDefaultPosition, dlg.FromDIP(wxSize(460, 160)), items);
        for (size_t i = 0; i < files.size(); i++)
                list->Check(i, true);
        sizer->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, dlg.FromDIP(12));

        wxStaticText *total = new wxStaticText(&dlg, wxID_ANY, "");
        sizer->Add(total, 0, wxALL, dlg.FromDIP(12));
        auto update_total = [&]() {
                wxULongLong sum = 0;
                for (size_t i = 0; i < files.size(); i++)
                        if (list->IsChecked(i))
                                sum += files[i].size;
                total->SetLabel("Files chosen: " + machine_file_format_size(sum) + " (before compression)");
        };
        update_total();
        list->Bind(wxEVT_CHECKLISTBOX, [&](wxCommandEvent &) { update_total(); });
        list->Bind(wxEVT_LISTBOX_DCLICK, [&](wxCommandEvent &) {}); /* no toggle on double click */

        sizer->Add(dlg.CreateSeparatedButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, dlg.FromDIP(12));
        static_cast<wxButton *>(dlg.FindWindow(wxID_OK))->SetLabel("Export...");
        dlg.SetSizerAndFit(sizer);
        dlg.CentreOnParent();
        if (dlg.ShowModal() != wxID_OK)
                return false;
        chosen.assign(files.size(), false);
        for (size_t i = 0; i < files.size(); i++)
                chosen[i] = list->IsChecked(i);
        return true;
}

void machine_file_export(wxWindow *parent, const wxString &name, const wxString &cfg_path) {
        MachineExport machine;
        if (!machine_export_scan(name, cfg_path, machine)) {
                wx_messagebox(parent, wxString::Format("Could not read the configuration of \"%s\".", name), "MetaPC",
                              wxOK | wxICON_ERROR);
                return;
        }
        if (!machine.left_out.empty() &&
            wx_messagebox(parent,
                          "These track files are missing, or are not in the folder of their CUE sheet, so they cannot go "
                          "along:" + machine.left_out + "\n\nExport the machine without them?",
                          "Export machine", wxYES_NO | wxICON_WARNING) != wxYES)
                return;

        /* The ROM files go as one choice, after the files named by the settings. */
        wxString roms;
        if (machine_rom_files(parent, cfg_path, roms))
                machine_export_add_roms(machine, roms);
        else if (wx_messagebox(parent,
                               "Could not find out which ROM files this machine uses.\n\nExport it without "
                               "them? The machine that imports it then uses its own ROM files.",
                               "Export machine", wxYES_NO | wxICON_WARNING) != wxYES)
                return;

        std::vector<bool> chosen(machine.files.size(), true);
        if (!machine.files.empty() && !choose_export_files(parent, name, machine.files, chosen))
                return;

        wxFileDialog save(parent, "Export machine", wxEmptyString, name + ".metapc", "MetaPC machine (*.metapc)|*.metapc",
                          wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (save.ShowModal() != wxID_OK)
                return;
        wxString out_path = save.GetPath();
        if (wxFileName(out_path).GetExt().empty())
                out_path += ".metapc";

        bool ok;
        {
                Progress progress(parent, "Exporting " + name);
                ok = machine_export_write(machine, chosen, out_path, progress.Report());
        }
        if (!ok) {
                wx_messagebox(parent, wxString::Format("\"%s\" was not exported.", name), "MetaPC", wxOK | wxICON_ERROR);
                return;
        }
        pclog("Exported machine %s to %s\n", (const char *)name.mb_str(), (const char *)out_path.mb_str());
        wx_messagebox(parent, wxString::Format("\"%s\" was exported to\n%s", name, out_path), "MetaPC",
                      wxOK | wxICON_INFORMATION);
}

/* ---------------------------------------------------------------- import */

wxString machine_file_import(wxWindow *parent, std::function<wxString(const wxString &)> cfg_path_for,
                             std::function<bool(wxString &)> ask_name) {
        wxFileDialog open(parent, "Import machine", wxEmptyString, wxEmptyString,
                          "MetaPC machine (*.metapc)|*.metapc|All files (*.*)|*.*", wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (open.ShowModal() != wxID_OK)
                return wxString();
        wxString path = open.GetPath();
        auto fail = [&](const wxString &message) {
                wx_messagebox(parent, message, "Import machine", wxOK | wxICON_ERROR);
                return wxString();
        };

        MachineImport machine;
        wxString error;
        auto known_model = [](const wxString &model) {
                for (int c = 0; models[c]; c++)
                        if (model == models[c]->internal_name)
                                return true;
                return false;
        };
        if (!machine_import_open(path, known_model, machine, error))
                return fail(error);

        wxString name = machine.name;
        if (!ask_name(name))
                return wxString();

        wxString folder;
        bool ok;
        {
                Progress progress(parent, "Importing " + name);
                ok = machine_import_extract(machine, name, cfg_path_for(name), progress.Report(), folder, error);
        }
        if (!ok)
                return fail(error);

        pclog("Imported machine %s from %s\n", (const char *)name.mb_str(), (const char *)path.mb_str());
        wxString message = wxString::Format("\"%s\" was imported.", name);
        if (!folder.empty())
                message += "\n\nIts files are in\n" + folder;
        wx_messagebox(parent, message, "MetaPC", wxOK | wxICON_INFORMATION);
        return name;
}

/* ---------------------------------------------------------------- clone */

bool machine_file_clone(wxWindow *parent, const wxString &name, const wxString &cfg_path, const wxString &new_name,
                        const wxString &new_cfg_path) {
        wxString not_copied, error;
        bool ok;
        {
                Progress progress(parent, "Cloning " + name);
                ok = machine_clone(name, cfg_path, new_name, new_cfg_path, progress.Report(), not_copied, error);
        }
        if (!ok) {
                if (!error.empty())
                        wx_messagebox(parent, error, "MetaPC", wxOK | wxICON_ERROR);
                return false;
        }
        if (!not_copied.empty())
                wx_messagebox(parent,
                              "These are not files MetaPC can copy, so the clone uses them too:" + not_copied,
                              "Clone machine", wxOK | wxICON_INFORMATION);
        return true;
}
