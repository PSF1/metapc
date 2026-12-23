#include "wx-machinefile.h"
#include "cue-files.h"
#include "release-check.h"
#include "wx-utils.h"

#include <wx/busyinfo.h>
#include <wx/checklst.h>
#include <wx/datetime.h>
#include <wx/dir.h>
#include <wx/filename.h>
#include <wx/fileconf.h>
#include <wx/progdlg.h>
#include <wx/stdpaths.h>
#include <wx/sstream.h>
#include <wx/wfstream.h>
#include <wx/zipstrm.h>

#include <map>
#include <memory>
#include <set>
#include <vector>

extern "C" {
#include "ibm.h"
#include "config.h"
#include "paths.h"
#include "model.h"
#include "cdrom-recorder.h"
}

/* The archive format this build writes and the newest one it reads. */
#define MACHINE_FILE_FORMAT 1

static const char *MANIFEST_ENTRY = "metapc-machine.ini";
static const char *CONFIG_ENTRY = "machine.cfg";
static const char *NVR_DIR = "nvr/";
static const char *FILES_DIR = "files/";
/* The ROM files the machine uses, under the names it opens them by (as in the ROM folders). */
static const char *ROMS_DIR = "roms/";
/* The machine's own ROM folder, looked up before the shared ones (machine_roms_path). */
static const char *MACHINE_ROMS_KEY = "machine_roms";
static const char *MANIFEST_SECTION = "MetaPC machine";
/* The machine's own media: floppy1, floppy2..., cd1, cd2..., tape1, tape2... */
static const char *MEDIA_SECTION = "Media";
static const char *const MEDIA_KEYS[] = {"floppy", "cd", "tape"}; /* by MachineMediaKind */
/* A configuration value inside the archive that names a file of the archive. */
static const char *FILE_PLACEHOLDER = "$METAPC/";

/* The configuration loader keeps at most this many bytes of a value. */
#define CONFIG_VALUE_MAX 255

#define COPY_CHUNK (1024 * 1024)

/* ---------------------------------------------------------------- configuration text */

/* A machine configuration as text lines, so it goes into the archive as it is, every section included. */
struct ConfigLine {
        wxString text;
        wxString section; /* the section the line is in; empty for the main one */
        wxString key;     /* empty for a section header, blank or comment line */
        wxString value;
};

static std::vector<ConfigLine> parse_config(const wxString &text) {
        std::vector<ConfigLine> lines;
        wxString section;
        for (wxString line : wxSplit(text, '\n', 0)) {
                line.Replace("\r", "");
                ConfigLine l;
                l.text = line;
                wxString t = line;
                t.Trim(false);
                if (t.StartsWith("[")) {
                        int end = t.Find(']');
                        if (end != wxNOT_FOUND)
                                section = t.Mid(1, end - 1);
                } else if (!t.empty() && !t.StartsWith("#")) {
                        /* The way config.c reads it: the name ends at a space or '=', then spaces and '=' are skipped. */
                        size_t i = 0;
                        while (i < t.length() && t[i] != '=' && t[i] != ' ')
                                i++;
                        l.key = t.Left(i);
                        while (i < t.length() && (t[i] == '=' || t[i] == ' '))
                                i++;
                        l.value = t.Mid(i);
                }
                l.section = section;
                lines.push_back(l);
        }
        while (!lines.empty() && lines.back().text.empty())
                lines.pop_back();
        return lines;
}

static wxString config_text(const std::vector<ConfigLine> &lines) {
        wxString text;
        for (const ConfigLine &l : lines)
                text += (l.key.empty() ? l.text : l.key + " = " + l.value) + "\n";
        return text;
}

/* Machine configurations hold file names in the C library's encoding (the code page on Windows). */
static bool read_local_text(const wxString &path, wxString &text) {
        wxFFile f(path, "rb");
        if (!f.IsOpened())
                return false;
        wxMemoryBuffer buf;
        char chunk[4096];
        size_t n;
        while ((n = f.Read(chunk, sizeof(chunk))) > 0)
                buf.AppendData(chunk, n);
        text = wxString((const char *)buf.GetData(), wxConvLibc, buf.GetDataLen());
        if (text.empty() && buf.GetDataLen())
                text = wxString((const char *)buf.GetData(), wxConvISO8859_1, buf.GetDataLen());
        return true;
}

static wxString config_value(const std::vector<ConfigLine> &lines, const wxString &section, const wxString &key) {
        for (const ConfigLine &l : lines)
                if (l.section == section && l.key == key)
                        return l.value;
        return wxString();
}

/* What a configuration setting holding a file name is, for the user. */
static wxString file_label(const ConfigLine &l) {
        static const std::map<wxString, wxString> labels = {
                {"disc_a", "Floppy A:"},         {"disc_b", "Floppy B:"},         {"cdrom_path", "CD-ROM image"},
                {"hdc_fn", "Hard disk (IDE 0)"}, {"hdd_fn", "Hard disk (IDE 1)"}, {"hde_fn", "Hard disk (IDE 2)"},
                {"hdf_fn", "Hard disk (IDE 3)"}, {"hdg_fn", "Hard disk (IDE 4)"}, {"hdh_fn", "Hard disk (IDE 5)"},
                {"hdi_fn", "Hard disk (IDE 6)"}, {"custom_bios", "Custom BIOS"},   {"tape_image", "Tape"},
        };
        if (l.section.empty()) {
                auto it = labels.find(l.key);
                if (it != labels.end())
                        return it->second;
                return l.key;
        }
        if (l.section == MEDIA_SECTION)
                return l.key.StartsWith(MEDIA_KEYS[MACHINE_MEDIA_FLOPPY]) ? "Floppy disc"
                       : l.key.StartsWith(MEDIA_KEYS[MACHINE_MEDIA_CD])   ? "CD"
                                                                          : "Tape";
        return l.section + ": " + l.key;
}

/* Settings that name something of the host, never a file to carry along. */
static bool host_setting(const ConfigLine &l) {
        return l.section.empty() && (l.key == "cdrom_device_path" || l.key == "cdrom_host_id");
}

/* The settings the machine keeps relative to the data or program folder (pc.c, machine_path_to_config). */
static bool machine_path_setting(const ConfigLine &l) {
        static const std::set<wxString> keys = {"disc_a", "disc_b", "cdrom_path", "hdc_fn", "hdd_fn", "hde_fn",
                                                "hdf_fn", "hdg_fn", "hdh_fn", "hdi_fn", "custom_bios", "machine_roms",
                                                "tape_image"};
        return (l.section.empty() && keys.count(l.key)) || l.section == MEDIA_SECTION;
}

/* The file or folder a setting names, as a full path; empty if it names none. */
static wxString line_path(const ConfigLine &l) {
        if (l.key.empty() || l.value.empty() || host_setting(l))
                return wxString();
        if (machine_path_setting(l)) {
                wxScopedCharBuffer local = l.value.mb_str(wxConvLibc);
                char out[1024];
                if (!local.data())
                        return l.value;
                machine_path_from_config(out, local.data(), sizeof(out));
                return wxString(out, wxConvLibc);
        }
        return wxFileName(l.value).IsAbsolute() ? l.value : wxString();
}

/* Sets a setting to a full path, as the machine keeps it. */
static void set_line_path(ConfigLine &l, const wxString &path) {
        if (machine_path_setting(l) && !path.empty()) {
                wxScopedCharBuffer local = path.mb_str(wxConvLibc);
                char out[1024];
                if (!local.data()) {
                        l.value = path;
                        return;
                }
                machine_path_to_config(out, local.data(), sizeof(out));
                l.value = wxString(out, wxConvLibc);
        } else
                l.value = path;
}

static wxString format_size(wxULongLong size) {
        double s = size.ToDouble();
        if (s >= 1024.0 * 1024 * 1024)
                return wxString::Format("%.1f GB", s / (1024.0 * 1024 * 1024));
        if (s >= 1024.0 * 1024)
                return wxString::Format("%.1f MB", s / (1024.0 * 1024));
        return wxString::Format("%.0f KB", s / 1024.0 + 0.5);
}

/* ---------------------------------------------------------------- the machine's own media */

std::vector<wxString> machine_media_get(MachineMediaKind kind) {
        std::vector<wxString> media;
        for (int i = 1;; i++) {
                /* One left out of an export has an empty value; the list ends where there is no key. */
                const char *value = wx_config_get_string(CFG_MACHINE, MEDIA_SECTION,
                                                         wxString::Format("%s%d", MEDIA_KEYS[kind], i).mb_str(), NULL);
                if (!value)
                        return media;
                char path[1024];
                machine_path_from_config(path, value, sizeof(path));
                if (path[0])
                        media.push_back(wxString(path));
        }
}

void machine_media_set(const std::vector<wxString> (&media)[MACHINE_MEDIA_KINDS]) {
        wx_config_free_section(CFG_MACHINE, MEDIA_SECTION);
        for (int kind = 0; kind < MACHINE_MEDIA_KINDS; kind++) {
                int n = 0;
                for (const wxString &file : media[kind]) {
                        char value[1024];
                        machine_path_to_config(value, file.mb_str(), sizeof(value));
                        wx_config_set_string(CFG_MACHINE, MEDIA_SECTION,
                                             wxString::Format("%s%d", MEDIA_KEYS[kind], ++n).mb_str(), value);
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

/* ---------------------------------------------------------------- versions */

int machine_file_compare_versions(const wxString &a, const wxString &b, bool *known) {
        return version_compare(a.ToStdString(), b.ToStdString(), known);
}

/* ---------------------------------------------------------------- copying with progress */

class Progress {
    public:
        Progress(wxWindow *parent, const wxString &title, wxULongLong total)
                : dlg(title, "Preparing...", 1000, parent,
                      wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE | wxPD_ELAPSED_TIME | wxPD_REMAINING_TIME),
                  total(total > 0 ? total : 1), done(0) {}

        bool Step(const wxString &message, size_t bytes) {
                done += bytes;
                int value = (int)((done.ToDouble() * 1000.0) / total.ToDouble());
                if (value > 999)
                        value = 999;
                if (!message.empty())
                        this->message = message;
                return dlg.Update(value, this->message);
        }

    private:
        wxProgressDialog dlg;
        wxULongLong total, done;
        wxString message;
};

/* Copies in to out; false if reading or writing failed or the user cancelled. */
static bool copy_stream(wxInputStream &in, wxOutputStream &out, Progress &progress, const wxString &message) {
        std::unique_ptr<char[]> buf(new char[COPY_CHUNK]);
        if (!progress.Step(message, 0))
                return false;
        while (true) {
                in.Read(buf.get(), COPY_CHUNK);
                size_t n = in.LastRead();
                if (n == 0)
                        break;
                if (!out.WriteAll(buf.get(), n))
                        return false;
                if (!progress.Step(wxString(), n))
                        return false;
        }
        return in.GetLastError() == wxSTREAM_EOF || in.GetLastError() == wxSTREAM_NO_ERROR;
}

/* ---------------------------------------------------------------- export */

struct ExportFile {
        wxString path;
        wxString label;
        wxULongLong size;
        wxString entry; /* its name inside the archive */
        /* For the ROM files, listed as one choice: each one's entry and path. */
        std::vector<std::pair<wxString, wxString>> roms;
        /* The files that go with it, next to it: the tracks of a CUE sheet, the state of a recordable disc. */
        std::vector<std::pair<wxString, wxString>> companions;
};

/* Finds the files a disc image needs next to it. Those that cannot go along (missing, or in another
   folder, where the image would not find them after the import) are added to left_out. */
static void find_companions(ExportFile &f, wxString &left_out) {
        wxFileName image(f.path);
        wxString folder = f.entry.BeforeLast('/') + "/";
        auto add = [&](const wxFileName &fn) {
                f.companions.push_back({folder + fn.GetFullName(), fn.GetFullPath()});
                if (fn.GetSize() != wxInvalidSize)
                        f.size += fn.GetSize();
        };
        wxFileName state(f.path + RECORDER_STATE_SUFFIX);
        if (state.FileExists())
                add(state);
        if (image.GetExt().Lower() != "cue")
                return;
        wxFFile in(f.path, "rb");
        if (!in.IsOpened())
                return;
        /* A CUE sheet is a small text: whatever comes after the first MB is not one. */
        std::string cue(1024 * 1024, '\0');
        cue.resize(in.Read(&cue[0], cue.size()));
        for (const std::string &track : cue_sheet_files(cue)) {
                wxString name(track.c_str(), wxConvLibc);
                wxFileName fn(image.GetPath(), name);
                if (name.empty() || name.Contains("/") || name.Contains("\\") || name.Contains(":") || !fn.FileExists())
                        left_out += "\n" + image.GetFullName() + ": " + (name.empty() ? wxString(track.c_str(), wxConvISO8859_1) : name);
                else
                        add(fn);
        }
}

/* The ROM files the machine opens when it starts, found by starting its setup in another process
   (--list-roms): which ones depends on the motherboard, the cards and their settings. */
static bool machine_rom_files(wxWindow *parent, const wxString &cfg_path, ExportFile &roms) {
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
        wxString text;
        bool ok = result == 0 && read_local_text(list, text);
        wxRemoveFile(list);
        if (!ok)
                return false;

        roms.label = "ROM files";
        roms.size = 0;
        for (wxString line : wxSplit(text, '\n', 0)) {
                line.Replace("\r", "");
                wxString rel = line.BeforeFirst('\t'), path = line.AfterFirst('\t');
                rel.Replace("\\", "/");
                while (rel.StartsWith("./"))
                        rel = rel.Mid(2);
                wxFileName fn(path);
                if (rel.empty() || !fn.FileExists())
                        continue;
                bool safe = !rel.StartsWith("/") && !rel.Contains(":");
                for (const wxString &part : wxSplit(rel, '/', 0))
                        safe &= !part.empty() && part != "." && part != "..";
                if (!safe)
                        continue;
                roms.roms.push_back({ROMS_DIR + rel, fn.GetFullPath()});
                if (fn.GetSize() != wxInvalidSize)
                        roms.size += fn.GetSize();
        }
        return true;
}

/* The NVR files of the machine: <nvr_path>/<config name>.<suffix>, leaving out those of another machine whose
   name starts with "<config name>." too. */
static std::vector<std::pair<wxString, wxString>> machine_nvr_files(const wxString &name) {
        std::vector<std::pair<wxString, wxString>> files;
        wxArrayString others;
        wxDir configs(configs_path);
        wxString f;
        if (configs.IsOpened())
                for (bool found = configs.GetFirst(&f, "*.cfg", wxDIR_FILES); found; found = configs.GetNext(&f)) {
                        wxString other = wxFileName(f).GetName();
                        if (other.length() > name.length() && other.StartsWith(name + "."))
                                others.Add(other + ".");
                }

        wxDir dir(nvr_path);
        if (!dir.IsOpened())
                return files;
        for (bool found = dir.GetFirst(&f, name + ".*", wxDIR_FILES); found; found = dir.GetNext(&f)) {
                bool other = false;
                for (const wxString &o : others)
                        other |= f.StartsWith(o);
                wxString suffix = f.Mid(name.length() + 1);
                if (!other && !suffix.empty())
                        files.push_back({wxFileName(nvr_path, f).GetFullPath(), suffix});
        }
        return files;
}

/* Lets the user choose which of the machine's files go into the archive. False if cancelled. */
static bool choose_export_files(wxWindow *parent, const wxString &name, std::vector<ExportFile> &files,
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
        for (const ExportFile &f : files)
                if (f.roms.empty())
                        items.Add(wxString::Format("%s: %s (%s)", f.label, wxFileName(f.path).GetFullName(),
                                                   format_size(f.size)));
                else
                        items.Add(wxString::Format("%s: %d file%s, so the imported machine runs the same firmware (%s)",
                                                   f.label, (int)f.roms.size(), f.roms.size() == 1 ? "" : "s",
                                                   format_size(f.size)));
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
                total->SetLabel("Files chosen: " + format_size(sum) + " (before compression)");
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

static bool put_text(wxZipOutputStream &zip, const wxString &entry, const wxString &text) {
        wxScopedCharBuffer utf8 = text.utf8_str();
        return zip.PutNextEntry(entry) && zip.WriteAll(utf8.data(), utf8.length());
}

static bool put_file(wxZipOutputStream &zip, const wxString &entry, const wxString &path, Progress &progress,
                     const wxString &message) {
        wxFFileInputStream in(path);
        if (!in.IsOk())
                return false;
        wxZipEntry *e = new wxZipEntry(entry, wxFileName(path).GetModificationTime(), in.GetLength());
        return zip.PutNextEntry(e) && copy_stream(in, zip, progress, message);
}

void machine_file_export(wxWindow *parent, const wxString &name, const wxString &cfg_path) {
        wxString text;
        if (!read_local_text(cfg_path, text)) {
                wx_messagebox(parent, wxString::Format("Could not read the configuration of \"%s\".", name), "MetaPC",
                              wxOK | wxICON_ERROR);
                return;
        }
        std::vector<ConfigLine> lines = parse_config(text);

        /* Each existing file named by a setting, once even if several settings name it. */
        std::vector<ExportFile> files;
        std::vector<int> line_file(lines.size(), -1);
        wxString left_out;
        for (size_t i = 0; i < lines.size(); i++) {
                const ConfigLine &l = lines[i];
                wxString path = line_path(l);
                if (path.empty())
                        continue;
                wxFileName fn(path);
                if (!fn.IsAbsolute() || !fn.FileExists())
                        continue;
                fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                int index = -1;
                for (size_t j = 0; j < files.size(); j++)
                        if (wxFileName(files[j].path).SameAs(fn))
                                index = j;
                if (index < 0) {
                        ExportFile f;
                        f.path = fn.GetFullPath();
                        f.label = file_label(l);
                        f.size = fn.GetSize() == wxInvalidSize ? wxULongLong(0) : fn.GetSize();
                        f.entry = wxString::Format("%s%d/%s", FILES_DIR, (int)files.size(), fn.GetFullName());
                        find_companions(f, left_out);
                        index = files.size();
                        files.push_back(f);
                }
                line_file[i] = index;
        }
        if (!left_out.empty() &&
            wx_messagebox(parent,
                          "These track files are missing, or are not in the folder of their CUE sheet, so they cannot go "
                          "along:" + left_out + "\n\nExport the machine without them?",
                          "Export machine", wxYES_NO | wxICON_WARNING) != wxYES)
                return;

        /* The ROM files go as one choice, after the files named by the settings. */
        int roms_index = -1;
        {
                ExportFile roms;
                if (!machine_rom_files(parent, cfg_path, roms)) {
                        if (wx_messagebox(parent,
                                          "Could not find out which ROM files this machine uses.\n\nExport it without "
                                          "them? The machine that imports it then uses its own ROM files.",
                                          "Export machine", wxYES_NO | wxICON_WARNING) != wxYES)
                                return;
                } else if (!roms.roms.empty()) {
                        roms_index = files.size();
                        files.push_back(roms);
                }
        }

        std::vector<bool> chosen(files.size(), true);
        if (!files.empty() && !choose_export_files(parent, name, files, chosen))
                return;

        wxFileDialog save(parent, "Export machine", wxEmptyString, name + ".metapc", "MetaPC machine (*.metapc)|*.metapc",
                          wxFD_SAVE | wxFD_OVERWRITE_PROMPT);
        if (save.ShowModal() != wxID_OK)
                return;
        wxString out_path = save.GetPath();
        if (wxFileName(out_path).GetExt().empty())
                out_path += ".metapc";

        /* The configuration as it goes into the archive: chosen files point into it, the others are not set. */
        for (size_t i = 0; i < lines.size(); i++)
                if (line_file[i] >= 0)
                        lines[i].value = chosen[line_file[i]] ? FILE_PLACEHOLDER + files[line_file[i]].entry : wxString();
        /* The ROM folder of this installation means nothing in another one: the machine gets the archive's. */
        bool with_roms = roms_index >= 0 && chosen[roms_index];
        wxString roms_value = with_roms ? wxString(FILE_PLACEHOLDER) + wxString(ROMS_DIR).BeforeLast('/') : wxString();
        bool roms_set = false;
        for (ConfigLine &l : lines)
                if (l.section.empty() && l.key == MACHINE_ROMS_KEY) {
                        l.value = roms_value;
                        roms_set = true;
                }
        if (!roms_set && with_roms) {
                size_t at = 0;
                while (at < lines.size() && lines[at].section.empty())
                        at++;
                /* Before the blank line that ends the main section, if there is one. */
                if (at > 0 && at < lines.size() && lines[at - 1].key.empty() &&
                    lines[at - 1].text.Strip(wxString::both).empty())
                        at--;
                ConfigLine l;
                l.key = MACHINE_ROMS_KEY;
                l.value = roms_value;
                lines.insert(lines.begin() + at, l);
        }

        wxString manifest;
        manifest << "# MetaPC machine file. This entry marks the archive as a machine exported by MetaPC.\n"
                 << "[" << MANIFEST_SECTION << "]\n"
                 << "format = " << MACHINE_FILE_FORMAT << "\n"
                 << "version = " << PCEM_VERSION_STRING << "\n"
                 << "name = " << name << "\n"
                 << "model = " << config_value(lines, "", "model") << "\n"
                 << "exported = " << wxDateTime::Now().FormatISOCombined(' ') << "\n";

        std::vector<std::pair<wxString, wxString>> nvr = machine_nvr_files(name);
        wxULongLong total = 0;
        for (size_t i = 0; i < files.size(); i++)
                if (chosen[i])
                        total += files[i].size;
        for (const auto &n : nvr)
                total += wxFileName(n.first).GetSize();

        /* Written next to the destination and renamed at the end, so a failed export leaves no broken file. */
        wxString part_path = out_path + ".part";
        bool ok;
        {
                wxFFileOutputStream out(part_path);
                ok = out.IsOk();
                if (ok) {
                        wxZipOutputStream zip(out, -1, wxConvUTF8);
                        Progress progress(parent, "Exporting " + name, total);
                        ok = put_text(zip, MANIFEST_ENTRY, manifest) && put_text(zip, CONFIG_ENTRY, config_text(lines));
                        for (size_t i = 0; ok && i < nvr.size(); i++)
                                ok = put_file(zip, NVR_DIR + nvr[i].second, nvr[i].first, progress, "CMOS/NVR settings");
                        for (size_t i = 0; ok && i < files.size(); i++) {
                                if (!chosen[i])
                                        continue;
                                if (files[i].roms.empty())
                                        ok = put_file(zip, files[i].entry, files[i].path, progress,
                                                      files[i].label + ": " + wxFileName(files[i].path).GetFullName());
                                for (size_t c = 0; ok && c < files[i].companions.size(); c++)
                                        ok = put_file(zip, files[i].companions[c].first, files[i].companions[c].second, progress,
                                                      files[i].label + ": " +
                                                              wxFileName(files[i].companions[c].second).GetFullName());
                                for (size_t r = 0; ok && r < files[i].roms.size(); r++)
                                        ok = put_file(zip, files[i].roms[r].first, files[i].roms[r].second, progress,
                                                      "ROM files: " + wxFileName(files[i].roms[r].second).GetFullName());
                        }
                        ok = zip.Close() && ok;
                }
                ok = out.Close() && ok;
        }
        if (ok) {
                if (wxFileExists(out_path))
                        wxRemoveFile(out_path);
                ok = wxRenameFile(part_path, out_path, false);
        }
        if (!ok) {
                wxRemoveFile(part_path);
                wx_messagebox(parent, wxString::Format("\"%s\" was not exported.", name), "MetaPC", wxOK | wxICON_ERROR);
                return;
        }
        pclog("Exported machine %s to %s\n", (const char *)name.mb_str(), (const char *)out_path.mb_str());
        wx_messagebox(parent, wxString::Format("\"%s\" was exported to\n%s", name, out_path), "MetaPC",
                      wxOK | wxICON_INFORMATION);
}

/* ---------------------------------------------------------------- import */

/* An entry name made only of plain parts, so extracting it never leaves the folder it goes to. */
static bool safe_entry_name(const wxString &name) {
        if (name.empty() || name.StartsWith("/") || name.Contains("\\") || name.Contains(":"))
                return false;
        for (const wxString &part : wxSplit(name, '/', 0))
                if (part.empty() || part == "." || part == "..")
                        return false;
        return true;
}

static bool read_entry_text(wxZipInputStream &zip, wxString &text) {
        wxStringOutputStream out(NULL, wxConvUTF8);
        zip.Read(out);
        text = out.GetString();
        return zip.GetLastError() == wxSTREAM_EOF || zip.GetLastError() == wxSTREAM_NO_ERROR;
}

static wxString unique_folder(const wxString &parent, const wxString &name) {
        wxString path = wxFileName(parent, name).GetFullPath();
        for (int i = 2; wxDirExists(path) || wxFileExists(path); i++)
                path = wxFileName(parent, wxString::Format("%s (%d)", name, i)).GetFullPath();
        return path;
}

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

        /* First pass: the manifest, the configuration and what else the archive holds. */
        wxString manifest_text, cfg_text;
        bool has_manifest = false, has_cfg = false;
        std::vector<std::pair<wxString, wxULongLong>> entries;
        {
                wxFFileInputStream in(path);
                if (!in.IsOk())
                        return fail("Could not open " + path + ".");
                wxZipInputStream zip(in, wxConvUTF8);
                std::unique_ptr<wxZipEntry> entry;
                while (entry.reset(zip.GetNextEntry()), entry) {
                        wxString name = entry->GetInternalName();
                        if (entry->IsDir())
                                continue;
                        if (name == MANIFEST_ENTRY)
                                has_manifest = read_entry_text(zip, manifest_text);
                        else if (name == CONFIG_ENTRY)
                                has_cfg = read_entry_text(zip, cfg_text);
                        else
                                entries.push_back({name, (wxULongLong)entry->GetSize()});
                }
        }
        if (!has_manifest)
                return fail(path + "\n\nis not a MetaPC machine file.");

        wxStringInputStream manifest_stream(manifest_text);
        wxFileConfig manifest(manifest_stream, wxConvUTF8);
        manifest.SetPath(wxString("/") + MANIFEST_SECTION);
        long format = manifest.ReadLong("format", 0);
        wxString version = manifest.Read("version", "");
        wxString model_name = manifest.Read("model", "");
        bool known;
        int newer = machine_file_compare_versions(version, PCEM_VERSION_STRING, &known);
        if (format < 1 || format > MACHINE_FILE_FORMAT || (known && newer > 0))
                return fail(wxString::Format("This machine was exported by MetaPC %s. Update MetaPC to that version or "
                                             "newer to import it (this is MetaPC %s).",
                                             version.empty() ? wxString("(unknown)") : version, PCEM_VERSION_STRING));
        if (!has_cfg)
                return fail(path + "\n\nhas no machine configuration.");
        bool model_found = false;
        for (int c = 0; models[c]; c++)
                model_found |= model_name == models[c]->internal_name;
        if (!model_found)
                return fail(wxString::Format("This machine uses a motherboard (%s) that this version of MetaPC does not "
                                             "emulate.",
                                             model_name));

        wxString name = manifest.Read("name", wxFileName(path).GetName());
        if (!ask_name(name))
                return wxString();

        /* Where each archive file goes. Files of the same group (files/<n>/) stay together; a group whose name is
           taken already goes to its own subfolder. */
        std::map<wxString, wxString> targets;
        std::vector<wxString> nvr_entries;
        wxULongLong total = 0;
        wxString folder;
        bool has_files = false;
        for (const auto &e : entries)
                has_files |= (e.first.StartsWith(FILES_DIR) || e.first.StartsWith(ROMS_DIR)) && safe_entry_name(e.first);
        /* Everything the machine brings (disk images, ROM files...) goes into its own folder,
           <data folder>/machines/<name>. */
        if (has_files)
                folder = unique_folder(wxFileName(wxFileName(wxString(pcem_path), "").GetPath(), "machines").GetFullPath(), name);
        std::set<wxString> taken;
        wxString roms_folder;
        std::map<wxString, wxString> group_folder;
        /* The names in each group: all its files go to the subfolder if one of them is taken (two CUE sheets
           may both have a "track01.bin"). */
        std::map<wxString, std::vector<wxString>> group_files;
        for (const auto &e : entries)
                if (e.first.StartsWith(FILES_DIR) && safe_entry_name(e.first)) {
                        wxString rest = e.first.Mid(strlen(FILES_DIR));
                        group_files[rest.BeforeFirst('/')].push_back(rest.AfterFirst('/').Lower());
                }
        for (const auto &e : entries) {
                const wxString &entry = e.first;
                if (!safe_entry_name(entry))
                        continue;
                if (entry.StartsWith(NVR_DIR)) {
                        wxString suffix = entry.Mid(strlen(NVR_DIR));
                        if (!suffix.Contains("/")) {
                                nvr_entries.push_back(entry);
                                targets[entry] = wxFileName(nvr_path, name + "." + suffix).GetFullPath();
                                total += e.second;
                        }
                } else if (entry.StartsWith(ROMS_DIR)) {
                        /* Under the names the machine opens them by, in its own ROM folder. */
                        roms_folder = wxFileName(folder, "roms").GetFullPath();
                        wxFileName target(roms_folder, "");
                        wxArrayString parts = wxSplit(entry.Mid(strlen(ROMS_DIR)), '/', 0);
                        for (size_t i = 0; i + 1 < parts.size(); i++)
                                target.AppendDir(parts[i]);
                        target.SetFullName(parts.back());
                        targets[entry] = target.GetFullPath();
                        total += e.second;
                } else if (entry.StartsWith(FILES_DIR)) {
                        wxString rest = entry.Mid(strlen(FILES_DIR));
                        wxString group = rest.BeforeFirst('/'), file = rest.AfterFirst('/');
                        if (group.empty() || file.empty() || file.Contains("/"))
                                continue;
                        if (!group_folder.count(group)) {
                                bool clash = false;
                                for (const wxString &f : group_files[group])
                                        clash |= taken.count(f) != 0;
                                group_folder[group] = clash ? wxFileName(folder, group).GetFullPath() : folder;
                        }
                        wxString target = wxFileName(group_folder[group], file).GetFullPath();
                        if (group_folder[group] == folder)
                                taken.insert(file.Lower());
                        targets[entry] = target;
                        total += e.second;
                }
        }

        /* The configuration with the archive's files pointing to where they go. */
        std::vector<ConfigLine> lines = parse_config(cfg_text);
        for (ConfigLine &l : lines) {
                if (l.key.empty() || !l.value.StartsWith(FILE_PLACEHOLDER))
                        continue;
                wxString archived = l.value.Mid(strlen(FILE_PLACEHOLDER));
                auto it = targets.find(archived);
                if (archived + "/" == ROMS_DIR)
                        set_line_path(l, roms_folder);
                else
                        set_line_path(l, it != targets.end() ? it->second : wxString());
                wxScopedCharBuffer local = l.value.mb_str(wxConvLibc);
                if (local.data() && strlen(local.data()) > CONFIG_VALUE_MAX)
                        return fail("The path of a file of the machine would be too long:\n" + l.value +
                                    "\n\nImport it with a shorter name.");
                if (!l.value.empty() && (!local.data() || !local.length()))
                        return fail("The machine's folder has characters this system cannot use in a machine "
                                    "configuration:\n" +
                                    folder + "\n\nImport it with another name.");
        }
        /* mb_str() keeps the converted text inside the wxString and points to it, so the wxString must live as long as
           the buffer: from a temporary, the text was freed and overwritten while the files were extracted, and the
           configuration was written with garbage in it. */
        wxString cfg_text_out = config_text(lines);
        wxScopedCharBuffer cfg_local = cfg_text_out.mb_str(wxConvLibc);
        if (!cfg_local.data())
                return fail(path + "\n\nhas a machine configuration this system cannot read.");

        /* Second pass: extract. Anything written is removed again if the import does not finish. */
        std::vector<wxString> written;
        bool ok = true;
        {
                wxFFileInputStream in(path);
                wxZipInputStream zip(in, wxConvUTF8);
                Progress progress(parent, "Importing " + name, total);
                std::unique_ptr<wxZipEntry> entry;
                while (ok && (entry.reset(zip.GetNextEntry()), entry)) {
                        auto it = targets.find(entry->GetInternalName());
                        if (entry->IsDir() || it == targets.end())
                                continue;
                        wxFileName target(it->second);
                        if (!target.DirExists() && !wxFileName::Mkdir(target.GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) {
                                ok = false;
                                break;
                        }
                        wxFFileOutputStream out(it->second);
                        if (!out.IsOk()) {
                                ok = false;
                                break;
                        }
                        written.push_back(it->second);
                        bool is_nvr = it->first.StartsWith(NVR_DIR);
                        ok = copy_stream(zip, out, progress, is_nvr ? wxString("CMOS/NVR settings") : target.GetFullName());
                        ok = out.Close() && ok;
                }
        }
        wxString cfg_path = cfg_path_for(name);
        if (ok) {
                wxFFile cfg(cfg_path, "wb");
                ok = cfg.IsOpened() && cfg.Write(cfg_local.data(), cfg_local.length()) == cfg_local.length();
                ok = cfg.Close() && ok;
                if (!ok)
                        wxRemoveFile(cfg_path);
        }
        if (!ok) {
                for (const wxString &w : written)
                        wxRemoveFile(w);
                if (!folder.empty() && wxDirExists(folder))
                        wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE);
                return fail(wxString::Format("\"%s\" was not imported.", name));
        }

        pclog("Imported machine %s from %s\n", (const char *)name.mb_str(), (const char *)path.mb_str());
        wxString message = wxString::Format("\"%s\" was imported.", name);
        if (!folder.empty())
                message += "\n\nIts files are in\n" + folder;
        wx_messagebox(parent, message, "MetaPC", wxOK | wxICON_INFORMATION);
        return name;
}

/* ---------------------------------------------------------------- a machine's own files */

static wxString machines_dir() {
        return wxFileName(wxFileName(wxString(pcem_path), "").GetPath(), "machines").GetFullPath();
}

/* True if path is inside folder. */
static bool path_in(const wxString &path, const wxString &folder) {
        wxFileName p(path), f(folder, "");
        p.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
        f.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
        wxString ps = p.GetFullPath(), fs = f.GetPath(wxPATH_GET_VOLUME | wxPATH_GET_SEPARATOR);
#ifdef _WIN32
        ps.MakeLower();
        fs.MakeLower();
        ps.Replace("/", "\\");
        fs.Replace("/", "\\");
#endif
        return ps.StartsWith(fs);
}

/* The files and folders the settings of a configuration name (full paths), with or without its own media. */
static std::vector<wxString> config_paths(const wxString &cfg_path, bool media = true) {
        std::vector<wxString> paths;
        wxString text;
        if (!read_local_text(cfg_path, text))
                return paths;
        for (const ConfigLine &l : parse_config(text)) {
                wxString path = line_path(l);
                if (!path.empty() && wxFileName(path).IsAbsolute() && (media || l.section != MEDIA_SECTION))
                        paths.push_back(path);
        }
        return paths;
}

static bool write_local_text(const wxString &path, const wxString &text) {
        wxScopedCharBuffer local = text.mb_str(wxConvLibc);
        if (!local.data())
                return false;
        wxFFile f(path, "wb");
        bool ok = f.IsOpened() && f.Write(local.data(), local.length()) == local.length();
        return f.Close() && ok;
}

std::vector<wxString> machine_file_nvr(const wxString &name) {
        std::vector<wxString> files;
        for (const auto &n : machine_nvr_files(name))
                files.push_back(n.first);
        return files;
}

static wxString folder_of_paths(const std::vector<wxString> &paths) {
        wxString base = machines_dir();
        wxString found;
        for (const wxString &p : paths) {
                if (!path_in(p, base))
                        continue;
                /* The first folder under machines/ on the way to the file. */
                wxFileName fn(p);
                fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                wxFileName b(base, "");
                b.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                if (fn.GetDirCount() <= b.GetDirCount() && !wxDirExists(p))
                        continue;
                wxString first = fn.GetDirCount() > b.GetDirCount() ? fn.GetDirs()[b.GetDirCount()] : fn.GetFullName();
                wxString folder = wxFileName(base, first).GetFullPath();
                if (!wxDirExists(folder))
                        continue;
                if (!found.empty() && !wxFileName(found).SameAs(wxFileName(folder)))
                        return wxString(); /* files in several machine folders: none is its own */
                found = folder;
        }
        return found;
}

wxString machine_file_folder(const wxString &cfg_path) {
        /* One of its discs or tapes may be in another machine's folder: they only tell when nothing else does. */
        wxString folder = folder_of_paths(config_paths(cfg_path, false));
        return folder.empty() ? folder_of_paths(config_paths(cfg_path)) : folder;
}

wxString machine_file_named_folder(const wxString &name) {
        wxString folder = wxFileName(machines_dir(), name).GetFullPath();
        return wxDirExists(folder) ? folder : wxString();
}

wxArrayString machine_file_folder_users(const wxString &folder, const wxString &except_cfg) {
        wxArrayString users;
        wxDir dir(configs_path);
        wxString f;
        if (!dir.IsOpened() || folder.empty())
                return users;
        for (bool found = dir.GetFirst(&f, "*.cfg", wxDIR_FILES); found; found = dir.GetNext(&f)) {
                wxString cfg = wxFileName(configs_path, f).GetFullPath();
                if (wxFileName(cfg).SameAs(wxFileName(except_cfg)))
                        continue;
                for (const wxString &p : config_paths(cfg))
                        if (path_in(p, folder)) {
                                users.Add(wxFileName(f).GetName());
                                break;
                        }
        }
        return users;
}

wxString machine_file_folder_size(const wxString &folder) {
        wxULongLong size = wxDir::GetTotalSize(folder);
        return size == wxInvalidSize ? wxString("unknown size") : format_size(size);
}

bool machine_file_move_folder(const wxString &cfg_path, const wxString &folder, const wxString &new_name,
                              wxString &new_folder) {
        new_folder = unique_folder(machines_dir(), new_name);
        if (!wxRenameFile(folder, new_folder, false))
                return false;
        wxString text;
        if (!read_local_text(cfg_path, text))
                return false;
        std::vector<ConfigLine> lines = parse_config(text);
        wxFileName old_base(folder, "");
        old_base.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
        size_t old_len = old_base.GetPath().length();
        for (ConfigLine &l : lines) {
                wxString path = line_path(l);
                if (path.empty() || !wxFileName(path).IsAbsolute() || !path_in(path, folder))
                        continue;
                wxFileName fn(path);
                fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                set_line_path(l, new_folder + fn.GetFullPath().Mid(old_len));
        }
        return write_local_text(cfg_path, config_text(lines));
}

bool machine_file_copy_roms(const wxString &roms_folder, const std::vector<std::pair<wxString, wxString>> &roms,
                            wxString &error) {
        for (const auto &r : roms) {
                wxFileName target(roms_folder, "");
                wxArrayString parts = wxSplit(r.first, '/', 0);
                for (size_t i = 0; i + 1 < parts.size(); i++)
                        target.AppendDir(parts[i]);
                target.SetFullName(parts.back());
                if (!wxFileName::Mkdir(target.GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL) ||
                    !wxCopyFile(r.second, target.GetFullPath(), true)) {
                        error = "Could not copy " + r.second + " to " + target.GetFullPath() + ".";
                        return false;
                }
        }
        return true;
}

wxString machine_file_install_roms(const wxString &name, const std::vector<std::pair<wxString, wxString>> &roms,
                                   wxString &error) {
        wxString folder = unique_folder(machines_dir(), name);
        wxString roms_folder = wxFileName(folder, "roms").GetFullPath();
        if (!machine_file_copy_roms(roms_folder, roms, error)) {
                if (wxDirExists(folder))
                        wxFileName::Rmdir(folder, wxPATH_RMDIR_RECURSIVE);
                return wxString();
        }
        return roms_folder;
}

/* ---------------------------------------------------------------- clone */

/* Settings whose file another machine may use as well: a removable disc, a CD image, a tape, a BIOS image
   of the BIOS library. They are copied only if they are in the machine's own folder. */
static bool shared_setting(const ConfigLine &l) {
        return l.section == MEDIA_SECTION ||
               (l.section.empty() && (l.key == "disc_a" || l.key == "disc_b" || l.key == "cdrom_path" ||
                                      l.key == "custom_bios" || l.key == "tape_image"));
}

bool machine_file_clone(wxWindow *parent, const wxString &name, const wxString &cfg_path, const wxString &new_name,
                        const wxString &new_cfg_path) {
        wxString text;
        if (!read_local_text(cfg_path, text)) {
                wx_messagebox(parent, wxString::Format("Could not read the configuration of \"%s\".", name), "MetaPC",
                              wxOK | wxICON_ERROR);
                return false;
        }
        std::vector<ConfigLine> lines = parse_config(text);
        wxString old_folder = machine_file_folder(cfg_path);
        wxString new_folder = unique_folder(machines_dir(), new_name);
        size_t old_len = 0;
        if (!old_folder.empty()) {
                wxFileName base(old_folder, "");
                base.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                old_len = base.GetPath().length();
        }

        /* What gets copied where: the machine's own folder as it is, then each file a setting names
           outside it, into the clone's folder. */
        std::vector<std::pair<wxString, wxString>> copies;
        std::set<wxString> taken;
        if (!old_folder.empty()) {
                wxArrayString all;
                wxDir::GetAllFiles(old_folder, &all, wxEmptyString, wxDIR_FILES | wxDIR_DIRS | wxDIR_HIDDEN);
                for (const wxString &f : all) {
                        wxFileName fn(f);
                        fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                        wxString rel = fn.GetFullPath().Mid(old_len + 1);
                        copies.push_back({fn.GetFullPath(), wxFileName(new_folder, rel).GetFullPath()});
                        if (!rel.Contains(wxFileName::GetPathSeparator()))
                                taken.insert(rel.Lower());
                }
        }
        std::map<wxString, wxString> outside; /* file outside the folder -> its copy */
        wxString not_copied;
        for (ConfigLine &l : lines) {
                wxString path = line_path(l);
                if (path.empty() || !wxFileName(path).IsAbsolute())
                        continue;
                wxFileName fn(path);
                fn.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                if (!old_folder.empty() && path_in(path, old_folder)) {
                        set_line_path(l, new_folder + fn.GetFullPath().Mid(old_len));
                        continue;
                }
                if (shared_setting(l))
                        continue;
                if (wxDirExists(path)) {
                        /* A folder of its own elsewhere (the ROM folder of a machine cloned before clones
                           copied everything): copied whole. */
                        wxString dir_name = fn.GetFullName().empty() ? fn.GetDirs().Last() : fn.GetFullName();
                        wxString file = dir_name;
                        for (int i = 2; taken.count(file.Lower()); i++)
                                file = wxString::Format("%s (%d)", dir_name, i);
                        taken.insert(file.Lower());
                        wxString target = wxFileName(new_folder, file).GetFullPath();
                        wxFileName dir_base(path, "");
                        dir_base.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                        size_t dir_len = dir_base.GetPath().length();
                        wxArrayString all;
                        wxDir::GetAllFiles(path, &all, wxEmptyString, wxDIR_FILES | wxDIR_DIRS | wxDIR_HIDDEN);
                        for (const wxString &f : all) {
                                wxFileName ff(f);
                                ff.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                                copies.push_back({ff.GetFullPath(), wxFileName(target, ff.GetFullPath().Mid(dir_len + 1)).GetFullPath()});
                        }
                        set_line_path(l, target);
                        continue;
                }
                if (!fn.FileExists()) {
                        /* A host disk (\\.\PhysicalDrive...) or a file that is not there: the clone names it too. */
                        not_copied += "\n" + file_label(l) + ": " + path;
                        continue;
                }
                wxString key = fn.GetFullPath();
#ifdef _WIN32
                key.MakeLower();
#endif
                if (!outside.count(key)) {
                        wxString file = fn.GetFullName();
                        for (int i = 2; taken.count(file.Lower()); i++)
                                file = wxString::Format("%s (%d).%s", fn.GetName(), i, fn.GetExt());
                        taken.insert(file.Lower());
                        outside[key] = wxFileName(new_folder, file).GetFullPath();
                        copies.push_back({fn.GetFullPath(), outside[key]});
                }
                set_line_path(l, outside[key]);
        }
        std::vector<std::pair<wxString, wxString>> nvr;
        for (const auto &n : machine_nvr_files(name))
                nvr.push_back({n.first, wxFileName(nvr_path, new_name + "." + n.second).GetFullPath()});

        wxULongLong total = 0;
        for (const auto &c : copies)
                total += wxFileName::GetSize(c.first) == wxInvalidSize ? wxULongLong(0) : wxFileName::GetSize(c.first);

        bool ok = true;
        std::vector<wxString> made;
        {
                Progress progress(parent, "Cloning " + name, total);
                for (const auto &c : copies) {
                        wxFileName target(c.second);
                        wxFileName::Mkdir(target.GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
                        wxFileInputStream in(c.first);
                        wxFileOutputStream out(c.second);
                        ok = in.IsOk() && out.IsOk();
                        if (ok)
                                made.push_back(c.second);
                        ok = ok && copy_stream(in, out, progress, "Copying " + wxFileName(c.first).GetFullName()) &&
                             out.Close();
                        if (!ok)
                                break;
                }
        }
        for (size_t i = 0; ok && i < nvr.size(); i++) {
                ok = wxCopyFile(nvr[i].first, nvr[i].second, false);
                if (ok)
                        made.push_back(nvr[i].second);
        }
        ok = ok && write_local_text(new_cfg_path, config_text(lines));
        if (!ok) {
                /* Cancelled or failed: nothing of the clone is left. */
                for (const wxString &f : made)
                        wxRemoveFile(f);
                if (wxDirExists(new_folder))
                        wxFileName::Rmdir(new_folder, wxPATH_RMDIR_RECURSIVE);
                wxRemoveFile(new_cfg_path);
                return false;
        }
        if (!not_copied.empty())
                wx_messagebox(parent,
                              "These are not files MetaPC can copy, so the clone uses them too:" + not_copied,
                              "Clone machine", wxOK | wxICON_INFORMATION);
        return true;
}
