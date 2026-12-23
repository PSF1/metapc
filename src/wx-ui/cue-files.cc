#include "cue-files.h"

#include <algorithm>
#include <ctype.h>

std::vector<std::string> cue_sheet_files(const std::string &cue) {
        static const char *BLANK = " \t\r";
        std::vector<std::string> files;
        size_t pos = 0;
        /* a byte order mark, which some programs write */
        if (cue.compare(0, 3, "\xef\xbb\xbf") == 0)
                pos = 3;
        while (pos < cue.size()) {
                size_t end = cue.find('\n', pos);
                if (end == std::string::npos)
                        end = cue.size();
                std::string line = cue.substr(pos, end - pos);
                pos = end + 1;

                size_t start = line.find_first_not_of(BLANK);
                if (start == std::string::npos)
                        continue;
                size_t stop = line.find_first_of(BLANK, start);
                if (stop == std::string::npos)
                        continue;
                std::string command = line.substr(start, stop - start);
                for (char &c : command)
                        c = (char)toupper((unsigned char)c);
                if (command != "FILE")
                        continue;
                start = line.find_first_not_of(BLANK, stop);
                if (start == std::string::npos)
                        continue;
                if (line[start] == '"') {
                        start++;
                        stop = line.find('"', start);
                } else
                        stop = line.find_first_of(BLANK, start);
                std::string name = line.substr(start, stop == std::string::npos ? std::string::npos : stop - start);
                if (!name.empty() && std::find(files.begin(), files.end(), name) == files.end())
                        files.push_back(name);
        }
        return files;
}
