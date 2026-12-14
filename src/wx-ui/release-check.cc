#include "release-check.h"
#include "mcp-json.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <vector>

struct Version {
        std::vector<long> core;
        std::vector<std::string> pre;
};

static std::vector<std::string> split(const std::string &s, char sep) {
        std::vector<std::string> parts;
        size_t start = 0;
        while (true) {
                size_t end = s.find(sep, start);
                parts.push_back(s.substr(start, end == std::string::npos ? std::string::npos : end - start));
                if (end == std::string::npos)
                        return parts;
                start = end + 1;
        }
}

static bool is_number(const std::string &s) {
        if (s.empty() || s.size() > 9)
                return false;
        for (char c : s)
                if (!isdigit((unsigned char)c))
                        return false;
        return true;
}

static bool parse_version(std::string s, Version &v) {
        size_t first = s.find_first_not_of(" \t");
        s = first == std::string::npos ? "" : s.substr(first);
        s = s.substr(0, s.find(' '));
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V'))
                s = s.substr(1);
        size_t dash = s.find('-');
        std::string core = s.substr(0, dash), pre = dash == std::string::npos ? "" : s.substr(dash + 1);
        for (const std::string &part : split(core, '.')) {
                if (!is_number(part))
                        return false;
                v.core.push_back(atol(part.c_str()));
        }
        if (!pre.empty())
                v.pre = split(pre, '.');
        return !v.core.empty();
}

int version_compare(const std::string &a, const std::string &b, bool *known) {
        Version va, vb;
        *known = parse_version(a, va) && parse_version(b, vb);
        if (!*known)
                return 0;
        for (size_t i = 0; i < std::max(va.core.size(), vb.core.size()); i++) {
                long x = i < va.core.size() ? va.core[i] : 0, y = i < vb.core.size() ? vb.core[i] : 0;
                if (x != y)
                        return x < y ? -1 : 1;
        }
        /* A pre-release comes before its release. */
        if (va.pre.empty() || vb.pre.empty())
                return va.pre.empty() == vb.pre.empty() ? 0 : va.pre.empty() ? 1 : -1;
        for (size_t i = 0; i < std::min(va.pre.size(), vb.pre.size()); i++) {
                bool nx = is_number(va.pre[i]), ny = is_number(vb.pre[i]);
                int c;
                if (nx && ny) {
                        long x = atol(va.pre[i].c_str()), y = atol(vb.pre[i].c_str());
                        c = x < y ? -1 : x > y ? 1 : 0;
                } else if (nx != ny)
                        c = nx ? -1 : 1;
                else
                        c = va.pre[i].compare(vb.pre[i]);
                if (c)
                        return c < 0 ? -1 : 1;
        }
        return va.pre.size() < vb.pre.size() ? -1 : va.pre.size() > vb.pre.size() ? 1 : 0;
}

bool release_check_newer(const std::string &releases_json, const std::string &current, ReleaseInfo &out) {
        Version cur;
        Json list;
        if (!parse_version(current, cur) || !Json::parse(releases_json, list) || !list.is_array())
                return false;
        bool found = false;
        for (size_t i = 0; i < list.size(); i++) {
                const Json &r = list[i];
                const std::string &tag = r["tag_name"].as_string();
                const std::string &url = r["html_url"].as_string();
                Version v;
                /* MetaPC's releases are vX.Y.Z; the repository also has PCem's old tags (v17). */
                if (r["draft"].as_bool() || url.empty() || !parse_version(tag, v) || v.core.size() != 3)
                        continue;
                if ((r["prerelease"].as_bool() || !v.pre.empty()) && cur.pre.empty())
                        continue;
                bool known;
                if (version_compare(tag, found ? out.tag : current, &known) > 0 && known) {
                        out.tag = tag;
                        out.url = url;
                        found = true;
                }
        }
        return found;
}
