#ifndef _WX_MACHINEFILE_H_
#define _WX_MACHINEFILE_H_

#include <wx/wxprec.h>
#ifndef WX_PRECOMP
#include <wx/wx.h>
#endif

#include "machine-archive.h"

#include <functional>
#include <utility>
#include <vector>

/* Machine files (*.metapc): a ZIP archive holding everything one machine needs to run in another MetaPC
   installation of the same version or newer: its configuration, its NVR files (CMOS settings, flash) and
   the files its configuration points to (disk images, CD-ROM image, custom BIOS, its own discs and tapes). The archive carries a
   manifest, metapc-machine.ini, that marks it as a MetaPC machine and records the version that made it. */

/* Exports the machine name, whose configuration is cfg_path. The machine must be powered off. */
void machine_file_export(wxWindow *parent, const wxString &name, const wxString &cfg_path);

/* Asks for a .metapc file and imports it. cfg_path_for gives the configuration path of a machine name;
   ask_name lets the user choose a free name (it returns false when cancelled). Returns the name of the
   imported machine, or an empty string. */
wxString machine_file_import(wxWindow *parent, std::function<wxString(const wxString &)> cfg_path_for,
                             std::function<bool(wxString &)> ask_name);

/* The machine's own media: the floppy, CD and tape images that make its software package. They are listed on the
   Files page of its settings, go into its .metapc file and are the first ones the drives' menus offer. The
   list is in the [Media] section of the machine's configuration that is loaded; full paths here. */
std::vector<wxString> machine_media_get(MachineMediaKind kind);
/* Replaces all the lists: one of each kind, by MachineMediaKind. */
void machine_media_set(const std::vector<wxString> (&media)[MACHINE_MEDIA_KINDS]);
/* False if the configuration cannot hold the path (too long, or characters this system cannot use in it). */
bool machine_media_path_fits(const wxString &path);

/* Clones the machine name (configuration cfg_path) as new_name (new_cfg_path) with nothing shared: its
   NVR files, its own folder and every file its settings name (hard disk images...) are copied into the
   clone's own folder, <data folder>/machines/<new_name>, and the clone's settings point to the copies.
   Removable discs, CD images and BIOS library images outside the machine's folder are left shared. The
   machine must be powered off. Returns false, leaving nothing behind, if it failed or was cancelled. */
bool machine_file_clone(wxWindow *parent, const wxString &name, const wxString &cfg_path, const wxString &new_name,
                        const wxString &new_cfg_path);

#endif /* _WX_MACHINEFILE_H_ */
