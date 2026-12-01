#ifndef _WX_MACHINEFILE_H_
#define _WX_MACHINEFILE_H_

#include <wx/wxprec.h>
#ifndef WX_PRECOMP
#include <wx/wx.h>
#endif

#include <functional>

/* Machine files (*.metapc): a ZIP archive holding everything one machine needs to run in another MetaPC
   installation of the same version or newer: its configuration, its NVR files (CMOS settings, flash) and
   the files its configuration points to (disk images, CD-ROM image, custom BIOS). The archive carries a
   manifest, metapc-machine.ini, that marks it as a MetaPC machine and records the version that made it. */

/* Exports the machine name, whose configuration is cfg_path. The machine must be powered off. */
void machine_file_export(wxWindow *parent, const wxString &name, const wxString &cfg_path);

/* Asks for a .metapc file and imports it. cfg_path_for gives the configuration path of a machine name;
   ask_name lets the user choose a free name (it returns false when cancelled). Returns the name of the
   imported machine, or an empty string. */
wxString machine_file_import(wxWindow *parent, std::function<wxString(const wxString &)> cfg_path_for,
                             std::function<bool(wxString &)> ask_name);

/* Compares two MetaPC version strings ("v1.0.0-beta.4 build 1234abcd"). Returns <0, 0 or >0, or sets
   *known to false (returning 0) when either one is not a release version, such as "vNext". */
int machine_file_compare_versions(const wxString &a, const wxString &b, bool *known);

#endif /* _WX_MACHINEFILE_H_ */
