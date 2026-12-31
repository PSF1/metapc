/* Which BIOS image MetaPC takes out of a zip file (bios_extract(), src/wx-ui/wx-bios.cc):
   a whole one, or two halves with the even and the odd bytes. The zip files are made here.
   With arguments, FILE SIZE OUT: writes the image taken out of a real zip file to OUT. */
#include "wx-bios.h"
#include "wx-utils.h"

#include <SDL.h> /* paths.c uses it; it renames main() */
#include <stdio.h>
#include <stdlib.h>
#include <wx/ffile.h>
#include <wx/init.h>
#include <wx/mstream.h>
#include <wx/zipstrm.h>

extern "C" {
void pclog(const char *, ...) {}
int custom_bios_size_supported(long size) {
        return size == 0x2000 || size == 0x4000 || size == 0x8000 || size == 0x10000 || size == 0x20000 || size == 0x40000;
}
long custom_bios_file_size(const char *) { return -1; }
}
int wx_messagebox(wxWindow *, const wxString &, const wxString &, int) { return wxOK; }

typedef std::vector<unsigned char> Bytes;
struct Entry {
        const char *name;
        Bytes data;
};

static int failures;

/* An image that is a BIOS: its reset vector jumps to F000:E05B. */
static Bytes bios(long size, int seed) {
        static const unsigned char jump[] = {0xea, 0x5b, 0xe0, 0x00, 0xf0};
        Bytes b(size);
        for (long c = 0; c < size; c++)
                b[c] = (unsigned char)((c * 7 + c / 256 + seed) & 0x7f);
        std::copy(jump, jump + sizeof(jump), b.end() - 16);
        return b;
}

static Bytes half(const Bytes &b, int odd) {
        Bytes h;
        for (size_t c = odd; c < b.size(); c += 2)
                h.push_back(b[c]);
        return h;
}

/* want empty: nothing in the zip is a BIOS */
static void check(const char *what, const std::vector<Entry> &entries, long wanted, const Bytes &want, const char *want_name) {
        wxMemoryOutputStream mem;
        {
                wxZipOutputStream zip(mem);
                for (const Entry &e : entries) {
                        zip.PutNextEntry(e.name);
                        zip.Write(e.data.data(), e.data.size());
                }
        }
        Bytes data(mem.GetSize()), image;
        wxString name, error;
        mem.CopyTo(data.data(), data.size());
        bool ok = bios_extract(data.data(), data.size(), wanted, image, name, error);
        if (ok != !want.empty() || (ok && (image != want || name != want_name))) {
                fprintf(stdout, "%s: got %s \"%s\", %ld bytes; %s\n", what, ok ? "an image" : "nothing",
                        (const char *)name.mb_str(), (long)image.size(), (const char *)error.mb_str());
                failures++;
        }
}

int main(int argc, char **argv) {
        wxInitializer init;

        if (argc == 4) {
                wxFFile in(argv[1], "rb"), out(argv[3], "wb");
                Bytes data(in.IsOpened() ? in.Length() : 0), image;
                wxString name, error;
                if (data.empty() || in.Read(data.data(), data.size()) != data.size())
                        return 1;
                if (!bios_extract(data.data(), data.size(), strtol(argv[2], NULL, 0), image, name, error)) {
                        fprintf(stdout, "%s\n", (const char *)error.mb_str());
                        return 1;
                }
                fprintf(stdout, "%s: %ld bytes\n", (const char *)name.mb_str(), (long)image.size());
                return out.Write(image.data(), image.size()) == image.size() ? 0 : 1;
        }

        for (long size = 0x8000; size <= 0x20000; size *= 2) {
                Bytes b = bios(size, 1);
                /* The high chip comes first, as in the zip of the Suntac C008 board's 32 KB BIOS */
                check("halves, hi and lo", {{"X/hi.BIN", half(b, 1)}, {"X/lo.BIN", half(b, 0)}}, -0x20000, b, "lo+hi.bin");
                check("halves, no label", {{"IC22.bin", half(b, 0)}, {"IC23.bin", half(b, 1)}}, -0x20000, b, "IC22+IC23.bin");
                check("whole", {{"a.bin", b}}, -0x20000, b, "a.bin");
        }
        /* The 16 KB XT BIOS is whole: the other files of its size are not its half */
        Bytes xt = bios(0x4000, 2);
        check("XT BIOS, BASIC beside it", {{"basic.bin", Bytes(0x4000, 0x55)}, {"xt.bin", xt}}, -0x10000, xt, "xt.bin");
        /* Files of 16 KB whose first byte after interleaving happens to be a jump, but not to the BIOS */
        Bytes a(0x4000, 0x11), c(0x4000, 0x22);
        a[0x4000 - 8] = 0xea;
        check("XT BIOS, a jump by chance", {{"a.bin", a}, {"c.bin", c}, {"xt.bin", xt}}, -0x10000, xt, "xt.bin");
        /* A machine that takes 16 KB at most is not given 32 */
        Bytes b = bios(0x8000, 3);
        check("halves too big together", {{"hi.bin", half(b, 1)}, {"xt.bin", xt}, {"lo.bin", half(b, 0)}}, 0x4000, xt, "xt.bin");

        if (failures) {
                fprintf(stdout, "%d check(s) failed\n", failures);
                return 1;
        }
        fprintf(stdout, "BIOS files: all checks passed\n");
        return 0;
}
