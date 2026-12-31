/* Machine files (*.metapc) and a machine's own files (src/wx-ui/machine-archive.cc), without a window: a machine is
   exported from one data folder and imported into another under a new name, cloned, renamed; archives that are not a
   machine, are from a newer version, are damaged or try to write elsewhere are refused; what fails or is cancelled
   leaves nothing behind.

   test-machine-archive <folder>: the data folders are made there. Everything in it is deleted first. */
#include "machine-archive.h"

#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/init.h>
#include <wx/log.h>
#include <wx/utils.h>
#include <wx/wfstream.h>
#include <wx/zipstrm.h>

#include <SDL.h> /* paths.c and fs-utils.c use it; it renames main() */

#ifdef _WIN32
#include <windows.h>
#endif
#include <locale.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <string>

extern "C" {
#include "paths.h"

void pclog(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vfprintf(stdout, format, ap);
        va_end(ap);
}
}

static int failures;
static const char *current = "";
static wxString work;

static void check(bool ok, const wxString &what) {
        if (ok)
                return;
        fprintf(stdout, "FAIL %s: %s\n", current, (const char *)what.utf8_str());
        failures++;
}

static void same(const wxString &got, const wxString &want, const wxString &what) {
        check(got == want, what + ": \"" + got + "\", expected \"" + want + "\"");
}

/* wxWidgets shows its asserts in a dialog, to the user of MetaPC too: here they fail the test. */
static void on_assert(const wxString &file, int line, const wxString &, const wxString &cond, const wxString &msg) {
        check(false, wxString::Format("wxWidgets assert at %s:%d: %s: ", file, line, cond) + msg);
}

/* ---------------------------------------------------------------- files */

/* size bytes that do not compress, different for each seed. */
static std::string noise(size_t size, unsigned seed) {
        std::string s(size, '\0');
        unsigned x = seed * 2654435761u + 1;
        for (char &c : s) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                c = (char)(x >> 11);
        }
        return s;
}

static void put(const wxString &path, const std::string &data) {
        wxFileName::Mkdir(wxFileName(path).GetPath(), wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
        wxFFile f(path, "wb");
        if (!f.IsOpened() || f.Write(data.data(), data.size()) != data.size())
                check(false, "could not write " + path);
}

static std::string get(const wxString &path) {
        if (!wxFileExists(path))
                return "(no file " + path.ToStdString() + ")";
        wxFFile f(path, "rb");
        std::string s(f.Length(), '\0');
        s.resize(f.Read(&s[0], s.size()));
        return s;
}

static void same_data(const wxString &path, const std::string &want) {
        check(get(path) == want, path + (wxFileExists(path) ? " has other contents" : " is not there"));
}

/* How many files there are under folder, at any depth. */
static size_t files_in(const wxString &folder) {
        wxArrayString all;
        return wxDirExists(folder) ? wxDir::GetAllFiles(folder, &all) : 0;
}

static bool folder_empty(const wxString &folder) {
        wxDir dir(folder);
        return !wxDirExists(folder) || (dir.IsOpened() && !dir.HasFiles() && !dir.HasSubDirs());
}

/* Another data folder, as another installation has: the code under test then works in it. */
static wxString use_data(const wxString &name) {
        wxString data = work + "/" + name + "/";
        for (const char *sub : {"", "configs", "nvr"})
                wxFileName::Mkdir(data + sub, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
        snprintf(pcem_path, sizeof(pcem_path), "%s", (const char *)data.mb_str());
        snprintf(configs_path, sizeof(configs_path), "%sconfigs/", pcem_path);
        snprintf(nvr_path, sizeof(nvr_path), "%snvr/", pcem_path);
        return data;
}

static wxString cfg_of(const wxString &data, const wxString &name) { return data + "configs/" + name + ".cfg"; }

/* A setting of a configuration file; section "" is the main one. "(not set)" if it is not there. */
static wxString setting(const wxString &cfg, const wxString &key, const wxString &section = "") {
        wxString text, now;
        machine_file_read_text(cfg, text);
        for (const wxString &line : wxSplit(text, '\n', 0)) {
                if (line.StartsWith("["))
                        now = line.AfterFirst('[').BeforeFirst(']');
                else if (now == section && line.StartsWith(key + " = "))
                        return line.Mid(key.length() + 3);
        }
        return "(not set)";
}

/* A setting that names a file, with '/' whatever the system. */
static wxString path_setting(const wxString &cfg, const wxString &key, const wxString &section = "") {
        wxString value = setting(cfg, key, section);
        value.Replace("\\", "/");
        return value;
}

static bool any_model(const wxString &model) { return model == "ami386dx"; }

/* ---------------------------------------------------------------- the machine */

static const char *const NAME = "Office 386";

/* A machine with a bit of everything, in data. */
static void make_machine(const wxString &data) {
        put(data + "machines/office/disk.img", noise(150000, 1));
        put(work + "/library/bios.bin", noise(65536, 2));
        put(work + "/library/game/game.cue", "FILE \"track1.bin\" BINARY\n  TRACK 01 MODE1/2352\n    INDEX 01 00:00:00\n"
                                             "FILE \"track2.bin\" BINARY\n  TRACK 02 AUDIO\n    INDEX 01 00:00:00\n");
        put(work + "/library/game/track1.bin", noise(5000, 3));
        put(work + "/library/game/track2.bin", noise(6000, 4));
        /* another disc with a track of the same name */
        put(work + "/library/music/music.cue", "FILE \"track1.bin\" BINARY\n  TRACK 01 AUDIO\n    INDEX 01 00:00:00\n");
        put(work + "/library/music/track1.bin", noise(7000, 5));
        put(work + "/library/boot.img", noise(3000, 6));
        put(work + "/library/burnt.iso", noise(4096, 7));
        put(work + "/library/burnt.iso.burn", "media = cd-r\nother-side burnt.side-b.iso\n");
        put(work + "/library/burnt.side-b.iso", noise(2048, 21)); /* what is behind it, with its state and its sheet */
        put(work + "/library/burnt.side-b.iso.burn", "media = cd-r\nother-side burnt.iso\n");
        put(work + "/library/burnt.side-b.iso.cue", "FILE \"burnt.side-b.iso\" BINARY\n");
        put(work + "/library/burnt.iso.bin", noise(4704, 12)); /* its audio tracks */
        put(work + "/library/burnt.iso.cue", "FILE \"burnt.iso\" BINARY\n");
        /* a disc half burnt, whose sheet names no file yet */
        put(work + "/library/half.cue", "");
        put(work + "/library/half.cue.burn", "media = cd-r\n");
        put(work + "/library/half.bin", noise(2352, 13));
        put(data + "nvr/Office 386.ami386dx.nvr", noise(128, 8));
        put(data + "nvr/Office 386.flash.bin", noise(256, 9));
        /* another machine whose name begins the same: its NVR stays */
        put(data + "nvr/Office 386.old.ami386dx.nvr", "not this machine's");
        put(cfg_of(data, "Office 386.old"), "model = ami386dx\n");
        wxString lib = work + "/library/";
        put(cfg_of(data, NAME),
            ("model = ami386dx\ncpu = 3\n# a comment\nhdc_fn = machines/office/disk.img\ndisc_a = " + lib + "boot.img\n" +
             "disc_b = \ncdrom_path = " + lib + "game/game.cue\ncustom_bios = " + lib + "bios.bin\n" +
             "machine_roms = \n\n[Some card]\nmemory = 1024\n\n[Media]\nfloppy1 = " + lib + "boot.img\ncd1 = " + lib +
             "music/music.cue\ncd2 = " + lib + "burnt.iso\ncd3 = " + lib + "half.cue\n")
                    .ToStdString());
}

static wxString rom_list(const wxString &data) {
        put(data + "roms/ami386/bios.bin", noise(9000, 10));
        put(data + "roms/vga.bin", noise(8000, 11));
        return "ami386\\bios.bin\t" + data + "roms/ami386/bios.bin\r\n./vga.bin\t" + data + "roms/vga.bin\n" +
               "gone.bin\t" + data + "roms/gone.bin\n../outside.bin\t" + data + "roms/vga.bin\n";
}

static wxString export_machine(const wxString &data, const wxString &name, const wxString &file, bool roms = true) {
        MachineExport machine;
        wxString out = work + "/" + file;
        check(machine_export_scan(name, cfg_of(data, name), machine), "the configuration was not read");
        same(machine.left_out, "", "tracks left out");
        if (roms)
                machine_export_add_roms(machine, rom_list(data));
        check(machine_export_write(machine, std::vector<bool>(machine.files.size(), true), out, MachineProgress()),
              "not exported");
        check(!wxFileExists(out + ".part"), "the temporary file was left");
        return out;
}

/* Imports file into data as name; the error, empty if it was imported. */
static wxString import_machine(const wxString &data, const wxString &file, const wxString &name, wxString &folder,
                               const MachineProgress &report = MachineProgress()) {
        MachineImport machine;
        wxString error;
        folder.clear();
        if (!machine_import_open(file, any_model, machine, error) ||
            !machine_import_extract(machine, name, cfg_of(data, name), report, folder, error))
                return error.empty() ? wxString("(no error text)") : error;
        return wxString();
}

static void nothing_left(const wxString &data) {
        check(files_in(data) == 0, "files were left behind");
        check(folder_empty(data + "machines"), "a folder was left behind");
}

/* ---------------------------------------------------------------- tests */

static void round_trip() {
        wxString data = use_data("round-from");
        make_machine(data);
        wxString file = export_machine(data, NAME, "round.metapc");

        MachineImport machine;
        wxString error;
        check(machine_import_open(file, any_model, machine, error), "refused: " + error);
        same(machine.name, NAME, "the name in the archive");

        wxString to = use_data("round-to"), folder;
        wxULongLong last = 0, all = 0;
        same(import_machine(to, file, "Copy", folder,
                            [&](const wxString &, wxULongLong done, wxULongLong total) {
                                    last = done;
                                    all = total;
                                    return true;
                            }),
             "", "error");
        check(last == all && all > 0, "the progress does not end at the total");
        check(wxFileName(folder, "").SameAs(wxFileName(to + "machines/Copy", "")), "imported into " + folder);

        wxString cfg = cfg_of(to, "Copy");
        /* what is not a file is as it was, comments and sections included */
        same(setting(cfg, "model"), "ami386dx", "model");
        same(setting(cfg, "cpu"), "3", "cpu");
        same(setting(cfg, "disc_b"), "", "disc_b");
        same(setting(cfg, "memory", "Some card"), "1024", "a card's setting");
        check(get(cfg).find("# a comment\n") != std::string::npos, "the comment is lost");

        /* the files, relative to the data folder */
        same(path_setting(cfg, "hdc_fn"), "machines/Copy/disk.img", "hard disk");
        same(path_setting(cfg, "disc_a"), "machines/Copy/boot.img", "floppy");
        same(path_setting(cfg, "floppy1", "Media"), "machines/Copy/boot.img", "the machine's own floppy, the same file");
        same(path_setting(cfg, "custom_bios"), "machines/Copy/bios.bin", "BIOS");
        same(path_setting(cfg, "cdrom_path"), "machines/Copy/game.cue", "CD");
        same(path_setting(cfg, "cd2", "Media"), "machines/Copy/burnt.iso", "recordable CD");
        same(path_setting(cfg, "machine_roms"), "machines/Copy/roms", "ROM folder");
        same_data(to + "machines/Copy/disk.img", noise(150000, 1));
        same_data(to + "machines/Copy/bios.bin", noise(65536, 2));
        same_data(to + "machines/Copy/boot.img", noise(3000, 6));
        same_data(to + "machines/Copy/burnt.iso", noise(4096, 7));
        same_data(to + "machines/Copy/burnt.iso.burn", "media = cd-r\nother-side burnt.side-b.iso\n");
        same_data(to + "machines/Copy/burnt.side-b.iso", noise(2048, 21));
        same_data(to + "machines/Copy/burnt.side-b.iso.burn", "media = cd-r\nother-side burnt.iso\n");
        same_data(to + "machines/Copy/burnt.side-b.iso.cue", "FILE \"burnt.side-b.iso\" BINARY\n");
        same_data(to + "machines/Copy/burnt.iso.bin", noise(4704, 12));
        same_data(to + "machines/Copy/burnt.iso.cue", "FILE \"burnt.iso\" BINARY\n");
        same(path_setting(cfg, "cd3", "Media"), "machines/Copy/half.cue", "half burnt CD");
        same_data(to + "machines/Copy/half.cue.burn", "media = cd-r\n");
        same_data(to + "machines/Copy/half.bin", noise(2352, 13));
        same_data(to + "machines/Copy/roms/ami386/bios.bin", noise(9000, 10));
        same_data(to + "machines/Copy/roms/vga.bin", noise(8000, 11));
        same_data(to + "machines/Copy/track1.bin", noise(5000, 3));
        same_data(to + "machines/Copy/track2.bin", noise(6000, 4));

        /* the second disc has a track1.bin too: it goes with its sheet to a folder of its own */
        wxString music = path_setting(cfg, "cd1", "Media");
        check(music.StartsWith("machines/Copy/") && music.EndsWith("/music.cue") && music != "machines/Copy/music.cue",
              "the second disc is " + music);
        same_data(to + music.BeforeLast('/') + "/track1.bin", noise(7000, 5));

        same_data(to + "nvr/Copy.ami386dx.nvr", noise(128, 8));
        same_data(to + "nvr/Copy.flash.bin", noise(256, 9));
        check(files_in(to + "nvr") == 2, "another machine's NVR came along");
        /* disk, floppy, BIOS, 2 sheets with 3 tracks, burnt + state + tracks + sheet, its
           other side + state + sheet, half burnt +
           state + tracks, 2 ROMs */
        check(files_in(to + "machines") == 20, wxString::Format("%d files imported", (int)files_in(to + "machines")));

        /* the same name's folder is taken: another one */
        same(import_machine(to, file, "Copy", folder), "", "second import, error");
        same(path_setting(cfg, "hdc_fn"), "machines/Copy (2)/disk.img", "hard disk of the second import");
}

static void left_out_files() {
        wxString data = use_data("some-from");
        make_machine(data);
        MachineExport machine;
        wxString out = work + "/some.metapc", folder;
        check(machine_export_scan(NAME, cfg_of(data, NAME), machine), "not read");
        machine_export_add_roms(machine, rom_list(data));
        std::vector<bool> chosen;
        for (const MachineExportFile &f : machine.files)
                chosen.push_back(f.label == "Custom BIOS");
        check(machine_export_write(machine, chosen, out, MachineProgress()), "not exported");
        wxString to = use_data("some-to");
        same(import_machine(to, out, "Copy", folder), "", "error");
        wxString cfg = cfg_of(to, "Copy");
        same(path_setting(cfg, "custom_bios"), "machines/Copy/bios.bin", "BIOS");
        for (const char *key : {"hdc_fn", "disc_a", "cdrom_path", "machine_roms"})
                same(setting(cfg, key), "", key);
        same(setting(cfg, "cd1", "Media"), "", "cd1");
        check(files_in(to + "machines") == 1, "files that were not chosen came along");
}

/* A CUE sheet whose tracks are missing or in another folder: told, and the rest goes along. */
static void missing_tracks() {
        wxString data = use_data("tracks");
        put(work + "/library/bad/bad.cue", "FILE \"here.bin\" BINARY\nFILE \"gone.bin\" BINARY\nFILE \"../bios.bin\" BINARY\n");
        put(work + "/library/bad/here.bin", "x");
        put(cfg_of(data, "m"), ("model = ami386dx\ncdrom_path = " + work + "/library/bad/bad.cue\n").ToStdString());
        MachineExport machine;
        check(machine_export_scan("m", cfg_of(data, "m"), machine), "not read");
        same(machine.left_out, "\nbad.cue: gone.bin\nbad.cue: ../bios.bin", "left out");
        check(machine.files.size() == 1 && machine.files[0].companions.size() == 1, "the track that is there does not go");
}

static void export_fails() {
        wxString data = use_data("fail-from");
        make_machine(data);
        MachineExport machine;
        check(!machine_export_scan("none", cfg_of(data, "none"), machine), "a machine that is not there was read");
        check(machine_export_scan(NAME, cfg_of(data, NAME), machine), "not read");
        std::vector<bool> chosen(machine.files.size(), true);
        wxString out = work + "/kept.metapc";
        put(out, "an older export");
        int steps = 0;
        check(!machine_export_write(machine, chosen, out, [&](const wxString &, wxULongLong, wxULongLong) { return ++steps < 4; }),
              "exported although it was cancelled");
        same_data(out, "an older export");
        check(!wxFileExists(out + ".part"), "the temporary file was left");
        /* a file that goes away before it is copied */
        wxRemoveFile(work + "/library/boot.img");
        check(!machine_export_write(machine, chosen, out, MachineProgress()), "exported without one of its files");
        same_data(out, "an older export");
        check(!wxFileExists(out + ".part"), "the temporary file was left");
}

/* An archive made by hand. */
static wxString archive(const wxString &file, const std::vector<std::pair<wxString, wxString>> &entries) {
        wxString path = work + "/" + file;
        wxFFileOutputStream out(path);
        wxZipOutputStream zip(out, -1, wxConvUTF8);
        for (const auto &e : entries) {
                wxScopedCharBuffer text = e.second.utf8_str();
                /* the internal name as it is, with no clean-up by wxZipEntry's constructor */
                wxZipEntry *entry = new wxZipEntry();
                entry->SetName(e.first, wxPATH_UNIX);
                zip.PutNextEntry(entry);
                zip.WriteAll(text.data(), text.length());
        }
        zip.Close();
        return path;
}

static wxString manifest(const wxString &version = "v1.5.0", const wxString &format = "1", const wxString &model = "ami386dx",
                         const wxString &name = "m") {
        return "[MetaPC machine]\nformat = " + format + "\nversion = " + version + "\nname = " + name + "\nmodel = " + model + "\n";
}

static void refused() {
        const wxString cfg = "model = ami386dx\n";
        wxString data = use_data("refused"), folder;
        struct {
                const char *what;
                wxString file, error;
        } cases[] = {
                {"no such file", work + "/nowhere.metapc", "Could not open"},
                {"no manifest", archive("r1.metapc", {{"machine.cfg", cfg}}), "is not a MetaPC machine file"},
                {"a newer version", archive("r2.metapc", {{"metapc-machine.ini", manifest("v1.5.1")}, {"machine.cfg", cfg}}),
                 "exported by MetaPC v1.5.1"},
                {"a newer format", archive("r3.metapc", {{"metapc-machine.ini", manifest("v1.5.0", "2")}, {"machine.cfg", cfg}}),
                 "Update MetaPC"},
                {"no format", archive("r4.metapc", {{"metapc-machine.ini", "[MetaPC machine]\n"}, {"machine.cfg", cfg}}),
                 "(unknown)"},
                {"no configuration", archive("r5.metapc", {{"metapc-machine.ini", manifest()}}), "has no machine configuration"},
                {"an unknown motherboard",
                 archive("r6.metapc", {{"metapc-machine.ini", manifest("v1.5.0", "1", "zx81")}, {"machine.cfg", cfg}}),
                 "motherboard (zx81)"},
        };
        for (const auto &c : cases) {
                wxString error = import_machine(data, c.file, "m", folder);
                check(error.Contains(c.error), wxString(c.what) + ": \"" + error + "\"");
        }
        put(work + "/text.metapc", "this is not a ZIP archive\n");
        check(!import_machine(data, work + "/text.metapc", "m", folder).empty(), "a text file was imported");
        nothing_left(data);

        /* an older version, and a build with no version ("vNext"), are taken */
        for (const char *version : {"v1.5.0", "v1.4.9", "v1.5.0-beta.2", "vNext"})
                same(import_machine(data, archive("ok.metapc", {{"metapc-machine.ini", manifest(version)}, {"machine.cfg", cfg}}),
                                    "m", folder),
                     "", wxString("version ") + version);
}

/* Entries that name a place outside the machine's folders are not extracted. */
static void unsafe_names() {
        wxString data = use_data("unsafe/data"), folder;
        std::vector<std::pair<wxString, wxString>> entries = {
                {"metapc-machine.ini", manifest()},
                {"machine.cfg", "model = ami386dx\nhdc_fn = $METAPC/files/0/../../../evil1\nhdd_fn = $METAPC/files/1/good.img\n"},
                {"files/0/../../../evil1", "x"},
                {"files/0/..", "x"},
                {"/evil2", "x"},
                {"files//evil3", "x"},
                {"files/2/sub/evil4", "x"},
                {"roms/../../../evil5", "x"},
                {"nvr/../evil6", "x"},
                {"nvr/sub/evil7", "x"},
                {"files/3/a\\..\\..\\evil8", "x"},
                {"files/4/c:evil9", "x"},
                {"other/evil10", "x"},
                {"files/1/good.img", "good"}};
        same(import_machine(data, archive("unsafe.metapc", entries), "m", folder), "", "error");
        same_data(data + "machines/m/good.img", "good");
        same(setting(cfg_of(data, "m"), "hdc_fn"), "", "the setting that named one of them");
        wxArrayString all;
        wxDir::GetAllFiles(work + "/unsafe", &all);
        for (const wxString &f : all)
                check(!f.Contains("evil"), "extracted " + f);
        check(all.size() == 2, wxString::Format("%d files, expected the disk and the configuration", (int)all.size()));
}

/* A download that stopped, or a bad disk: never a machine that lacks some of its files. */
static void damaged() {
        wxString data = use_data("damaged-from");
        make_machine(data);
        wxString file = export_machine(data, NAME, "whole.metapc"), folder;
        std::string whole = get(file);
        wxString to = use_data("damaged-to"), bad = work + "/bad.metapc";
        for (int percent = 5; percent < 100; percent += 5) {
                put(bad, whole.substr(0, whole.size() * percent / 100));
                check(!import_machine(to, bad, "m", folder).empty(), wxString::Format("imported with only %d%% of the file", percent));
                nothing_left(to);
                wxFileName::Rmdir(to + "machines", wxPATH_RMDIR_RECURSIVE);
                for (const wxString &f : {cfg_of(to, "m"), to + "nvr/m.ami386dx.nvr", to + "nvr/m.flash.bin"})
                        if (wxFileExists(f))
                                wxRemoveFile(f);
        }
        /* one wrong byte in the middle of the hard disk */
        std::string flipped = whole;
        flipped[whole.find(noise(150000, 1).substr(70000, 32)) != std::string::npos ? whole.find(noise(150000, 1).substr(70000, 32))
                                                                                  : 75000] ^= 0x55;
        put(bad, flipped);
        check(!import_machine(to, bad, "m", folder).empty(), "imported with a wrong byte");
        nothing_left(to);
}

static void import_cancelled() {
        wxString data = use_data("cancel-from");
        make_machine(data);
        wxString file = export_machine(data, NAME, "cancel.metapc"), folder;
        wxString to = use_data("cancel-to");
        for (int at = 1; at < 12; at += 3) {
                int steps = 0;
                check(!import_machine(to, file, "m", folder, [&](const wxString &, wxULongLong, wxULongLong) { return ++steps < at; })
                               .empty(),
                      "imported although it was cancelled");
                nothing_left(to);
        }
}

/* Names that mean something to the code that reads the manifest, or to the folders of an import. */
static void odd_names() {
        wxString data = use_data("odd-from"), folder;
        wxSetEnv("METAPC_TEST", "expanded");
        for (const char *name : {"100% $METAPC_TEST", "%METAPC_TEST%", "it's (2)", "a = b; c", "#1"}) {
                put(cfg_of(data, name), "model = ami386dx\n");
                wxString file = export_machine(data, name, "odd.metapc", false);
                MachineImport machine;
                wxString error;
                check(machine_import_open(file, any_model, machine, error), "refused: " + error);
                same(machine.name, name, "name");
        }

        /* disk images called as folders that the import makes: the ROM folder, and the one of a disc whose tracks
           have the names of another's */
        put(work + "/library/roms", "a disk");
        put(work + "/library/3", "another");
        put(work + "/library/one/d", "d one");
        put(work + "/library/two/d", "d two");
        put(cfg_of(data, "r"), ("model = ami386dx\nhdc_fn = " + work + "/library/roms\nhdd_fn = " + work + "/library/3\nhde_fn = " +
                                work + "/library/one/d\nhdf_fn = " + work + "/library/two/d\n")
                                       .ToStdString());
        wxString file = export_machine(data, "r", "roms.metapc");
        wxString to = use_data("odd-to");
        same(import_machine(to, file, "r", folder), "", "a disk image called \"roms\", error");
        wxString cfg = cfg_of(to, "r");
        same_data(to + path_setting(cfg, "hdc_fn"), "a disk");
        same_data(to + path_setting(cfg, "hdd_fn"), "another");
        same_data(to + path_setting(cfg, "hde_fn"), "d one");
        same_data(to + path_setting(cfg, "hdf_fn"), "d two");
        same_data(to + path_setting(cfg, "machine_roms") + "/vga.bin", noise(8000, 11));
}

/* The configuration loader (config.c) reads lines of up to 254 characters: a longer path would be cut. The long lines
   here come from a long setting name, as Windows takes paths of up to 260 characters. */
static void long_paths() {
        wxString data = use_data("long"), folder;
        const size_t path_length = (data + "machines/m/d.img").length();
        for (size_t line = 252; line <= 257; line++) {
                wxString key('k', line - 3 - path_length);
                wxString file = archive("long.metapc", {{"metapc-machine.ini", manifest()},
                                                        {"machine.cfg", "model = ami386dx\n[Some card]\n" + key +
                                                                                " = $METAPC/files/0/d.img\n"},
                                                        {"files/0/d.img", "x"}});
                wxString error = import_machine(data, file, "m", folder), what = wxString::Format("a line of %d: ", (int)line);
                if (line <= 254) {
                        same(error, "", what + "error");
                        same(path_setting(cfg_of(data, "m"), key, "Some card"), data + "machines/m/d.img", what + "the path");
                        wxFileName::Rmdir(data + "machines", wxPATH_RMDIR_RECURSIVE);
                        wxRemoveFile(cfg_of(data, "m"));
                } else {
                        check(error.Contains("too long"), what + "error \"" + error + "\"");
                        nothing_left(data);
                }
        }
        /* a machine whose path fits, and does not with a longer name */
        wxString key('k', 240 - 3 - path_length), name('n', 64), not_copied, error, moved;
        put(data + "machines/s/d.img", "x");
        wxString native = wxFileName(data + "machines/s/d.img").GetFullPath();
        put(cfg_of(data, "s"), ("model = ami386dx\n[Some card]\n" + key + " = " + native + "\n").ToStdString());
        check(!machine_clone("s", cfg_of(data, "s"), name, cfg_of(data, name), MachineProgress(), not_copied, error),
              "cloned with a path that does not fit in its configuration");
        check(error.Contains("too long"), "clone, error: \"" + error + "\"");
        check(!wxDirExists(data + "machines/" + name) && !wxFileExists(cfg_of(data, name)), "the clone left something");
        std::string before = get(cfg_of(data, "s"));
        check(!machine_file_move_folder(cfg_of(data, "s"), data + "machines/s", name, moved),
              "its folder was renamed to one that does not fit in its configuration");
        check(wxFileExists(data + "machines/s/d.img") && get(cfg_of(data, "s")) == before, "the machine lost its folder");
}

static void clone() {
        wxString data = use_data("clone"), not_copied, error;
        make_machine(data);
        wxString lib = work + "/library/";
        put(lib + "one/disk.img", "disk one");
        put(lib + "two/disk.img", "disk two");
        put(lib + "one/raw", "raw one");
        put(lib + "two/raw", "raw two");
        put(lib + "roms", "a disk called roms");
        put(data + "machines/office/notes/readme.txt", "notes");
        put(data + "machines/office/roms/ami386/bios.bin", noise(9000, 10));
        std::string text = get(cfg_of(data, NAME));
        put(cfg_of(data, NAME), text.substr(0, text.find("machine_roms")) +
                                        ("hdd_fn = " + lib + "one/disk.img\nhde_fn = " + lib + "two/disk.img\nhdf_fn = " + lib +
                                         "one/raw\nhdg_fn = " + lib + "two/raw\nhdh_fn = " + lib + "gone.img\nhdi_fn = " + lib +
                                         "one/disk.img\nmachine_roms = machines/office/roms\n")
                                                .ToStdString() +
                                        text.substr(text.find("\n[Some card]")) + "[More]\ndisk = " +
                                        (lib + "roms\n").ToStdString());
        check(machine_clone(NAME, cfg_of(data, NAME), "Twin", cfg_of(data, "Twin"), MachineProgress(), not_copied, error),
              "not cloned: " + error);
        same(not_copied, "\nHard disk (IDE 5): " + lib + "gone.img", "not copied");
        wxString cfg = cfg_of(data, "Twin");
        same(path_setting(cfg, "hdc_fn"), "machines/Twin/disk.img", "the disk in its folder");
        same(path_setting(cfg, "hdd_fn"), "machines/Twin/disk (2).img", "a disk outside");
        same(path_setting(cfg, "hde_fn"), "machines/Twin/disk (3).img", "another of the same name");
        same(path_setting(cfg, "hdf_fn"), "machines/Twin/raw", "one with no extension");
        same(path_setting(cfg, "hdg_fn"), "machines/Twin/raw (2)", "another of the same name with no extension");
        same(path_setting(cfg, "hdi_fn"), "machines/Twin/disk (2).img", "the same file twice");
        same_data(data + "machines/Twin/disk.img", noise(150000, 1));
        same_data(data + "machines/Twin/disk (2).img", "disk one");
        same_data(data + "machines/Twin/disk (3).img", "disk two");
        same_data(data + "machines/Twin/raw (2)", "raw two");
        same_data(data + "machines/Twin/notes/readme.txt", "notes");
        same(path_setting(cfg, "machine_roms"), "machines/Twin/roms", "ROM folder");
        same_data(data + "machines/Twin/roms/ami386/bios.bin", noise(9000, 10));
        same_data(path_setting(cfg, "disk", "More"), "a disk called roms");
        same_data(data + "nvr/Twin.ami386dx.nvr", noise(128, 8));
        check(!wxFileExists(data + "nvr/Twin.old.ami386dx.nvr"), "another machine's NVR was cloned");
        /* removable discs and the BIOS library outside its folder are shared */
        same(path_setting(cfg, "disc_a"), lib + "boot.img", "floppy");
        same(path_setting(cfg, "custom_bios"), lib + "bios.bin", "BIOS");
        same_data(data + "machines/office/disk.img", noise(150000, 1));

        for (int at = 1; at < 12; at += 3) {
                int steps = 0;
                size_t before = files_in(data);
                check(!machine_clone(NAME, cfg_of(data, NAME), "Half", cfg_of(data, "Half"),
                                     [&](const wxString &, wxULongLong, wxULongLong) { return ++steps < at; }, not_copied, error),
                      "cloned although it was cancelled");
                same(error, "", "cancelled, error");
                check(files_in(data) == before && !wxDirExists(data + "machines/Half"), "the cancelled clone left something");
        }
}

/* The ROM folder of a machine is outside its own folder (clones were made so once): copied whole. */
static void clone_roms_outside() {
        wxString data = use_data("outside"), not_copied, error;
        put(work + "/library/set/ami386/bios.bin", noise(9000, 10));
        put(work + "/library/set/vga.bin", noise(8000, 11));
        put(cfg_of(data, "m"), ("model = ami386dx\nmachine_roms = " + work + "/library/set\n").ToStdString());
        check(machine_clone("m", cfg_of(data, "m"), "Twin", cfg_of(data, "Twin"), MachineProgress(), not_copied, error),
              "not cloned: " + error);
        same(path_setting(cfg_of(data, "Twin"), "machine_roms"), "machines/Twin/set", "ROM folder");
        same_data(data + "machines/Twin/set/ami386/bios.bin", noise(9000, 10));
        same_data(data + "machines/Twin/set/vga.bin", noise(8000, 11));
}

static void own_folder() {
        wxString data = use_data("own"), moved;
        make_machine(data);
        wxString cfg = cfg_of(data, NAME), folder = machine_file_folder(cfg);
        check(wxFileName(folder, "").SameAs(wxFileName(data + "machines/office", "")), "its folder is " + folder);
        check(machine_file_nvr(NAME).size() == 2, "its NVR files");
        put(cfg_of(data, "guest"), "model = ami386dx\n[Media]\nfloppy1 = machines/office/disk.img\n");
        wxArrayString users = machine_file_folder_users(folder, cfg);
        check(users.size() == 1 && users[0] == "guest", "who else uses the folder");

        put(data + "machines/New/other", "in the way");
        check(machine_file_move_folder(cfg, folder, "New", moved), "not renamed");
        same(path_setting(cfg, "hdc_fn"), "machines/New (2)/disk.img", "hard disk");
        same_data(data + "machines/New (2)/disk.img", noise(150000, 1));
        same(path_setting(cfg, "disc_a"), work + "/library/boot.img", "floppy elsewhere");

        /* a machine with files in two machines' folders has none of its own */
        put(cfg_of(data, "both"), "hdc_fn = machines/New (2)/disk.img\nhdd_fn = machines/New/other\n");
        same(machine_file_folder(cfg_of(data, "both")), "", "folder of a machine that uses two");

        /* ROM files of its own */
        wxString error;
        wxString roms = machine_file_install_roms("New", {{"a/b.bin", data + "machines/New/other"}}, error);
        same_data(roms + "/a/b.bin", "in the way");
        check(machine_file_install_roms("Bad", {{"b.bin", data + "nothing"}}, error).empty() && !error.empty(),
              "installed a ROM that is not there");
        check(!wxDirExists(data + "machines/Bad"), "a failed ROM folder was left");
}

int main(int argc, char **argv) {
        static const struct {
                const char *name;
                void (*run)();
        } tests[] = {{"round trip", round_trip},     {"files left out", left_out_files}, {"missing tracks", missing_tracks},
                     {"export fails", export_fails}, {"refused", refused},               {"unsafe names", unsafe_names},
                     {"damaged", damaged},           {"import cancelled", import_cancelled}, {"odd names", odd_names},
                     {"long paths", long_paths},     {"clone", clone},                   {"clone, ROMs outside", clone_roms_outside},
                     {"own folder", own_folder}};

#ifdef _WIN32
        /* a crash ends the test, with no dialog */
        SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
#endif
        wxInitializer init;
        wxSetAssertHandler(on_assert);
        wxLogNull quiet;
        setlocale(LC_ALL, "");
        if (!init.IsOk() || argc < 2) {
                fprintf(stderr, "usage: test-machine-archive <folder for its files>\n");
                return 2;
        }
        wxFileName folder(wxString(argv[1]), "");
        folder.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
        for (const auto &t : tests) {
                /* a short folder name: the paths of the long ones must fit in Windows' 260 characters */
                work = folder.GetPath() + "/w";
                work.Replace("\\", "/");
                if (wxDirExists(work))
                        wxFileName::Rmdir(work, wxPATH_RMDIR_RECURSIVE);
                wxFileName::Mkdir(work, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL);
                current = t.name;
                int before = failures;
                t.run();
                fflush(stdout);
                fprintf(stdout, "%s %s\n", failures == before ? "ok  " : "FAILED", t.name);
        }
        if (!failures)
                wxFileName::Rmdir(work, wxPATH_RMDIR_RECURSIVE);
        fprintf(stdout, failures ? "%d FAILED\n" : "ALL PASSED\n", failures);
        return failures != 0;
}
