#include "wx-bios.h"
#include "wx-utils.h"

#include <wx/dir.h>
#include <wx/ffile.h>
#include <wx/filename.h>
#include <wx/mstream.h>
#include <wx/stdpaths.h>
#include <wx/zipstrm.h>

#include <algorithm>
#include <memory>

extern "C" {
#include "mem_bios.h"
#include "paths.h"
}

/* Every size a machine can load, the largest first. */
static const long loadable_sizes[] = {0x40000, 0x20000, 0x10000, 0x8000, 0x4000, 0x2000};

static wxString join(const std::vector<wxString> &items) {
        wxString s;
        for (size_t i = 0; i < items.size(); i++)
                s += (i ? ", " : "") + items[i];
        return s;
}

/* "a 128 KB image", or "an image of 8, 16, ... or 256 KB". */
bool bios_size_wanted(long size, long wanted_size) {
        if (!custom_bios_size_supported(size))
                return false;
        return !wanted_size || size == wanted_size || (wanted_size < 0 && size <= -wanted_size);
}

wxString bios_size_text(long wanted_size) {
        if (wanted_size > 0)
                return wxString::Format("%ld KB", wanted_size / 1024);
        long low = 0, high = 0;
        for (long s : loadable_sizes)
                if (bios_size_wanted(s, wanted_size)) {
                        low = low && low < s ? low : s;
                        high = high > s ? high : s;
                }
        return wxString::Format("%ld to %ld KB", low / 1024, high / 1024);
}

static wxString kb_list(long wanted_size) {
        if (wanted_size > 0)
                return wxString::Format("a %ld KB image", wanted_size / 1024);
        std::vector<wxString> sizes;
        for (long s : loadable_sizes)
                if (bios_size_wanted(s, wanted_size))
                        sizes.push_back(wxString::Format("%ld", s / 1024));
        std::reverse(sizes.begin(), sizes.end());
        wxString last = sizes.back();
        sizes.pop_back();
        return "an image of " + join(sizes) + " or " + last + " KB";
}

wxString bios_library_dir() {
        wxFileName dir = wxFileName::DirName(wxString(pcem_path));
        dir.AppendDir("bios");
        return dir.GetPath(wxPATH_GET_VOLUME | wxPATH_GET_SEPARATOR);
}

/* The BIOS images in dir a machine can load (of wanted_size, if not 0), sorted by name. */
static std::vector<wxString> bios_files_in(const wxString &dir, long wanted_size) {
        std::vector<wxString> files;
        if (!wxDirExists(dir))
                return files;
        wxArrayString found;
        wxDir::GetAllFiles(dir, &found, wxEmptyString, wxDIR_FILES);
        for (const wxString &f : found) {
                long size = custom_bios_file_size(f.mb_str());
                if (bios_size_wanted(size, wanted_size))
                        files.push_back(f);
        }
        std::sort(files.begin(), files.end(), [](const wxString &a, const wxString &b) {
                return wxFileName(a).GetFullName().CmpNoCase(wxFileName(b).GetFullName()) < 0;
        });
        return files;
}

/* Where MetaPC's own BIOS images are installed: bios/ next to the executable (Windows),
   ../share/pcem/bios (Linux) or ../Resources/bios (the macOS bundle). */
static std::vector<wxString> installed_bios_dirs() {
        std::vector<wxString> dirs;
        wxString exe_dir = wxFileName(wxStandardPaths::Get().GetExecutablePath()).GetPath();
        for (const char *rel : {"bios", "../share/pcem/bios", "../Resources/bios"}) {
                wxFileName dir = wxFileName::DirName(exe_dir + wxFILE_SEP_PATH + wxString(rel));
                dir.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
                dirs.push_back(dir.GetPath());
        }
        return dirs;
}

/* f's name is already the name of one of files */
static bool name_known(const std::vector<wxString> &files, const wxString &f) {
        for (const wxString &g : files)
                if (wxFileName(g).GetFullName().CmpNoCase(wxFileName(f).GetFullName()) == 0)
                        return true;
        return false;
}

std::vector<wxString> bios_installed_files() {
        std::vector<wxString> files;
        /* once each: the first folder that has a name wins */
        for (const wxString &dir : installed_bios_dirs())
                for (const wxString &f : bios_files_in(dir, 0))
                        if (!name_known(files, f))
                                files.push_back(f);
        return files;
}

std::vector<wxString> bios_library_files(long wanted_size) {
        std::vector<wxString> files = bios_files_in(bios_library_dir(), wanted_size);
        /* MetaPC's own images, unless the user's library has a file of that name */
        for (const wxString &f : bios_installed_files())
                if (!name_known(files, f))
                        files.push_back(f);
        return files;
}

wxString bios_safe_filename(const wxString &name) {
        wxString base = wxFileName(name).GetFullName();
        wxString out;
        for (wxUniChar c : base)
                out += ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '.' ||
                        c == '_')
                               ? c
                               : wxUniChar('_');
        if (out.empty() || out.StartsWith("."))
                out = "bios" + out;
        return out;
}

/* ---------------------------------------------------------------- images */

struct RomFile {
        wxString name;
        std::vector<unsigned char> data;
};

/* An x86 BIOS starts at its reset vector, 16 bytes from the end, with a jump. */
static bool reset_vector_jumps(const std::vector<unsigned char> &image) {
        if (image.size() < 16)
                return false;
        unsigned char op = image[image.size() - 16];
        return op == 0xea || op == 0xe9 || op == 0xeb;
}

bool bios_has_reset_jump(const std::vector<unsigned char> &image) { return reset_vector_jumps(image); }

/* The smallest BIOS that comes in two halves: 32 KB, of a 286 board. The 8 and 16 KB files of an
   XT are whole. */
#define MIN_HALVES_SIZE 0x8000

/* Two halves joined start like a BIOS. Files of 16 KB are also XT BIOSes and BASIC ROMs, so a pair
   of those has to jump to segment F000h, not just have the byte of a jump there. */
static bool halves_jump(const std::vector<unsigned char> &image) {
        if (!reset_vector_jumps(image))
                return false;
        const unsigned char *jump = &image[image.size() - 16];
        return image.size() >= 0x10000 || (jump[0] == 0xea && jump[3] == 0x00 && jump[4] == 0xf0);
}

/* Which half of an even/odd BIOS pair a file name says it is: 0 even (low), 1 odd (high), -1 unknown. */
static int half_label(const wxString &name, const wxString &other) {
        wxString a = wxFileName(name).GetName().Lower(), b = wxFileName(other).GetName().Lower();
        if (a.Contains("even") || a.Contains("low"))
                return 0;
        if (a.Contains("odd") || a.Contains("high"))
                return 1;
        if (a.EndsWith("lo") || a.EndsWith("-l") || a.EndsWith("_l"))
                return 0;
        if (a.EndsWith("hi") || a.EndsWith("-h") || a.EndsWith("_h"))
                return 1;
        /* Names that differ only in their last letter, such as BIOSL/BIOSH or 386E/386O. */
        if (a.length() == b.length() && a.length() > 1 && a.Left(a.length() - 1) == b.Left(b.length() - 1)) {
                wxUniChar c = a.Last();
                if (c == 'l' || c == 'e')
                        return 0;
                if (c == 'h' || c == 'o')
                        return 1;
        }
        return -1;
}

static size_t common_prefix(const wxString &a, const wxString &b) {
        size_t n = 0;
        while (n < a.length() && n < b.length() && wxTolower(a[n]) == wxTolower(b[n]))
                n++;
        return n;
}

/* Finds the pair of half-size files that interleave into a valid BIOS image. Pairs whose names
   say which half they are, and whose names are most alike, are preferred. */
static bool interleave_halves(const std::vector<RomFile> &halves, long size, std::vector<unsigned char> &image,
                              wxString &name) {
        int best_score = -1;
        for (size_t i = 0; i < halves.size(); i++)
                for (size_t j = 0; j < halves.size(); j++) {
                        if (i == j || (long)halves[i].data.size() != size / 2 || (long)halves[j].data.size() != size / 2)
                                continue;
                        const RomFile &even = halves[i], &odd = halves[j];
                        int even_label = half_label(even.name, odd.name), odd_label = half_label(odd.name, even.name);
                        if (even_label == 1 || odd_label == 0)
                                continue; /* the names say the other way round */
                        std::vector<unsigned char> out(size);
                        for (long k = 0; k < size / 2; k++) {
                                out[2 * k] = even.data[k];
                                out[2 * k + 1] = odd.data[k];
                        }
                        if (!halves_jump(out))
                                continue;
                        int score = (even_label == 0 ? 100 : 0) + (odd_label == 1 ? 100 : 0) +
                                    (int)common_prefix(even.name, odd.name);
                        if (score > best_score) {
                                best_score = score;
                                image = out;
                                name = wxFileName(even.name).GetName() + "+" + wxFileName(odd.name).GetName() + ".bin";
                        }
                }
        return best_score >= 0;
}

bool bios_extract(const void *data, size_t len, long wanted_size, std::vector<unsigned char> &image, wxString &name,
                  wxString &error) {
        const unsigned char *bytes = (const unsigned char *)data;
        std::vector<long> sizes;
        for (long s : loadable_sizes)
                if (bios_size_wanted(s, wanted_size))
                        sizes.push_back(s);
        auto wanted = [&](long size) { return std::find(sizes.begin(), sizes.end(), size) != sizes.end(); };
        auto half_wanted = [&](long size) { return wanted(size * 2) && size * 2 >= MIN_HALVES_SIZE; };

        name.clear();
        if (len >= 4 && bytes[0] == 'P' && bytes[1] == 'K') {
                wxMemoryInputStream mem(bytes, len);
                wxZipInputStream zip(mem);
                std::unique_ptr<wxZipEntry> entry;
                std::vector<wxString> contents;
                std::vector<RomFile> files;
                while (entry.reset(zip.GetNextEntry()), entry) {
                        if (entry->IsDir())
                                continue;
                        wxFileOffset size = entry->GetSize();
                        contents.push_back(wxString::Format("%s (%lld KB)", entry->GetName(), (long long)size / 1024));
                        if (!wanted((long)size) && !half_wanted((long)size))
                                continue;
                        RomFile f;
                        f.name = wxFileName(entry->GetName()).GetFullName();
                        f.data.resize(size);
                        zip.Read(f.data.data(), size);
                        if ((wxFileOffset)zip.LastRead() != size) {
                                error = "Could not read " + entry->GetName() + " from the zip file.";
                                return false;
                        }
                        files.push_back(f);
                }

                /* An image that starts like a BIOS comes first, whole or in two halves: BIOSes for
                   16 and 32-bit boards often come as two chips, one holding the even bytes and one
                   the odd bytes, interleaved back into one image. Failing that, a whole image of a
                   right size, which the caller may still refuse. */
                for (int pass = 0; pass < 2; pass++)
                        for (long size : sizes) {
                                for (const RomFile &f : files)
                                        if ((long)f.data.size() == size && (pass || reset_vector_jumps(f.data))) {
                                                image = f.data;
                                                name = f.name;
                                                return true;
                                        }
                                if (!pass && size >= MIN_HALVES_SIZE && interleave_halves(files, size, image, name))
                                        return true;
                        }
                int halves = 0;
                for (const RomFile &f : files)
                        if (!wanted((long)f.data.size()))
                                halves++;
                if (halves >= 2)
                        error = "The zip file has halves of a BIOS, but MetaPC could not tell which holds the even bytes: "
                                "no order gives a valid start-up jump. It contains: " +
                                join(contents) + ".";
                else
                        error = "The zip file has no BIOS: MetaPC needs " + kb_list(wanted_size) +
                                " (or two halves of one). It contains: " +
                                (contents.empty() ? wxString("nothing") : join(contents)) + ".";
                return false;
        }

        if (!wanted((long)len)) {
                error = wxString::Format("The BIOS file is %ld KB, but MetaPC needs ", (long)(len / 1024)) +
                        kb_list(wanted_size) + ".";
                return false;
        }
        image.assign(bytes, bytes + len);
        return true;
}

static bool same_contents(const wxString &path, const std::vector<unsigned char> &image) {
        wxFFile f(path, "rb");
        if (!f.IsOpened() || f.Length() != (wxFileOffset)image.size())
                return false;
        std::vector<unsigned char> data(image.size());
        return f.Read(data.data(), data.size()) == data.size() && data == image;
}

wxString bios_save(const wxString &dir, const wxString &name, const std::vector<unsigned char> &image, wxString &error) {
        if (!wxFileName::Mkdir(dir, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL)) {
                error = "Could not create the folder " + dir;
                return "";
        }
        wxFileName fn(dir + bios_safe_filename(name.empty() ? wxString("bios.bin") : name));
        wxString base = fn.GetName();
        /* Another image of the same name is kept: a machine may use it, and a flash BIOS keeps
           its settings in a file named after its image. */
        for (int n = 2; fn.FileExists() && !same_contents(fn.GetFullPath(), image); n++)
                fn.SetName(wxString::Format("%s-%d", base, n));
        wxString path = fn.GetFullPath();
        if (fn.FileExists())
                return path;
        wxFile out;
        if (!out.Create(path, false) || out.Write(image.data(), image.size()) != image.size()) {
                error = "Could not write " + path;
                return "";
        }
        return path;
}

bool bios_import_dialog(wxWindow *parent, long wanted_size, wxString &path) {
        wxFileDialog dlg(parent, "Choose a BIOS file", "", "",
                         "BIOS images and zip files (*.bin;*.rom;*.zip)|*.bin;*.rom;*.zip|All files (*.*)|*.*",
                         wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (dlg.ShowModal() != wxID_OK)
                return false;
        wxString source = dlg.GetPath();

        wxFFile f(source, "rb");
        wxFileOffset len = f.IsOpened() ? f.Length() : -1;
        if (len < 0) {
                wx_messagebox(parent, "Could not read " + source + ".", "MetaPC", wxOK | wxICON_ERROR);
                return false;
        }
        if (len > 64 * 1024 * 1024) {
                wx_messagebox(parent, "The file is too large to be a BIOS or a zip file of one.", "MetaPC",
                              wxOK | wxICON_WARNING);
                return false;
        }
        std::vector<unsigned char> data((size_t)len);
        if (len && f.Read(data.data(), data.size()) != data.size()) {
                wx_messagebox(parent, "Could not read " + source + ".", "MetaPC", wxOK | wxICON_ERROR);
                return false;
        }

        std::vector<unsigned char> image;
        wxString name, error;
        if (!bios_extract(data.data(), data.size(), wanted_size, image, name, error)) {
                wx_messagebox(parent, error, "MetaPC", wxOK | wxICON_WARNING);
                return false;
        }
        if (!bios_has_reset_jump(image) &&
            wx_messagebox(parent,
                          "This image does not start with a jump at its reset vector, as a PC BIOS does, so the machine "
                          "may not start with it.\n\nUse it anyway?",
                          "MetaPC", wxYES_NO | wxICON_WARNING) != wxYES)
                return false;
        if (name.empty())
                name = wxFileName(source).GetFullName();
        wxString saved = bios_save(bios_library_dir(), name, image, error);
        if (saved.empty()) {
                wx_messagebox(parent, error, "MetaPC", wxOK | wxICON_ERROR);
                return false;
        }
        path = saved;
        return true;
}
