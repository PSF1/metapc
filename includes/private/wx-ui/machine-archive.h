/* MetaPC - machine files (*.metapc) and a machine's own files: what needs no window. The dialogs are in
   wx-machinefile.cc; tests/machinefile tests this. */
#ifndef _MACHINE_ARCHIVE_H_
#define _MACHINE_ARCHIVE_H_

#include <wx/arrstr.h>
#include <wx/longlong.h>
#include <wx/string.h>

#include <functional>
#include <map>
#include <utility>
#include <vector>

/* Tells how an operation goes: what it is copying, how many bytes are done and how many there are. It returns
   false to cancel it. */
typedef std::function<bool(const wxString &message, wxULongLong done, wxULongLong total)> MachineProgress;

/* A machine configuration as text lines, so it goes into the archive as it is, every section included. */
struct ConfigLine {
        wxString text;
        wxString section; /* the section the line is in; empty for the main one */
        wxString key;     /* empty for a section header, blank or comment line */
        wxString value;
};

/* The section of a machine's configuration with its own media: floppy1, floppy2..., cd1, cd2..., tape1, tape2... */
enum MachineMediaKind { MACHINE_MEDIA_FLOPPY, MACHINE_MEDIA_CD, MACHINE_MEDIA_TAPE, MACHINE_MEDIA_KINDS };
static const char *const MACHINE_MEDIA_SECTION = "Media";
static const char *const MACHINE_MEDIA_KEYS[] = {"floppy", "cd", "tape"}; /* by MachineMediaKind */

/* ---------------------------------------------------------------- export */

struct MachineExportFile {
        wxString path;
        wxString label;
        wxULongLong size;
        wxString entry; /* its name inside the archive */
        /* For the ROM files, listed as one choice: each one's entry and path. */
        std::vector<std::pair<wxString, wxString>> roms;
        /* The files that go with it, next to it: the tracks of a CUE sheet, the state of a recordable disc. */
        std::vector<std::pair<wxString, wxString>> companions;
};

struct MachineExport {
        wxString name;
        std::vector<ConfigLine> lines; /* its configuration */
        std::vector<int> line_file;    /* for each line, the one of files it names, or -1 */
        std::vector<MachineExportFile> files;
        int roms_index = -1; /* the one of files that is the ROM files, or -1 */
        wxString left_out;   /* the tracks of CUE sheets that cannot go along, one "\nsheet: track" each */
};

/* Finds what the machine name, whose configuration is cfg_path, takes along. False if it cannot be read. */
bool machine_export_scan(const wxString &name, const wxString &cfg_path, MachineExport &machine);
/* Adds the ROM files the machine uses, from the list that --list-roms writes. */
void machine_export_add_roms(MachineExport &machine, const wxString &list);
/* Writes the archive with the chosen ones of machine.files. False, leaving no file (or the one that was there), if
   it failed or was cancelled. */
bool machine_export_write(const MachineExport &machine, const std::vector<bool> &chosen, const wxString &out_path,
                          const MachineProgress &report);

/* ---------------------------------------------------------------- import */

struct MachineImport {
        wxString path;   /* the archive */
        wxString name;   /* the machine's name when it was exported */
        wxString config; /* its configuration, as it is in the archive */
        std::vector<std::pair<wxString, wxULongLong>> entries; /* what else is in it: names and sizes */
};

/* Reads what the archive at path holds. False, with error set, if this MetaPC cannot import it. known_model tells
   if a motherboard (its internal name) is one it emulates. */
bool machine_import_open(const wxString &path, const std::function<bool(const wxString &)> &known_model,
                         MachineImport &machine, wxString &error);
/* Imports it as the machine name, whose configuration will be cfg_path. folder is where its files went, empty if it
   brings none. False, with error set and nothing left behind, if it failed or was cancelled. */
bool machine_import_extract(const MachineImport &machine, const wxString &name, const wxString &cfg_path,
                            const MachineProgress &report, wxString &folder, wxString &error);

/* ---------------------------------------------------------------- clone */

/* See machine_file_clone (wx-machinefile.h). not_copied lists the files both machines use, one "\nwhat: path" each.
   error is empty if it was cancelled or a copy failed. */
bool machine_clone(const wxString &name, const wxString &cfg_path, const wxString &new_name,
                   const wxString &new_cfg_path, const MachineProgress &report, wxString &not_copied, wxString &error);

/* ---------------------------------------------------------------- a machine's own files */

/* A text file in the C library's encoding, as configurations are. False if it cannot be read. */
bool machine_file_read_text(const wxString &path, wxString &text);
/* A size for the user: "12 KB", "1.4 MB". */
wxString machine_file_format_size(wxULongLong size);

/* Its NVR files (<nvr folder>/<name>.*). */
std::vector<wxString> machine_file_nvr(const wxString &name);
/* Its folder under <data folder>/machines (where an import puts its disks and ROMs): the one its settings point
   into, or an empty string if none or several. */
wxString machine_file_folder(const wxString &cfg_path);
/* <data folder>/machines/<name> if it exists (where an import of a machine of that name puts its files), else an
   empty string. */
wxString machine_file_named_folder(const wxString &name);
/* The other machines whose settings point into folder (a clone shares its original's files). */
wxArrayString machine_file_folder_users(const wxString &folder, const wxString &except_cfg);
wxString machine_file_folder_size(const wxString &folder);
/* Renames folder after new_name (made unique) and points the settings of cfg_path into the new one. */
bool machine_file_move_folder(const wxString &cfg_path, const wxString &folder, const wxString &new_name,
                              wxString &new_folder);

/* Copies ROM files (the name the machine opens each by, the file to copy) into a new folder of its own,
   <data folder>/machines/<name>/roms, for its machine_roms setting. Returns that ROM folder, or an empty
   string with error set (and nothing left behind). */
wxString machine_file_install_roms(const wxString &name, const std::vector<std::pair<wxString, wxString>> &roms,
                                   wxString &error);
/* The same into a ROM folder the machine already has, replacing files of the same name. */
bool machine_file_copy_roms(const wxString &roms_folder, const std::vector<std::pair<wxString, wxString>> &roms,
                            wxString &error);

/* Compares two MetaPC version strings ("v1.0.0-beta.4 build 1234abcd"). Returns <0, 0 or >0, or sets
   *known to false (returning 0) when either one is not a release version, such as "vNext". */
int machine_file_compare_versions(const wxString &a, const wxString &b, bool *known);

#endif /* _MACHINE_ARCHIVE_H_ */
