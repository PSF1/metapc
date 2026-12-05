#ifndef _WX_BIOS_H_
#define _WX_BIOS_H_

#include <wx/wxprec.h>
#ifndef WX_PRECOMP
#include <wx/wx.h>
#endif

#include <vector>

/* BIOS images the user chooses for a machine in place of its model's ROM set: taken out of a
   zip when needed (joining even/odd halves), checked, and kept in the "bios" folder of MetaPC's
   data directory, the user's BIOS library. */

/* A wanted BIOS size, where one is asked for: 0 any size MetaPC loads, more than 0 exactly
   that size, less than 0 any size MetaPC loads up to -wanted_size (an XT takes 8 to 64 KB). */
bool bios_size_wanted(long size, long wanted_size);
/* The wanted size in words: "64 KB", "8 to 64 KB". */
wxString bios_size_text(long wanted_size);

/* The user's BIOS library folder, with a trailing separator. */
wxString bios_library_dir();

/* The BIOS images in the library that a machine can load, sorted by name. With wanted_size
   non-zero, only images of that size. Then the images installed with MetaPC (its own test
   BIOS), which suit any machine, whatever wanted_size says. */
std::vector<wxString> bios_library_files(long wanted_size);

/* The BIOS images installed with MetaPC (its own test BIOS), sorted by name. */
std::vector<wxString> bios_installed_files();

/* A file name made only of letters, digits, '-', '.' and '_'. */
wxString bios_safe_filename(const wxString &name);

/* Takes the BIOS image out of a download or a file: a zip, or the image itself. With
   wanted_size non-zero only an image of that size is taken, else any size a machine can load
   (the largest first). name is the image's name in the zip, or empty for a bare image. Returns
   false with an error the user can read. */
bool bios_extract(const void *data, size_t len, long wanted_size, std::vector<unsigned char> &image, wxString &name,
                  wxString &error);

/* Whether the image starts the way an x86 BIOS does: a jump at its reset vector. */
bool bios_has_reset_jump(const std::vector<unsigned char> &image);

/* Saves the image in dir as name. An identical file of that name is reused; a different one
   is kept, and the image gets a numbered name instead. Returns the path, or empty and an error. */
wxString bios_save(const wxString &dir, const wxString &name, const std::vector<unsigned char> &image, wxString &error);

/* Asks for a BIOS file on this computer (an image or a zip) and imports it into the library.
   With wanted_size non-zero only an image of that size is accepted. Returns true and the
   imported image's path, or false if the user cancelled or the file cannot be used (the user
   has been told why). */
bool bios_import_dialog(wxWindow *parent, long wanted_size, wxString &path);

#endif /* _WX_BIOS_H_ */
