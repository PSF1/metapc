/*
  A small JSON value for the MCP server: enough to read JSON-RPC requests and
  write their answers. Numbers are doubles; strings are UTF-8.
*/
#include "mcp-json.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const Json json_null;

const Json &Json::operator[](size_t i) const {
        if (type != ARRAY || i >= items.size())
                return json_null;
        return items[i];
}

Json &Json::push(const Json &v) {
        if (type != ARRAY) {
                *this = array();
        }
        items.push_back(v);
        return items.back();
}

bool Json::has(const char *key) const {
        if (type != OBJECT)
                return false;
        for (const auto &m : members)
                if (m.first == key)
                        return true;
        return false;
}

const Json &Json::operator[](const char *key) const {
        if (type != OBJECT)
                return json_null;
        for (const auto &m : members)
                if (m.first == key)
                        return m.second;
        return json_null;
}

Json &Json::set(const char *key, const Json &v) {
        if (type != OBJECT)
                *this = object();
        for (auto &m : members)
                if (m.first == key) {
                        m.second = v;
                        return m.second;
                }
        members.push_back(std::make_pair(std::string(key), v));
        return members.back().second;
}

/* ---- Serialising ---- */

void json_escape_to(std::string &out, const std::string &s) {
        out += '"';
        for (unsigned char c : s) {
                switch (c) {
                case '"':
                        out += "\\\"";
                        break;
                case '\\':
                        out += "\\\\";
                        break;
                case '\n':
                        out += "\\n";
                        break;
                case '\r':
                        out += "\\r";
                        break;
                case '\t':
                        out += "\\t";
                        break;
                case '\b':
                        out += "\\b";
                        break;
                case '\f':
                        out += "\\f";
                        break;
                default:
                        if (c < 0x20) {
                                char buf[8];
                                snprintf(buf, sizeof(buf), "\\u%04x", c);
                                out += buf;
                        } else
                                out += (char)c;
                }
        }
        out += '"';
}

void Json::dump_to(std::string &out) const {
        switch (type) {
        case NUL:
                out += "null";
                break;
        case BOOL:
                out += b ? "true" : "false";
                break;
        case NUMBER: {
                char buf[32];
                if (!isfinite(num))
                        out += "null";
                else if (num == floor(num) && fabs(num) < 9007199254740992.0) {
                        snprintf(buf, sizeof(buf), "%lld", (long long)num);
                        out += buf;
                } else {
                        snprintf(buf, sizeof(buf), "%.17g", num);
                        out += buf;
                }
                break;
        }
        case STRING:
                json_escape_to(out, str);
                break;
        case ARRAY:
                out += '[';
                for (size_t i = 0; i < items.size(); i++) {
                        if (i)
                                out += ',';
                        items[i].dump_to(out);
                }
                out += ']';
                break;
        case OBJECT:
                out += '{';
                for (size_t i = 0; i < members.size(); i++) {
                        if (i)
                                out += ',';
                        json_escape_to(out, members[i].first);
                        out += ':';
                        members[i].second.dump_to(out);
                }
                out += '}';
                break;
        }
}

std::string Json::dump() const {
        std::string out;
        dump_to(out);
        return out;
}

/* ---- Parsing ---- */

namespace {
struct Parser {
        const char *p, *end;
        std::string error;
        int depth = 0;

        void skip_ws() {
                while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
                        p++;
        }

        bool fail(const char *msg) {
                if (error.empty())
                        error = msg;
                return false;
        }

        static void put_utf8(std::string &out, uint32_t cp) {
                if (cp < 0x80)
                        out += (char)cp;
                else if (cp < 0x800) {
                        out += (char)(0xc0 | (cp >> 6));
                        out += (char)(0x80 | (cp & 0x3f));
                } else if (cp < 0x10000) {
                        out += (char)(0xe0 | (cp >> 12));
                        out += (char)(0x80 | ((cp >> 6) & 0x3f));
                        out += (char)(0x80 | (cp & 0x3f));
                } else {
                        out += (char)(0xf0 | (cp >> 18));
                        out += (char)(0x80 | ((cp >> 12) & 0x3f));
                        out += (char)(0x80 | ((cp >> 6) & 0x3f));
                        out += (char)(0x80 | (cp & 0x3f));
                }
        }

        bool hex4(uint32_t &v) {
                if (end - p < 4)
                        return fail("truncated \\u escape");
                v = 0;
                for (int i = 0; i < 4; i++) {
                        char c = *p++;
                        v <<= 4;
                        if (c >= '0' && c <= '9')
                                v |= c - '0';
                        else if (c >= 'a' && c <= 'f')
                                v |= c - 'a' + 10;
                        else if (c >= 'A' && c <= 'F')
                                v |= c - 'A' + 10;
                        else
                                return fail("bad \\u escape");
                }
                return true;
        }

        bool parse_string(std::string &out) {
                p++; /* the opening quote */
                while (p < end && *p != '"') {
                        unsigned char c = *p++;
                        if (c != '\\') {
                                out += (char)c;
                                continue;
                        }
                        if (p >= end)
                                return fail("truncated escape");
                        c = *p++;
                        switch (c) {
                        case '"':
                        case '\\':
                        case '/':
                                out += (char)c;
                                break;
                        case 'n':
                                out += '\n';
                                break;
                        case 'r':
                                out += '\r';
                                break;
                        case 't':
                                out += '\t';
                                break;
                        case 'b':
                                out += '\b';
                                break;
                        case 'f':
                                out += '\f';
                                break;
                        case 'u': {
                                uint32_t cp;
                                if (!hex4(cp))
                                        return false;
                                if (cp >= 0xd800 && cp < 0xdc00 && end - p >= 6 && p[0] == '\\' && p[1] == 'u') {
                                        uint32_t lo;
                                        p += 2;
                                        if (!hex4(lo))
                                                return false;
                                        if (lo >= 0xdc00 && lo < 0xe000)
                                                cp = 0x10000 + ((cp - 0xd800) << 10) + (lo - 0xdc00);
                                }
                                put_utf8(out, cp);
                                break;
                        }
                        default:
                                return fail("bad escape");
                        }
                }
                if (p >= end)
                        return fail("unterminated string");
                p++;
                return true;
        }

        bool parse_value(Json &out) {
                skip_ws();
                if (p >= end)
                        return fail("unexpected end");
                if (++depth > 64)
                        return fail("nested too deeply");
                bool ok = parse_inner(out);
                depth--;
                return ok;
        }

        bool literal(const char *word) {
                size_t n = strlen(word);
                if ((size_t)(end - p) < n || memcmp(p, word, n))
                        return fail("bad literal");
                p += n;
                return true;
        }

        bool parse_inner(Json &out) {
                char c = *p;
                if (c == '{') {
                        p++;
                        out = Json::object();
                        skip_ws();
                        if (p < end && *p == '}') {
                                p++;
                                return true;
                        }
                        while (true) {
                                skip_ws();
                                if (p >= end || *p != '"')
                                        return fail("expected a key");
                                std::string key;
                                if (!parse_string(key))
                                        return false;
                                skip_ws();
                                if (p >= end || *p != ':')
                                        return fail("expected ':'");
                                p++;
                                Json v;
                                if (!parse_value(v))
                                        return false;
                                out.set(key.c_str(), v);
                                skip_ws();
                                if (p < end && *p == ',') {
                                        p++;
                                        continue;
                                }
                                if (p < end && *p == '}') {
                                        p++;
                                        return true;
                                }
                                return fail("expected ',' or '}'");
                        }
                }
                if (c == '[') {
                        p++;
                        out = Json::array();
                        skip_ws();
                        if (p < end && *p == ']') {
                                p++;
                                return true;
                        }
                        while (true) {
                                Json v;
                                if (!parse_value(v))
                                        return false;
                                out.push(v);
                                skip_ws();
                                if (p < end && *p == ',') {
                                        p++;
                                        continue;
                                }
                                if (p < end && *p == ']') {
                                        p++;
                                        return true;
                                }
                                return fail("expected ',' or ']'");
                        }
                }
                if (c == '"') {
                        std::string s;
                        if (!parse_string(s))
                                return false;
                        out = Json(s);
                        return true;
                }
                if (c == 't') {
                        out = Json(true);
                        return literal("true");
                }
                if (c == 'f') {
                        out = Json(false);
                        return literal("false");
                }
                if (c == 'n') {
                        out = Json();
                        return literal("null");
                }
                if (c == '-' || (c >= '0' && c <= '9')) {
                        std::string num;
                        while (p < end && (strchr("+-.eE", *p) || (*p >= '0' && *p <= '9')))
                                num += *p++;
                        char *stop;
                        double v = strtod(num.c_str(), &stop);
                        if (*stop)
                                return fail("bad number");
                        out = Json(v);
                        return true;
                }
                return fail("unexpected character");
        }
};
} // namespace

bool Json::parse(const std::string &text, Json &out, std::string *error) {
        Parser ps;
        ps.p = text.data();
        ps.end = text.data() + text.size();
        if (!ps.parse_value(out)) {
                if (error)
                        *error = ps.error;
                return false;
        }
        ps.skip_ws();
        if (ps.p != ps.end) {
                if (error)
                        *error = "trailing characters";
                return false;
        }
        return true;
}
