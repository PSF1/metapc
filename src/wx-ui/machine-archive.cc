/* Machine files (*.metapc) and a machine's own files, without a window: see machine-archive.h. The dialogs around
   them are in wx-machinefile.cc. Only wxBase is used here, so tests/machinefile runs it as it is. */
#include "machine-archive.h"
#include "cue-files.h"
#include "release-check.h"

#include <wx/arrstr.h>
#include <wx/datetime.h>
#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/fileconf.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/sstream.h>
#include <wx/wfstream.h>
#include <wx/zipstrm.h>

#include <memory>
#include <set>

extern "C" {
#include "ibm.h"
#include "paths.h"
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
/* A configuration value inside the archive that names a file of the archive. */
static const char *FILE_PLACEHOLDER = "$METAPC/";

/* The configuration loader (config.c) reads this many bytes of a line at most. */
#define CONFIG_LINE_MAX 254

#define COPY_CHUNK (1024 * 1024)

/* ---------------------------------------------------------------- configuration text */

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
bool machine_file_read_text(const wxString &path, wxString &text) {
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
        if (l.section == MACHINE_MEDIA_SECTION)
                return l.key.StartsWith(MACHINE_MEDIA_KEYS[MACHINE_MEDIA_FLOPPY]) ? "Floppy disc"
                       : l.key.StartsWith(MACHINE_MEDIA_KEYS[MACHINE_MEDIA_CD])   ? "CD"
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
        return (l.section.empty() && keys.count(l.key)) || l.section == MACHINE_MEDIA_SECTION;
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

/* False if the configuration loader would cut the line of a setting. */
static bool line_fits(const ConfigLine &l) {
        wxString line = l.key + " = " + l.value;
        wxScopedCharBuffer local = line.mb_str(wxConvLibc);
        return !local.data() || local.length() <= CONFIG_LINE_MAX;
}

static wxString too_long_message(const ConfigLine &l) {
        return "The path of a file of the machine would be too long:\n" + l.value;
}

wxString machine_file_format_size(wxULongLong size) {
        double s = size.ToDouble();
        if (s >= 1024.0 * 1024 * 1024)
                return wxString::Format("%.1f GB", s / (1024.0 * 1024 * 1024));
        if (s >= 1024.0 * 1024)
                return wxString::Format("%.1f MB", s / (1024.0 * 1024));
        return wxString::Format("%.0f KB", s / 1024.0 + 0.5);
}

/* ---------------------------------------------------------------- versions */

int machine_file_compare_versions(const wxString &a, const wxString &b, bool *known) {
        return version_compare(a.ToStdString(), b.ToStdString(), known);
}

/* ---------------------------------------------------------------- copying with progress */

/* Adds up what has been copied, for the caller's MachineProgress. */
class CopyProgress {
    public:
        CopyProgress(const MachineProgress &report, wxULongLong total) : report(report), total(total), done(0) {}

        bool Step(const wxString &message, size_t bytes) {
                done += bytes;
                if (!message.empty())
                        this->message = message;
                return !report || report(this->message, done, total);
        }

    private:
        const MachineProgress &report;
        wxULongLong total, done;
        wxString message;
};

/* Copies in to out; false if reading or writing failed or the user cancelled. */
static bool copy_stream(wxInputStream &in, wxOutputStream &out, CopyProgress &progress, const wxString &message) {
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

/* The image of the other side of a double-sided recordable disc, which its state file names; empty if it has none. */
static wxString other_side(const wxFileName &state) {
        const std::string key = "other-side ";
        wxFFile in(state.GetFullPath(), "rb");
        std::string text(64 * 1024, '\0');
        if (!in.IsOpened())
                return wxString();
        text.resize(in.Read(&text[0], text.size()));
        size_t pos = text.compare(0, key.size(), key) ? text.find("\n" + key) : 0;
        if (pos == std::string::npos)
                return wxString();
        pos = text.find(' ', pos) + 1;
        wxString name(text.substr(pos, text.find_first_of("\r\n", pos) - pos).c_str(), wxConvLibc);
        if (name.empty() || name.Contains("/") || name.Contains("\\") || name.Contains(":"))
                return wxString();
        return wxFileName(state.GetPath(), name).GetFullPath();
}

/* Finds the files a disc image needs next to it. Those that cannot go along (missing, or in another
   folder, where the image would not find them after the import) are added to left_out. */
static void find_companions(MachineExportFile &f, wxString &left_out) {
        wxFileName image(f.path);
        wxString folder = f.entry.BeforeLast('/') + "/";
        auto add = [&](const wxFileName &fn) {
                f.companions.push_back({folder + fn.GetFullName(), fn.GetFullPath()});
                if (fn.GetSize() != wxInvalidSize)
                        f.size += fn.GetSize();
        };
        wxFileName state(f.path + RECORDER_STATE_SUFFIX);
        bool sheet = image.GetExt().Lower() == "cue";
        wxFileName burnt_data(sheet ? f.path.BeforeLast('.') + RECORDER_DATA_SUFFIX : f.path + RECORDER_DATA_SUFFIX);
        bool has_burnt_data = false;
        if (state.FileExists()) { /* a recordable disc: what an ISO can't hold is in a BIN file with a sheet */
                add(state);
                has_burnt_data = burnt_data.FileExists();
                if (has_burnt_data)
                        add(burnt_data);
                wxFileName burnt_sheet(f.path + RECORDER_SHEET_SUFFIX);
                if (!sheet && burnt_sheet.FileExists())
                        add(burnt_sheet);
                wxString other = other_side(state);
                if (!other.empty() && wxFileName::FileExists(other))
                        for (const char *suffix : {"", RECORDER_STATE_SUFFIX, RECORDER_SHEET_SUFFIX})
                                if (wxFileName::FileExists(other + suffix))
                                        add(wxFileName(other + suffix));
        }
        if (!sheet)
                return;
        wxFFile in(f.path, "rb");
        if (!in.IsOpened())
                return;
        /* A CUE sheet is a small text: whatever comes after the first MB is not one. */
        std::string cue(1024 * 1024, '\0');
        cue.resize(in.Read(&cue[0], cue.size()));
        for (const std::string &track : cue_sheet_files(cue)) {
                wxString name(track.c_str(), wxConvLibc);
                /* wxFileName takes a plain name only (it asserts) */
                bool plain = !name.empty() && !name.Contains("/") && !name.Contains("\\") && !name.Contains(":");
                wxFileName fn(image.GetPath(), plain ? name : wxString());
                if (!plain || !fn.FileExists())
                        left_out += "\n" + image.GetFullName() + ": " + (name.empty() ? wxString(track.c_str(), wxConvISO8859_1) : name);
                else if (!has_burnt_data || !fn.SameAs(burnt_data))
                        add(fn);
        }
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

bool machine_export_scan(const wxString &name, const wxString &cfg_path, MachineExport &machine) {
        wxString text;
        if (!machine_file_read_text(cfg_path, text))
                return false;
        machine = MachineExport();
        machine.name = name;
        std::vector<ConfigLine> &lines = machine.lines;
        lines = parse_config(text);

        /* Each existing file named by a setting, once even if several settings name it. */
        std::vector<MachineExportFile> &files = machine.files;
        std::vector<int> &line_file = machine.line_file;
        line_file.assign(lines.size(), -1);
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
                        MachineExportFile f;
                        f.path = fn.GetFullPath();
                        f.label = file_label(l);
                        f.size = fn.GetSize() == wxInvalidSize ? wxULongLong(0) : fn.GetSize();
                        f.entry = wxString::Format("%s%d/%s", FILES_DIR, (int)files.size(), fn.GetFullName());
                        find_companions(f, machine.left_out);
                        index = files.size();
                        files.push_back(f);
                }
                line_file[i] = index;
        }
        return true;
}

void machine_export_add_roms(MachineExport &machine, const wxString &list) {
        MachineExportFile roms;
        roms.label = "ROM files";
        roms.size = 0;
        for (wxString line : wxSplit(list, '\n', 0)) {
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
        if (roms.roms.empty())
                return;
        machine.roms_index = machine.files.size();
        machine.files.push_back(roms);
}

static bool put_text(wxZipOutputStream &zip, const wxString &entry, const wxString &text) {
        wxScopedCharBuffer utf8 = text.utf8_str();
        return zip.PutNextEntry(entry) && zip.WriteAll(utf8.data(), utf8.length());
}

static bool put_file(wxZipOutputStream &zip, const wxString &entry, const wxString &path, CopyProgress &progress,
                     const wxString &message) {
        wxFFileInputStream in(path);
        if (!in.IsOk())
                return false;
        wxZipEntry *e = new wxZipEntry(entry, wxFileName(path).GetModificationTime(), in.GetLength());
        return zip.PutNextEntry(e) && copy_stream(in, zip, progress, message);
}

bool machine_export_write(const MachineExport &machine, const std::vector<bool> &chosen, const wxString &out_path,
                          const MachineProgress &report) {
        const wxString &name = machine.name;
        const std::vector<MachineExportFile> &files = machine.files;
        const std::vector<int> &line_file = machine.line_file;
        const int roms_index = machine.roms_index;
        std::vector<ConfigLine> lines = machine.lines;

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
                        CopyProgress progress(report, total);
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
        if (!ok)
                wxRemoveFile(part_path);
        return ok;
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

bool machine_import_open(const wxString &path, const std::function<bool(const wxString &)> &known_model,
                         MachineImport &machine, wxString &error) {
        auto fail = [&](const wxString &message) {
                error = message;
                return false;
        };

        /* First pass: the manifest, the configuration and what else the archive holds. */
        wxString manifest_text;
        machine = MachineImport();
        machine.path = path;
        bool has_manifest = false, has_cfg = false;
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
                                has_cfg = read_entry_text(zip, machine.config);
                        else
                                machine.entries.push_back({name, (wxULongLong)entry->GetSize()});
                }
        }
        if (!has_manifest)
                return fail(path + "\n\nis not a MetaPC machine file.");

        wxStringInputStream manifest_stream(manifest_text);
        wxFileConfig manifest(manifest_stream, wxConvUTF8);
        manifest.SetExpandEnvVars(false); /* "$HOME" in a name is just a name */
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
        if (!known_model(model_name))
                return fail(wxString::Format("This machine uses a motherboard (%s) that this version of MetaPC does not "
                                             "emulate.",
                                             model_name));

        machine.name = manifest.Read("name", wxFileName(path).GetName());
        return true;
}

static wxString machines_dir() {
        return wxFileName(wxFileName(wxString(pcem_path), "").GetPath(), "machines").GetFullPath();
}

bool machine_import_extract(const MachineImport &machine, const wxString &name, const wxString &cfg_path,
                            const MachineProgress &report, wxString &folder, wxString &error) {
        const wxString &path = machine.path;
        auto fail = [&](const wxString &message) {
                error = message;
                return false;
        };

        /* Where each archive file goes. Files of the same group (files/<n>/) stay together; a group whose name is
           taken already goes to its own subfolder. */
        std::map<wxString, wxString> targets;
        std::vector<wxString> nvr_entries;
        wxULongLong total = 0;
        folder.clear();
        bool has_files = false;
        for (const auto &e : machine.entries)
                has_files |= (e.first.StartsWith(FILES_DIR) || e.first.StartsWith(ROMS_DIR)) && safe_entry_name(e.first);
        /* Everything the machine brings (disk images, ROM files...) goes into its own folder,
           <data folder>/machines/<name>. */
        if (has_files)
                folder = unique_folder(machines_dir(), name);
        /* The names used in it: first the folders that may be made there, "roms" and one for each group. */
        std::set<wxString> taken = {"roms"};
        wxString roms_folder;
        std::map<wxString, wxString> group_folder;
        /* The names in each group: all its files go to the subfolder if one of them is taken (two CUE sheets
           may both have a "track01.bin"). */
        std::map<wxString, std::vector<wxString>> group_files;
        for (const auto &e : machine.entries)
                if (e.first.StartsWith(FILES_DIR) && safe_entry_name(e.first)) {
                        wxString rest = e.first.Mid(strlen(FILES_DIR));
                        group_files[rest.BeforeFirst('/')].push_back(rest.AfterFirst('/').Lower());
                        taken.insert(rest.BeforeFirst('/').Lower());
                }
        for (const auto &e : machine.entries) {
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
        std::vector<ConfigLine> lines = parse_config(machine.config);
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
                if (!line_fits(l))
                        return fail(too_long_message(l) + "\n\nImport it with a shorter name.");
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
                CopyProgress progress(report, total);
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
        return true;
}

/* ---------------------------------------------------------------- a machine's own files */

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
        if (!machine_file_read_text(cfg_path, text))
                return paths;
        for (const ConfigLine &l : parse_config(text)) {
                wxString path = line_path(l);
                if (!path.empty() && wxFileName(path).IsAbsolute() && (media || l.section != MACHINE_MEDIA_SECTION))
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
        return size == wxInvalidSize ? wxString("unknown size") : machine_file_format_size(size);
}

bool machine_file_move_folder(const wxString &cfg_path, const wxString &folder, const wxString &new_name,
                              wxString &new_folder) {
        new_folder = unique_folder(machines_dir(), new_name);
        wxString text;
        if (!machine_file_read_text(cfg_path, text))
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
                if (!line_fits(l))
                        return false;
        }
        /* Both or none: the machine is left as it was if its settings cannot follow the folder. */
        if (!wxRenameFile(folder, new_folder, false))
                return false;
        if (write_local_text(cfg_path, config_text(lines)))
                return true;
        wxRenameFile(new_folder, folder, false);
        return false;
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
        return l.section == MACHINE_MEDIA_SECTION ||
               (l.section.empty() && (l.key == "disc_a" || l.key == "disc_b" || l.key == "cdrom_path" ||
                                      l.key == "custom_bios" || l.key == "tape_image"));
}

/* A name for a copy of fn that is not in taken: "disk.img", "disk (2).img"... It is added to taken. */
static wxString free_name(const wxFileName &fn, std::set<wxString> &taken) {
        wxString file = fn.GetFullName(), ext = fn.GetExt().empty() ? wxString() : "." + fn.GetExt();
        for (int i = 2; taken.count(file.Lower()); i++)
                file = wxString::Format("%s (%d)%s", fn.GetName(), i, ext);
        taken.insert(file.Lower());
        return file;
}

bool machine_clone(const wxString &name, const wxString &cfg_path, const wxString &new_name,
                   const wxString &new_cfg_path, const MachineProgress &report, wxString &not_copied, wxString &error) {
        wxString text;
        not_copied.clear();
        if (!machine_file_read_text(cfg_path, text)) {
                error = wxString::Format("Could not read the configuration of \"%s\".", name);
                return false;
        }
        std::vector<ConfigLine> lines = parse_config(text);
        const std::vector<ConfigLine> old_lines = lines;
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
                        copies.push_back({fn.GetFullPath(), new_folder + wxFileName::GetPathSeparator() + rel});
                        taken.insert(rel.BeforeFirst(wxFileName::GetPathSeparator()).Lower());
                }
        }
        std::map<wxString, wxString> outside; /* file outside the folder -> its copy */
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
                                copies.push_back({ff.GetFullPath(), target + ff.GetFullPath().Mid(dir_len)});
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
                        outside[key] = wxFileName(new_folder, free_name(fn, taken)).GetFullPath();
                        copies.push_back({fn.GetFullPath(), outside[key]});
                }
                set_line_path(l, outside[key]);
        }
        for (size_t i = 0; i < lines.size(); i++)
                if (lines[i].value != old_lines[i].value && !line_fits(lines[i])) {
                        error = too_long_message(lines[i]) + "\n\nClone it with a shorter name.";
                        return false;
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
                CopyProgress progress(report, total);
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
        return true;
}
