/* The track files a CUE sheet names (src/wx-ui/cue-files.cc). */

#include "cue-files.h"

#include <stdio.h>

static int failures = 0;

static void check(const char *what, const std::string &cue, const std::vector<std::string> &expected) {
        std::vector<std::string> got = cue_sheet_files(cue);
        if (got == expected)
                return;
        printf("FAIL %s: got", what);
        for (const std::string &s : got)
                printf(" [%s]", s.c_str());
        printf("\n");
        failures++;
}

int main() {
        check("empty", "", {});
        check("one quoted", "FILE \"My game.bin\" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n", {"My game.bin"});
        check("unquoted, no newline at the end", "FILE game.bin BINARY", {"game.bin"});
        check("lower case and indented", "\t file \"a.bin\" binary\n", {"a.bin"});
        check("one per track", "FILE \"1.bin\" BINARY\nTRACK 01 AUDIO\nFILE \"2.bin\" BINARY\nTRACK 02 AUDIO\n", {"1.bin", "2.bin"});
        check("the same twice", "FILE \"1.bin\" BINARY\nFILE \"1.bin\" BINARY\n", {"1.bin"});
        check("not FILE", "CDTEXTFILE \"x.cdt\"\nREM FILE \"no.bin\"\nTITLE \"FILE\"\nFILENAME a\n", {});
        check("byte order mark", "\xef\xbb\xbf" "FILE \"a.bin\" BINARY\n", {"a.bin"});
        check("nothing after it", "FILE\nFILE \nFILE \"\" BINARY\n", {});
        check("unclosed quote", "FILE \"a.bin\n", {"a.bin"});
        if (!failures)
                printf("All CUE sheet tests passed\n");
        return failures ? 1 : 0;
}
