/*
  MCP server: the tools of a machine. Each takes its JSON arguments and
  returns an MCP tool result; what it does to the machine is in mcp-emu.c.
*/
#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <regex>
#include <string>
#include <thread>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif
#include <vector>

#include "mcp-server.h"
#include "mcp-ui.h"

extern "C" {
#include "mcp-emu.h"
#include "tape_deck.h"
#include "cdrom-recorder.h"
}

#define CALL_TIMEOUT_MS 10000

static const char *not_running = "The emulation is not running (the machine is starting, or it has stopped).";

static std::string strf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static std::string strf(const char *fmt, ...) {
        char buf[1024];
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(buf, sizeof(buf), fmt, ap);
        va_end(ap);
        return buf;
}

/* Runs fn on the emulation thread; "" when done, or why not. */
static std::string emu_call(mcp_emu_fn fn, void *data) {
        int r = mcp_emu_call(fn, data, CALL_TIMEOUT_MS);
        if (r == -1)
                return not_running;
        if (r == -2)
                return "The emulation thread did not answer in time.";
        return "";
}

/* ---- Numbers and bytes ---- */

/* An address: a number, "0x1234", "1234h", or "segment:offset" in hex (F000:FFF0). */
static bool parse_address(const Json &v, uint32_t &out) {
        if (v.is_number()) {
                out = (uint32_t)v.as_int();
                return true;
        }
        if (!v.is_string())
                return false;
        std::string s = v.as_string();
        size_t colon = s.find(':');
        char *end;
        if (colon != std::string::npos) {
                unsigned long seg = strtoul(s.substr(0, colon).c_str(), &end, 16);
                if (*end)
                        return false;
                unsigned long off = strtoul(s.substr(colon + 1).c_str(), &end, 16);
                if (*end)
                        return false;
                out = (uint32_t)((seg << 4) + off);
                return true;
        }
        if (!s.empty() && (s.back() == 'h' || s.back() == 'H')) {
                out = (uint32_t)strtoul(s.substr(0, s.size() - 1).c_str(), &end, 16);
                return !*end;
        }
        out = (uint32_t)strtoul(s.c_str(), &end, 0);
        return !*end && !s.empty();
}

/* Bytes as hex ("90 90 cc", "9090CC"), or an array of numbers. */
static bool parse_bytes(const Json &v, std::vector<uint8_t> &out) {
        out.clear();
        if (v.is_array()) {
                for (size_t i = 0; i < v.size(); i++) {
                        if (!v[i].is_number())
                                return false;
                        out.push_back((uint8_t)v[i].as_int());
                }
                return true;
        }
        if (!v.is_string())
                return false;
        std::string hex;
        for (char c : v.as_string()) {
                if (isxdigit((unsigned char)c))
                        hex += c;
                else if (c != ' ' && c != ',' && c != '\n' && c != '\t')
                        return false;
        }
        if (hex.size() % 2)
                return false;
        for (size_t i = 0; i < hex.size(); i += 2)
                out.push_back((uint8_t)strtoul(hex.substr(i, 2).c_str(), NULL, 16));
        return true;
}

static std::string hex_dump(uint32_t addr, const uint8_t *data, size_t len) {
        std::string out;
        for (size_t i = 0; i < len; i += 16) {
                out += strf("%08X ", (unsigned)(addr + i));
                for (size_t j = 0; j < 16; j++)
                        out += i + j < len ? strf(" %02X", data[i + j]) : "   ";
                out += "  ";
                for (size_t j = 0; j < 16 && i + j < len; j++)
                        out += (data[i + j] >= 0x20 && data[i + j] < 0x7f) ? (char)data[i + j] : '.';
                out += "\n";
        }
        return out;
}

static const char base64_chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static std::string base64(const unsigned char *data, size_t len) {
        std::string out;
        out.reserve((len + 2) / 3 * 4);
        for (size_t i = 0; i < len; i += 3) {
                uint32_t v = data[i] << 16;
                if (i + 1 < len)
                        v |= data[i + 1] << 8;
                if (i + 2 < len)
                        v |= data[i + 2];
                out += base64_chars[(v >> 18) & 63];
                out += base64_chars[(v >> 12) & 63];
                out += i + 1 < len ? base64_chars[(v >> 6) & 63] : '=';
                out += i + 2 < len ? base64_chars[v & 63] : '=';
        }
        return out;
}

/* ---- Text screen ---- */

/* Code page 437 to Unicode: the glyphs a PC shows for every byte. */
static const uint16_t cp437[256] = {
        0x0020, 0x263a, 0x263b, 0x2665, 0x2666, 0x2663, 0x2660, 0x2022, 0x25d8, 0x25cb, 0x25d9, 0x2642, 0x2640, 0x266a, 0x266b, 0x263c,
        0x25ba, 0x25c4, 0x2195, 0x203c, 0x00b6, 0x00a7, 0x25ac, 0x21a8, 0x2191, 0x2193, 0x2192, 0x2190, 0x221f, 0x2194, 0x25b2, 0x25bc,
        0x0020, 0x0021, 0x0022, 0x0023, 0x0024, 0x0025, 0x0026, 0x0027, 0x0028, 0x0029, 0x002a, 0x002b, 0x002c, 0x002d, 0x002e, 0x002f,
        0x0030, 0x0031, 0x0032, 0x0033, 0x0034, 0x0035, 0x0036, 0x0037, 0x0038, 0x0039, 0x003a, 0x003b, 0x003c, 0x003d, 0x003e, 0x003f,
        0x0040, 0x0041, 0x0042, 0x0043, 0x0044, 0x0045, 0x0046, 0x0047, 0x0048, 0x0049, 0x004a, 0x004b, 0x004c, 0x004d, 0x004e, 0x004f,
        0x0050, 0x0051, 0x0052, 0x0053, 0x0054, 0x0055, 0x0056, 0x0057, 0x0058, 0x0059, 0x005a, 0x005b, 0x005c, 0x005d, 0x005e, 0x005f,
        0x0060, 0x0061, 0x0062, 0x0063, 0x0064, 0x0065, 0x0066, 0x0067, 0x0068, 0x0069, 0x006a, 0x006b, 0x006c, 0x006d, 0x006e, 0x006f,
        0x0070, 0x0071, 0x0072, 0x0073, 0x0074, 0x0075, 0x0076, 0x0077, 0x0078, 0x0079, 0x007a, 0x007b, 0x007c, 0x007d, 0x007e, 0x2302,
        0x00c7, 0x00fc, 0x00e9, 0x00e2, 0x00e4, 0x00e0, 0x00e5, 0x00e7, 0x00ea, 0x00eb, 0x00e8, 0x00ef, 0x00ee, 0x00ec, 0x00c4, 0x00c5,
        0x00c9, 0x00e6, 0x00c6, 0x00f4, 0x00f6, 0x00f2, 0x00fb, 0x00f9, 0x00ff, 0x00d6, 0x00dc, 0x00a2, 0x00a3, 0x00a5, 0x20a7, 0x0192,
        0x00e1, 0x00ed, 0x00f3, 0x00fa, 0x00f1, 0x00d1, 0x00aa, 0x00ba, 0x00bf, 0x2310, 0x00ac, 0x00bd, 0x00bc, 0x00a1, 0x00ab, 0x00bb,
        0x2591, 0x2592, 0x2593, 0x2502, 0x2524, 0x2561, 0x2562, 0x2556, 0x2555, 0x2563, 0x2551, 0x2557, 0x255d, 0x255c, 0x255b, 0x2510,
        0x2514, 0x2534, 0x252c, 0x251c, 0x2500, 0x253c, 0x255e, 0x255f, 0x255a, 0x2554, 0x2569, 0x2566, 0x2560, 0x2550, 0x256c, 0x2567,
        0x2568, 0x2564, 0x2565, 0x2559, 0x2558, 0x2552, 0x2553, 0x256b, 0x256a, 0x2518, 0x250c, 0x2588, 0x2584, 0x258c, 0x2590, 0x2580,
        0x03b1, 0x00df, 0x0393, 0x03c0, 0x03a3, 0x03c3, 0x00b5, 0x03c4, 0x03a6, 0x0398, 0x03a9, 0x03b4, 0x221e, 0x03c6, 0x03b5, 0x2229,
        0x2261, 0x00b1, 0x2265, 0x2264, 0x2320, 0x2321, 0x00f7, 0x2248, 0x00b0, 0x2219, 0x00b7, 0x221a, 0x207f, 0x00b2, 0x25a0, 0x0020};

static void put_utf8(std::string &out, uint32_t cp) {
        if (cp < 0x80)
                out += (char)cp;
        else if (cp < 0x800) {
                out += (char)(0xc0 | (cp >> 6));
                out += (char)(0x80 | (cp & 0x3f));
        } else {
                out += (char)(0xe0 | (cp >> 12));
                out += (char)(0x80 | ((cp >> 6) & 0x3f));
                out += (char)(0x80 | (cp & 0x3f));
        }
}

static std::string screen_line(const mcp_text_screen_t &s, int y) {
        int last = s.cols - 1;
        while (last >= 0 && (s.chars[y][last] == 0 || s.chars[y][last] == ' ' || s.chars[y][last] == 0xff))
                last--;
        std::string out;
        for (int x = 0; x <= last; x++)
                put_utf8(out, cp437[s.chars[y][x]]);
        return out;
}

static std::string screen_text(const mcp_text_screen_t &s) {
        std::string out;
        for (int y = 0; y < s.rows; y++)
                out += screen_line(s, y) + "\n";
        return out;
}

static std::string screen_header(const mcp_text_screen_t &s) {
        return strf("Video mode %02Xh, %dx%d text, cursor at row %d column %d (0-based).", s.mode, s.cols, s.rows, s.cursor_y,
                    s.cursor_x);
}

static std::string graphics_hint(const mcp_text_screen_t &s) {
        return strf("The screen is in graphics mode %02Xh (BIOS video mode): there is no text to read. Use screenshot.", s.mode);
}

static Json tool_read_text_screen(const Json &args) {
        mcp_text_screen_t s;
        std::string err = emu_call(mcp_emu_read_text, &s);
        if (!err.empty())
                return mcp_error_result(err);
        if (!s.text && !args["force"].as_bool())
                return mcp_error_result(graphics_hint(s));
        std::string out = screen_header(s) + "\n" + screen_text(s);
        if (args["attributes"].as_bool()) {
                out += "\nAttributes (hex, one row per screen row):\n";
                for (int y = 0; y < s.rows; y++) {
                        for (int x = 0; x < s.cols; x++)
                                out += strf("%02X", s.attrs[y][x]);
                        out += "\n";
                }
        }
        return mcp_text_result(out);
}

static Json tool_wait_for_text(const Json &args) {
        const std::string &text = args["text"].as_string();
        if (text.empty())
                return mcp_error_result("text is required.");
        bool use_regex = args["regex"].as_bool();
        bool ignore_case = args["ignore_case"].as_bool();
        int64_t timeout_ms = args["timeout_ms"].as_int(30000);
        int64_t real_timeout_ms = args["real_timeout_ms"].as_int(120000);
        std::regex re;
        if (use_regex || ignore_case) {
                try {
                        auto flags = std::regex::ECMAScript;
                        if (ignore_case)
                                flags |= std::regex::icase;
                        re = std::regex(use_regex ? text : std::regex_replace(text, std::regex(R"([.^$|()\[\]{}*+?\\])"), R"(\$&)"),
                                        flags);
                } catch (const std::regex_error &e) {
                        return mcp_error_result(std::string("Bad regex: ") + e.what());
                }
        }
        uint64_t start_ticks = mcp_emu_ticks();
        uint32_t start_real = mcp_now_ms();
        mcp_text_screen_t s;
        while (true) {
                std::string err = emu_call(mcp_emu_read_text, &s);
                if (!err.empty())
                        return mcp_error_result(err);
                if (s.text) {
                        for (int y = 0; y < s.rows; y++) {
                                std::string line = screen_line(s, y);
                                bool found = (use_regex || ignore_case) ? std::regex_search(line, re) : line.find(text) != std::string::npos;
                                if (found) {
                                        uint64_t waited = (mcp_emu_ticks() - start_ticks) * 10;
                                        return mcp_text_result(strf("Found on row %d after %llu ms of emulated time.\n", y,
                                                                    (unsigned long long)waited) +
                                                               screen_header(s) + "\n" + screen_text(s));
                                }
                        }
                }
                uint64_t waited = (mcp_emu_ticks() - start_ticks) * 10;
                std::string why;
                if ((int64_t)waited >= timeout_ms)
                        why = strf("Not found after %llu ms of emulated time.", (unsigned long long)waited);
                else if ((int64_t)(mcp_now_ms() - start_real) >= real_timeout_ms)
                        why = strf("Not found after %lld ms of real time (%llu ms of emulated time).", (long long)real_timeout_ms,
                                   (unsigned long long)waited);
                else if (mcp_emu_paused())
                        why = "The machine is paused: emulated time does not pass. Call resume first.";
                if (!why.empty())
                        return mcp_error_result(why + "\n" + (s.text ? screen_header(s) + "\n" + screen_text(s) : graphics_hint(s)));
                mcp_sleep_ms(20);
        }
}

/* ---- Screenshot ---- */

static Json tool_screenshot(const Json &args) {
        uint32_t *pixels;
        int w, h;
        if (!mcp_capture_frame(&pixels, &w, &h))
                return mcp_error_result("There is no frame yet: the video card has not drawn anything.");
        Json r = mcp_png_result(pixels, w, h, args["save_path"].as_string());
        free(pixels);
        return r;
}

Json mcp_png_result(const uint32_t *pixels, int w, int h, const std::string &path) {
        size_t size = 0;
        unsigned char *png = mcp_png_encode(pixels, w, h, &size);
        if (!png)
                return mcp_error_result("Could not encode the PNG.");
        std::string note = strf("%dx%d", w, h);
        if (!path.empty()) {
                FILE *f = fopen(path.c_str(), "wb");
                if (f && fwrite(png, 1, size, f) == size)
                        note += ", saved to " + path;
                else
                        note += ", could not be saved to " + path;
                if (f)
                        fclose(f);
        }
        Json r = Json::object(), content = Json::array(), image = Json::object(), text = Json::object();
        image.set("type", "image");
        image.set("data", base64(png, size));
        image.set("mimeType", "image/png");
        free(png);
        text.set("type", "text");
        text.set("text", note);
        content.push(image);
        content.push(text);
        r.set("content", content);
        return r;
}

/* ---- Keyboard ---- */

/* pcem_key[] codes: scancode set 1, with 0x80 added for the E0-prefixed keys. */
struct KeyName {
        const char *name;
        uint16_t code;
};

static const KeyName key_names[] = {
        {"esc", 0x01},       {"escape", 0x01},     {"backspace", 0x0e},  {"bksp", 0x0e},       {"tab", 0x0f},
        {"enter", 0x1c},     {"return", 0x1c},     {"ctrl", 0x1d},       {"lctrl", 0x1d},      {"control", 0x1d},
        {"shift", 0x2a},     {"lshift", 0x2a},     {"rshift", 0x36},     {"alt", 0x38},        {"lalt", 0x38},
        {"space", 0x39},     {"capslock", 0x3a},   {"caps", 0x3a},       {"f1", 0x3b},         {"f2", 0x3c},
        {"f3", 0x3d},        {"f4", 0x3e},         {"f5", 0x3f},         {"f6", 0x40},         {"f7", 0x41},
        {"f8", 0x42},        {"f9", 0x43},         {"f10", 0x44},        {"numlock", 0x45},    {"scrolllock", 0x46},
        {"kp7", 0x47},       {"kp8", 0x48},        {"kp9", 0x49},        {"kpminus", 0x4a},    {"kp4", 0x4b},
        {"kp5", 0x4c},       {"kp6", 0x4d},        {"kpplus", 0x4e},     {"kp1", 0x4f},        {"kp2", 0x50},
        {"kp3", 0x51},       {"kp0", 0x52},        {"kpdot", 0x53},      {"kpmultiply", 0x37}, {"kpstar", 0x37},
        {"f11", 0x57},       {"f12", 0x58},        {"kpenter", 0x9c},    {"rctrl", 0x9d},      {"kpdivide", 0xb5},
        {"kpslash", 0xb5},   {"printscreen", 0xb7}, {"prtsc", 0xb7},     {"ralt", 0xb8},       {"altgr", 0xb8},
        {"home", 0xc7},      {"up", 0xc8},         {"pgup", 0xc9},       {"pageup", 0xc9},     {"left", 0xcb},
        {"right", 0xcd},     {"end", 0xcf},        {"down", 0xd0},       {"pgdn", 0xd1},       {"pagedown", 0xd1},
        {"insert", 0xd2},    {"ins", 0xd2},        {"delete", 0xd3},     {"del", 0xd3},        {"win", 0xdb},
        {"lwin", 0xdb},      {"rwin", 0xdc},       {"menu", 0xdd},       {"plus", 0x0d},       {"minus", 0x0c},
};

/* A US keyboard: the key for each printable character, and whether it needs Shift. */
static bool char_key(char c, uint16_t &code, bool &shift) {
        static const char *rows[] = {"1234567890-=", "qwertyuiop[]", "asdfghjkl;'`", "\\zxcvbnm,./"};
        static const char *shifted[] = {"!@#$%^&*()_+", "QWERTYUIOP{}", "ASDFGHJKL:\"~", "|ZXCVBNM<>?"};
        static const uint16_t starts[] = {0x02, 0x10, 0x1e, 0x2b};
        if (c == ' ') {
                code = 0x39;
                shift = false;
                return true;
        }
        if (c == '\n' || c == '\r') {
                code = 0x1c;
                shift = false;
                return true;
        }
        if (c == '\t') {
                code = 0x0f;
                shift = false;
                return true;
        }
        if (c == '\b') {
                code = 0x0e;
                shift = false;
                return true;
        }
        for (int r = 0; r < 4; r++) {
                const char *p = strchr(rows[r], c);
                if (p && c) {
                        code = starts[r] + (p - rows[r]);
                        shift = false;
                        return true;
                }
                p = strchr(shifted[r], c);
                if (p && c) {
                        code = starts[r] + (p - shifted[r]);
                        shift = true;
                        return true;
                }
        }
        return false;
}

static bool key_by_name(std::string name, uint16_t &code) {
        if (name.size() == 1) {
                bool shift;
                char c = tolower((unsigned char)name[0]);
                return char_key(c, code, shift) && !shift;
        }
        for (auto &c : name)
                c = tolower((unsigned char)c);
        for (const KeyName &k : key_names)
                if (name == k.name) {
                        code = k.code;
                        return true;
                }
        if (name.size() > 2 && name[0] == '0' && name[1] == 'x') {
                code = (uint16_t)strtoul(name.c_str(), NULL, 16);
                return code > 0 && code < 272;
        }
        return false;
}

static void press(std::vector<mcp_key_event_t> &ev, const std::vector<uint16_t> &mods, uint16_t key, int hold, int gap) {
        for (uint16_t m : mods)
                ev.push_back({m, 1, 1});
        ev.push_back({key, 1, (uint16_t)hold});
        ev.push_back({key, 0, (uint16_t)(mods.empty() ? gap : 1)});
        for (size_t i = mods.size(); i-- > 0;)
                ev.push_back({mods[i], 0, (uint16_t)(i == 0 ? gap : 1)});
}

/* Waits until the queued keyboard and mouse input has gone to the machine, unless wait is false. */
static Json wait_input(const Json &args, const std::string &what) {
        if (!args["wait"].as_bool(true))
                return mcp_text_result(what + " queued.");
        uint32_t start = mcp_now_ms();
        while (mcp_keys_pending()) {
                if (mcp_emu_paused())
                        return mcp_text_result(what + " queued; the machine is paused, it goes in when it resumes.");
                if (mcp_now_ms() - start > 60000)
                        return mcp_text_result(what + " queued; still going in after 60 s.");
                mcp_sleep_ms(5);
        }
        return mcp_text_result(what + " done.");
}

static Json tool_send_keys(const Json &args) {
        int hold = (int)(args["hold_ms"].as_int(50) / 10);
        int gap = (int)(args["delay_ms"].as_int(50) / 10);
        if (hold < 1)
                hold = 1;
        if (gap < 1)
                gap = 1;
        std::vector<mcp_key_event_t> ev;
        int count = 0;

        const Json &keys = args["keys"];
        for (size_t i = 0; i < keys.size(); i++) {
                std::string combo = keys[i].as_string();
                std::vector<std::string> parts;
                size_t start = 0;
                /* "Ctrl+Alt+Del"; a "+" on its own ("Shift++") is the key itself. */
                for (size_t p = 0; p <= combo.size(); p++) {
                        if (p == combo.size() || (combo[p] == '+' && p > start)) {
                                parts.push_back(combo.substr(start, p - start));
                                start = p + 1;
                        }
                }
                if (parts.empty())
                        return mcp_error_result("Empty key in keys.");
                std::vector<uint16_t> codes;
                for (const std::string &part : parts) {
                        uint16_t code;
                        if (!key_by_name(part, code))
                                return mcp_error_result("Unknown key \"" + part + "\" in \"" + combo +
                                                        "\". Use names such as Enter, Esc, F1, Up, Ctrl, Alt, Shift, Del, "
                                                        "Tab, Space, a letter or digit, or 0x.. for a raw key code.");
                        codes.push_back(code);
                }
                uint16_t key = codes.back();
                codes.pop_back();
                press(ev, codes, key, hold, gap);
                count++;
        }

        const std::string &text = args["text"].as_string();
        for (char c : text) {
                uint16_t code;
                bool shift;
                if (!char_key(c, code, shift))
                        return mcp_error_result(strf("Cannot type the character 0x%02X: only printable ASCII, \\n, \\t and \\b.",
                                                     (unsigned char)c));
                std::vector<uint16_t> mods;
                if (shift)
                        mods.push_back(0x2a);
                press(ev, mods, code, hold, gap);
                count++;
        }
        if (ev.empty())
                return mcp_error_result("Give keys or text.");
        if (!mcp_emu_alive())
                return mcp_error_result(not_running);
        if (mcp_keys_queue(ev.data(), (int)ev.size()))
                return mcp_error_result("Too many keys queued at once: send fewer.");

        return wait_input(args, strf("%d key(s)", count));
}

/* ---- Mouse ---- */

static int button_arg(const Json &args) {
        std::string b = args["button"].as_string();
        if (b.empty() || b == "left")
                return 1;
        if (b == "right")
                return 2;
        if (b == "middle")
                return 4;
        return 0;
}

/* Relative moves, in steps small enough that the guest's mouse driver does not speed them up: Windows 95
   moved the pointer one pixel per mickey in steps of 2, two in steps of 3 or more. The mouse is polled
   every other slice, so each step is held two. */
static void mouse_moves(std::vector<mcp_key_event_t> &ev, int dx, int dy, int step, int buttons) {
        if (step < 1)
                step = 1;
        while (dx || dy) {
                int sx = dx > step ? step : dx < -step ? -step : dx;
                int sy = dy > step ? step : dy < -step ? -step : dy;
                mcp_key_event_t e = {0, 0, 2, 1, (int16_t)sx, (int16_t)sy, 0, (uint8_t)buttons};
                ev.push_back(e);
                dx -= sx;
                dy -= sy;
        }
}

static void mouse_buttons_event(std::vector<mcp_key_event_t> &ev, int buttons, int ticks) {
        mcp_key_event_t e = {0, 0, (uint16_t)ticks, 1, 0, 0, 0, (uint8_t)buttons};
        ev.push_back(e);
}

static Json queue_mouse(const Json &args, std::vector<mcp_key_event_t> &ev, const std::string &what) {
        if (!mcp_emu_alive())
                return mcp_error_result(not_running);
        if (ev.empty())
                return mcp_text_result("Nothing to do.");
        if (mcp_keys_queue(ev.data(), (int)ev.size()))
                return mcp_error_result("Too much input queued at once: send less.");
        return wait_input(args, what);
}

static Json tool_mouse_move(const Json &args) {
        int dx = (int)args["dx"].as_int(0), dy = (int)args["dy"].as_int(0);
        std::vector<mcp_key_event_t> ev;
        mouse_moves(ev, dx, dy, (int)args["step"].as_int(2), mcp_mouse_buttons_now());
        return queue_mouse(args, ev, strf("Mouse move by %d,%d", dx, dy));
}

static Json tool_mouse_click(const Json &args) {
        int b = button_arg(args);
        if (!b)
                return mcp_error_result("button must be left, right or middle.");
        int held = mcp_mouse_buttons_now();
        int hold = (int)(args["hold_ms"].as_int(80) / 10);
        if (hold < 2)
                hold = 2;
        std::vector<mcp_key_event_t> ev;
        mouse_moves(ev, (int)args["dx"].as_int(0), (int)args["dy"].as_int(0), (int)args["step"].as_int(2), held);
        int clicks = args["double"].as_bool() ? 2 : 1;
        for (int i = 0; i < clicks; i++) {
                mouse_buttons_event(ev, held | b, hold);
                mouse_buttons_event(ev, held & ~b, i + 1 < clicks ? 8 : hold);
        }
        return queue_mouse(args, ev, clicks == 2 ? "Double click" : "Click");
}

static Json tool_mouse_button(const Json &args) {
        int b = button_arg(args);
        if (!b)
                return mcp_error_result("button must be left, right or middle.");
        int held = mcp_mouse_buttons_now();
        std::vector<mcp_key_event_t> ev;
        mouse_buttons_event(ev, args["down"].as_bool() ? held | b : held & ~b, 4);
        return queue_mouse(args, ev, args["down"].as_bool() ? "Button down" : "Button up");
}

static Json tool_mouse_scroll(const Json &args) {
        int amount = (int)args["amount"].as_int(0);
        if (!amount)
                return mcp_error_result("amount is required: positive scrolls down, negative up.");
        int held = mcp_mouse_buttons_now();
        std::vector<mcp_key_event_t> ev;
        int dir = amount > 0 ? 1 : -1;
        for (int i = 0; i != amount; i += dir) {
                mcp_key_event_t e = {0, 0, 4, 1, 0, 0, (int16_t)dir, (uint8_t)held};
                ev.push_back(e);
        }
        return queue_mouse(args, ev, strf("Scroll by %d", amount));
}

/* ---- Media ---- */

static int drive_arg(const Json &args) {
        std::string d = args["drive"].as_string();
        if (d.empty())
                return 0;
        char c = toupper((unsigned char)d[0]);
        return c == 'A' ? 0 : c == 'B' ? 1 : -1;
}

static bool file_exists(const std::string &path) {
        FILE *f = fopen(path.c_str(), "rb");
        if (f)
                fclose(f);
        return f != NULL;
}

static Json media_op(int kind, int drive, int eject, const std::string &path) {
        if (!eject && !file_exists(path))
                return mcp_error_result("Cannot open " + path);
        mcp_media_op_t op = {kind, drive, eject, path.c_str(), 0};
        std::string err = emu_call(mcp_emu_media_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        std::string what = kind == 0 ? strf("drive %c:", 'A' + drive)
                                     : std::string(kind == 1 ? "the CD-ROM drive" : "the cassette recorder");
        if (eject)
                return mcp_text_result("Ejected " + what + ".");
        if (!op.result)
                return mcp_error_result("Could not load " + path + " into " + what + ".");
        return mcp_text_result("Inserted " + path + " into " + what + ".");
}

static Json tool_insert_floppy(const Json &args) {
        int d = drive_arg(args);
        if (d < 0)
                return mcp_error_result("drive must be A or B.");
        if (args["path"].as_string().empty())
                return mcp_error_result("path is required.");
        return media_op(0, d, 0, args["path"].as_string());
}

static Json tool_eject_floppy(const Json &args) {
        int d = drive_arg(args);
        if (d < 0)
                return mcp_error_result("drive must be A or B.");
        return media_op(0, d, 1, "");
}

static Json tool_insert_cdrom(const Json &args) {
        std::string path = args["path"].as_string();
        std::string blank = args["blank"].as_string();
        int64_t minutes = args["minutes"].as_int(80);
        if (path.empty())
                return mcp_error_result("path is required.");
        int blank_media = recorder_media_from_name(blank.c_str());
        if (!blank.empty() && !blank_media)
                return mcp_error_result("blank must be cd-r, cd-rw, dvd-r, dvd-rw, dvd+r or dvd+rw.");
        if (minutes < RECORDER_MIN_MINUTES || minutes > RECORDER_MAX_MINUTES)
                return mcp_error_result("minutes must be 1-99.");
        if (blank.empty() && !file_exists(path))
                return mcp_error_result("Cannot open " + path);
        mcp_media_op_t op = {1, 0, 0, path.c_str(), 0};
        op.cd_blank = blank_media;
        op.cd_minutes = (int)minutes;
        op.cd_rewritable = args["rewritable"].as_bool();
        std::string err = emu_call(mcp_emu_media_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        if (!op.result)
                return mcp_error_result("Could not load " + path + " into the CD-ROM drive.");
        if (op.cd_blank && CD_MEDIA_IS_DVD(op.cd_blank))
                return mcp_text_result(strf("Inserted a blank %s of 4.7 GB (%u sectors, %s) into the CD-ROM drive.",
                                            blank_media == CD_MEDIA_DVDR      ? "DVD-R"
                                            : blank_media == CD_MEDIA_DVDRW   ? "DVD-RW"
                                            : blank_media == CD_MEDIA_DVDPR   ? "DVD+R"
                                                                              : "unformatted DVD+RW",
                                            recorder_capacity(blank_media, 0), path.c_str()));
        if (op.cd_blank)
                return mcp_text_result(strf("Inserted a blank %s of %d minutes (%s) into the CD-ROM drive.",
                                            blank == "cd-rw" ? "CD-RW" : "CD-R", (int)minutes, path.c_str()));
        return mcp_text_result("Inserted " + path + (op.cd_rewritable ? " as a rewritable disc" : "") +
                               " into the CD-ROM drive.");
}

static Json tool_eject_cdrom(const Json &args) { return media_op(1, 0, 1, ""); }

static Json tool_insert_tape(const Json &args) {
        if (args["path"].as_string().empty())
                return mcp_error_result("path is required.");
        return media_op(2, 0, 0, args["path"].as_string());
}

static Json tool_eject_tape(const Json &args) { return media_op(2, 0, 1, ""); }

static std::string tape_status_text() {
        static const char *modes[] = {"stopped", "playing", "rewinding", "fast forwarding"};
        tape_status_t st;
        tape_deck_get_status(&st);
        if (!st.loaded)
                return "Tape: (empty)\n";
        std::string mode = modes[st.mode & 3];
        if (st.mode == TAPE_MODE_PLAY && st.paused)
                mode = "paused";
        auto clock = [](uint64_t ticks) {
                unsigned s = (unsigned)(ticks / TAPE_RATE);
                return strf("%u:%02u", s / 60, s % 60);
        };
        std::string out = strf("Tape: %s\n%s at %s of %s, counter %03d", st.path, mode.c_str(), clock(st.pos).c_str(),
                               clock(st.length).c_str(), st.counter);
        if (st.blocks)
                out += st.block ? strf(", block %d/%d %s", st.block, st.blocks, st.block_name)
                                : strf(", before block 1 of %d", st.blocks);
        return out + "\n";
}

static Json tool_tape(const Json &args) {
        std::string a = args["action"].as_string();
        if (a == "play")
                tape_deck_play();
        else if (a == "stop")
                tape_deck_stop();
        else if (a == "pause")
                tape_deck_pause();
        else if (a == "rewind")
                tape_deck_rewind();
        else if (a == "fast_forward")
                tape_deck_ffwd();
        else if (a == "reset_counter")
                tape_deck_reset_counter();
        else if (!a.empty() && a != "status")
                return mcp_error_result("Unknown action " + a + ".");
        return mcp_text_result(tape_status_text());
}

static Json tool_list_media(const Json &args) {
        mcp_media_info_t m;
        std::string err = emu_call(mcp_emu_media_info, &m);
        if (!err.empty())
                return mcp_error_result(err);
        std::string out;
        for (int d = 0; d < 2; d++)
                out += strf("%c: ", 'A' + d) + (m.floppy_empty[d] || !m.floppy[d][0] ? std::string("(empty)") : std::string(m.floppy[d])) +
                       "\n";
        if (m.cdrom_drive == 200)
                out += std::string("CD-ROM: ") + (m.cdrom_image[0] ? m.cdrom_image : "(empty image)") + "\n";
        else if (m.cdrom_drive == 0)
                out += "CD-ROM: (empty)\n";
        else
                out += strf("CD-ROM: host drive %d\n", m.cdrom_drive);
        out += tape_status_text();
        return mcp_text_result(out);
}

/* ---- Control ---- */

static std::string status_text() {
        mcp_status_t s;
        mcp_get_status(&s);
        std::string speed = s.speed == 0 ? std::string("unlimited") : strf("%dx", s.speed);
        return strf("Machine: %s\nModel: %s\nCPU: %s\nMemory: %d KB\n", s.machine, s.model, s.cpu, s.mem_kb) +
               strf("State: %s\nEmulated time: %llu ms\nSpeed: %s\nVideo mode: %02Xh\nProcess id: %lu\n",
                    !s.running ? "not running" : s.paused ? "paused" : "running", (unsigned long long)s.ticks * 10, speed.c_str(),
                    s.video_mode & 0xff, (unsigned long)
#ifdef _WIN32
                                                 _getpid()
#else
                                                 getpid()
#endif
                                     ) +
               strf("Game ports: %s\n", s.gameports) + (s.cpu_activity[0] ? strf("CPU activity: %s\n", s.cpu_activity) : std::string());
}

static Json tool_status(const Json &args) { return mcp_text_result(status_text()); }

static Json tool_pause(const Json &args) {
        if (!mcp_emu_alive())
                return mcp_error_result(not_running);
        mcp_emu_pause();
        return mcp_text_result(strf("Paused at %llu ms of emulated time.", (unsigned long long)mcp_emu_ticks() * 10));
}

static Json tool_resume(const Json &args) {
        if (!mcp_emu_alive())
                return mcp_error_result(not_running);
        mcp_emu_pause_at(-1);
        mcp_emu_resume();
        return mcp_text_result("Running.");
}

static Json tool_reset(const Json &args) {
        std::string kind = args["kind"].as_string();
        int k = kind.empty() || kind == "hard" ? 1 : kind == "soft" ? 0 : kind == "ctrl_alt_del" ? 2 : -1;
        if (k < 0)
                return mcp_error_result("kind must be hard, soft or ctrl_alt_del.");
        std::string err = emu_call(mcp_emu_reset, &k);
        if (!err.empty())
                return mcp_error_result(err);
        return mcp_text_result(k == 1 ? "Hard reset (power cycle) done." : k == 0 ? "Soft reset done." : "Ctrl+Alt+Del sent.");
}

static Json tool_stop(const Json &args) {
        if (!mcp_emu_alive())
                return mcp_error_result(not_running);
        /* Answer first: the process ends once the machine has stopped. */
        std::thread([] {
                mcp_sleep_ms(300);
                mcp_emu_request_stop();
        }).detach();
        return mcp_text_result("Stopping: the CMOS and the configuration are saved and the disk images closed; then the "
                               "process exits.");
}

static Json tool_run_for(const Json &args) {
        int64_t ms = args["ms"].as_int(0);
        if (ms <= 0)
                return mcp_error_result("ms must be positive.");
        if (!mcp_emu_alive())
                return mcp_error_result(not_running);
        uint64_t start = mcp_emu_ticks();
        uint64_t target = start + (ms + 9) / 10;
        mcp_emu_pause_at((int64_t)target);
        mcp_emu_resume();
        if (!args["wait"].as_bool(true))
                return mcp_text_result(strf("Running until %llu ms of emulated time.", (unsigned long long)target * 10));
        int64_t real_timeout = args["real_timeout_ms"].as_int(300000);
        uint32_t real_start = mcp_now_ms();
        /* Give the pause a moment to take effect before looking at it. */
        while (mcp_emu_ticks() < target || !mcp_emu_paused()) {
                if (!mcp_emu_alive())
                        return mcp_error_result(not_running);
                if ((int64_t)(mcp_now_ms() - real_start) > real_timeout)
                        return mcp_error_result(strf("Still running after %lld ms of real time (at %llu ms of emulated time); "
                                                     "it pauses when it gets there.",
                                                     (long long)real_timeout, (unsigned long long)mcp_emu_ticks() * 10));
                mcp_sleep_ms(2);
        }
        return mcp_text_result(strf("Ran %llu ms; paused at %llu ms of emulated time.",
                                    (unsigned long long)(mcp_emu_ticks() - start) * 10, (unsigned long long)mcp_emu_ticks() * 10));
}

static Json tool_speed(const Json &args) {
        const Json &m = args["multiplier"];
        if (!m.is_null()) {
                int speed;
                if (m.is_string() && (m.as_string() == "unlimited" || m.as_string() == "max"))
                        speed = 0;
                else if (m.is_number() && m.as_int() >= 0 && m.as_int() <= 64)
                        speed = (int)m.as_int();
                else if (m.is_string() && m.as_string() == "normal")
                        speed = 1;
                else
                        return mcp_error_result("multiplier must be a whole number from 1 to 64, \"normal\" or \"unlimited\".");
                mcp_set_speed(speed);
        }
        int s = mcp_get_speed();
        return mcp_text_result(s == 0 ? std::string("Speed: unlimited.") : strf("Speed: %dx.", s));
}

/* ---- State ---- */

static Json tool_read_registers(const Json &args) {
        mcp_regs_t r;
        std::string err = emu_call(mcp_emu_read_regs, &r);
        if (!err.empty())
                return mcp_error_result(err);
        static const char *gpr[] = {"EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI"};
        static const char *seg[] = {"ES", "CS", "SS", "DS", "FS", "GS"};
        std::string out;
        for (int i = 0; i < 8; i++)
                out += strf("%s=%08X%s", gpr[i], r.gpr[i], i == 3 || i == 7 ? "\n" : "  ");
        out += strf("EIP=%08X  EFLAGS=%08X [", r.eip, r.eflags);
        static const struct {
                int bit;
                const char *name;
        } flags[] = {{11, "OF"}, {10, "DF"}, {9, "IF"}, {7, "SF"}, {6, "ZF"}, {4, "AF"}, {2, "PF"}, {0, "CF"}};
        for (auto &f : flags)
                if (r.eflags & (1u << f.bit))
                        out += std::string(" ") + f.name;
        out += " ]\n";
        for (int i = 0; i < 6; i++)
                out += strf("%s=%04X base=%08X limit=%08X\n", seg[i], r.sel[i], r.base[i], r.limit[i]);
        out += strf("CR0=%08X  CR2=%08X  CR3=%08X  CR4=%08X\n", r.cr[0], r.cr[2], r.cr[3], r.cr[4]);
        out += r.cpl_v86 < 0 ? std::string("Mode: real\n") : r.cpl_v86 == 4 ? std::string("Mode: virtual 8086\n")
                                                                            : strf("Mode: protected, CPL %d\n", r.cpl_v86);
        out += strf("CS:IP physical: %08X\n", r.base[1] + r.eip);
        return mcp_text_result(out);
}

static Json tool_read_memory(const Json &args) {
        uint32_t addr;
        if (!parse_address(args["address"], addr))
                return mcp_error_result("address must be a number, 0x..., ...h or segment:offset.");
        int64_t len = args["length"].as_int(256);
        if (len <= 0 || len > 65536)
                return mcp_error_result("length must be 1 to 65536.");
        std::vector<uint8_t> buf(len);
        mcp_mem_op_t op = {addr, (uint32_t)len, buf.data(), 0};
        std::string err = emu_call(mcp_emu_mem_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        if (args["format"].as_string() == "base64")
                return mcp_text_result(base64(buf.data(), buf.size()));
        if (args["format"].as_string() == "hex") {
                std::string out;
                for (uint8_t b : buf)
                        out += strf("%02X", b);
                return mcp_text_result(out);
        }
        return mcp_text_result(hex_dump(addr, buf.data(), buf.size()));
}

static Json tool_write_memory(const Json &args) {
        uint32_t addr;
        std::vector<uint8_t> bytes;
        if (!parse_address(args["address"], addr))
                return mcp_error_result("address must be a number, 0x..., ...h or segment:offset.");
        if (!parse_bytes(args["bytes"], bytes) || bytes.empty())
                return mcp_error_result("bytes must be hex (\"90 90 CC\") or an array of numbers.");
        mcp_mem_op_t op = {addr, (uint32_t)bytes.size(), bytes.data(), 1};
        std::string err = emu_call(mcp_emu_mem_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        return mcp_text_result(strf("Wrote %u byte(s) at %08X.", (unsigned)bytes.size(), addr));
}

static Json tool_read_sound(const Json &args) {
        int64_t ms = args["ms"].as_int(100);
        if (ms < 1 || ms > 2000)
                return mcp_error_result("ms must be 1 to 2000.");
        std::vector<int16_t> buf((size_t)(ms * 48) * 2);
        mcp_sound_op_t op = {(int)(ms * 48), buf.data()};
        std::string err = emu_call(mcp_emu_read_sound, &op);
        if (!err.empty())
                return mcp_error_result(err);
        std::vector<uint8_t> bytes;
        bytes.reserve(op.frames * 4);
        for (int i = 0; i < op.frames * 2; i++) {
                bytes.push_back((uint8_t)(buf[i] & 0xff));
                bytes.push_back((uint8_t)((uint16_t)buf[i] >> 8));
        }
        int peak[2] = {0, 0};
        for (int i = 0; i < op.frames * 2; i++)
                if (abs(buf[i]) > peak[i & 1])
                        peak[i & 1] = abs(buf[i]);
        return mcp_text_result(strf("%d frames, 48000 Hz, stereo 16-bit little endian, peak %d/%d\n", op.frames, peak[0], peak[1]) +
                               base64(bytes.data(), bytes.size()));
}

/* The width of a port access: 8 (default), 16 or 32 bits. */
static bool parse_port_width(const Json &args, int &width) {
        width = (int)args["width"].as_int(8);
        return width == 8 || width == 16 || width == 32;
}

static Json tool_read_port(const Json &args) {
        uint32_t port;
        int width;
        if (!parse_address(args["port"], port) || port > 0xffff)
                return mcp_error_result("port must be 0 to 0xFFFF.");
        if (!parse_port_width(args, width))
                return mcp_error_result("width must be 8, 16 or 32.");
        int64_t count = args["count"].as_int(1);
        if (count < 1 || count > 4096)
                return mcp_error_result("count must be 1 to 4096.");
        std::vector<uint32_t> vals(count);
        mcp_port_op_t op = {(uint16_t)port, width, (uint32_t)count, vals.data(), 0};
        std::string err = emu_call(mcp_emu_port_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        std::string out = strf("Port %04X:", port);
        for (uint32_t v : vals)
                out += strf(" %0*X", width / 4, v);
        return mcp_text_result(out);
}

static Json tool_write_port(const Json &args) {
        uint32_t port;
        int width;
        std::vector<uint32_t> vals;
        if (!parse_address(args["port"], port) || port > 0xffff)
                return mcp_error_result("port must be 0 to 0xFFFF.");
        if (!parse_port_width(args, width))
                return mcp_error_result("width must be 8, 16 or 32.");
        const Json &values = args["values"];
        if (!values.is_null()) {
                /* Values of the access width: one, or an array; numbers or strings as port takes them ("0x80000800"). */
                uint64_t limit = width == 32 ? 0xffffffffull : (1ull << width) - 1;
                auto add = [&](const Json &v) {
                        uint32_t x;
                        if (!parse_address(v, x) || (v.is_number() && (v.as_int() < 0 || (uint64_t)v.as_int() > limit)) || x > limit)
                                return false;
                        vals.push_back(x);
                        return true;
                };
                if (values.is_array()) {
                        for (size_t k = 0; k < values.size(); k++)
                                if (!add(values[k]))
                                        return mcp_error_result(strf("values must fit in %d bits.", width));
                } else if (!add(values))
                        return mcp_error_result(strf("values must fit in %d bits.", width));
        } else {
                if (width != 8)
                        return mcp_error_result("For 16 or 32-bit writes give values, not bytes.");
                std::vector<uint8_t> bytes;
                if (!parse_bytes(args["bytes"], bytes))
                        return mcp_error_result("bytes must be hex (\"0A\") or an array of numbers.");
                vals.assign(bytes.begin(), bytes.end());
        }
        if (vals.empty())
                return mcp_error_result("Give bytes or values to write.");
        mcp_port_op_t op = {(uint16_t)port, width, (uint32_t)vals.size(), vals.data(), 1};
        std::string err = emu_call(mcp_emu_port_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        return mcp_text_result(strf("Wrote %u %d-bit value(s) to port %04X.", (unsigned)vals.size(), width, port));
}

/* ---- Watched port accesses ---- */

/* A port or a range of them: a number, "0x60", "60h", or "0x60-0x64" / "3F8h-3FFh". */
static bool parse_port_range(const Json &v, uint16_t &first, uint16_t &last) {
        uint32_t a, b;
        if (v.is_number()) {
                if (v.as_int() < 0 || v.as_int() > 0xffff)
                        return false;
                first = last = (uint16_t)v.as_int();
                return true;
        }
        if (!v.is_string())
                return false;
        std::string s = v.as_string();
        size_t dash = s.find('-');
        if (s.find(':') != std::string::npos)
                return false;
        if (dash == std::string::npos) {
                if (!parse_address(v, a) || a > 0xffff)
                        return false;
                first = last = (uint16_t)a;
                return true;
        }
        if (!parse_address(Json(s.substr(0, dash)), a) || !parse_address(Json(s.substr(dash + 1)), b) || a > b || b > 0xffff)
                return false;
        first = (uint16_t)a;
        last = (uint16_t)b;
        return true;
}

static bool parse_direction(const Json &args, int &dirs) {
        std::string d = args["direction"].as_string();
        if (d.empty() || d == "both")
                dirs = MCP_PORTLOG_BOTH;
        else if (d == "in")
                dirs = MCP_PORTLOG_IN;
        else if (d == "out")
                dirs = MCP_PORTLOG_OUT;
        else
                return false;
        return true;
}

/* The ranges of args["ports"] into op; "" or why not. */
static std::string parse_port_ranges(const Json &ports, mcp_watch_op_t &op) {
        const char *bad = "ports must be a port or a range (0x60, 3F8h, \"0x60-0x64\", \"3F8h-3FFh\"), or an array of them.";
        if (ports.is_array()) {
                if (ports.size() == 0 || ports.size() > MCP_WATCH_MAX_RANGES)
                        return strf("Give 1 to %d ports or ranges.", MCP_WATCH_MAX_RANGES);
                for (size_t k = 0; k < ports.size(); k++, op.n++)
                        if (!parse_port_range(ports[k], op.first[op.n], op.last[op.n]))
                                return bad;
                return "";
        }
        if (!parse_port_range(ports, op.first[0], op.last[0]))
                return bad;
        op.n = 1;
        return "";
}

static Json tool_watch_ports(const Json &args) {
        mcp_watch_op_t op;
        memset(&op, 0, sizeof(op));
        std::string err = parse_port_ranges(args["ports"], op);
        if (!err.empty())
                return mcp_error_result(err);
        if (!parse_direction(args, op.dirs))
                return mcp_error_result("direction must be both, in or out.");
        if (args.has("log_size")) {
                int64_t size = args["log_size"].as_int(0);
                if (size < 1 || size > MCP_PORTLOG_MAX_SIZE)
                        return mcp_error_result(strf("log_size must be 1 to %d.", MCP_PORTLOG_MAX_SIZE));
                op.size = (int)size;
        }
        err = emu_call(mcp_emu_watch_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        return mcp_text_result(strf("Watching: %s. The log keeps %d accesses%s; %d in it now.", op.watched, op.log_size,
                                    op.size ? " (emptied)" : "", op.count));
}

static Json tool_unwatch_ports(const Json &args) {
        mcp_watch_op_t op;
        memset(&op, 0, sizeof(op));
        op.unwatch = 1;
        if (args.has("ports")) {
                std::string err = parse_port_ranges(args["ports"], op);
                if (!err.empty())
                        return mcp_error_result(err);
        } else
                op.all = 1;
        if (!parse_direction(args, op.dirs))
                return mcp_error_result("direction must be both, in or out.");
        std::string err = emu_call(mcp_emu_watch_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        return mcp_text_result(strf("Watching: %s. %d access(es) still in the log (read_port_log).", op.watched, op.count));
}

static Json tool_read_port_log(const Json &args) {
        int64_t max = args["max"].as_int(1000);
        if (max < 1 || max > MCP_PORTLOG_MAX_SIZE)
                return mcp_error_result(strf("max must be 1 to %d.", MCP_PORTLOG_MAX_SIZE));
        std::vector<mcp_port_access_t> got((size_t)max);
        mcp_portlog_read_t op;
        memset(&op, 0, sizeof(op));
        op.out = got.data();
        op.max = (int)max;
        std::string err = emu_call(mcp_emu_portlog_read, &op);
        if (!err.empty())
                return mcp_error_result(err);
        bool smp = false;
        for (int i = 0; i < op.n; i++)
                smp = smp || got[i].cpu;
        if (args["format"].as_string() == "json") {
                Json list = Json::array();
                for (int i = 0; i < op.n; i++) {
                        const mcp_port_access_t &a = got[i];
                        Json o = Json::object();
                        o.set("seq", (int64_t)a.seq);
                        o.set("time_us", a.time_us);
                        o.set("cpu", (int)a.cpu);
                        o.set("cs", (int)a.code_seg);
                        o.set("ip", (int64_t)a.ip);
                        o.set("dir", a.out ? "out" : "in");
                        o.set("port", (int)a.port);
                        o.set("width", (int)a.width);
                        o.set("value", (int64_t)a.val);
                        list.push(o);
                }
                Json r = Json::object();
                r.set("accesses", list);
                r.set("dropped", (int64_t)op.dropped);
                r.set("left", op.left);
                r.set("now_us", op.now_us);
                r.set("watching", std::string(op.watched));
                return mcp_text_result(r.dump());
        }
        std::string out = strf("%d access(es)", op.n);
        if (op.left)
                out += strf(", %d more in the log", op.left);
        if (op.dropped)
                out += strf(", %llu dropped after the last one kept (the log was full)", (unsigned long long)op.dropped);
        out += strf(". Emulated time now %.3f us. Watching: %s.\n", op.now_us, op.watched);
        for (int i = 0; i < op.n; i++) {
                const mcp_port_access_t &a = got[i];
                out += strf("#%llu %.3f us ", (unsigned long long)a.seq, a.time_us);
                if (smp)
                        out += strf("CPU %d ", a.cpu);
                out += strf("%04X:%0*X %-3s %04X %2d-bit %0*X\n", a.code_seg, a.ip > 0xffff ? 8 : 4, a.ip, a.out ? "out" : "in", a.port,
                            a.width, a.width / 4, a.val);
        }
        return mcp_text_result(out);
}

static Json tool_read_cmos(const Json &args) {
        uint8_t buf[128];
        mcp_mem_op_t op = {0, 128, buf, 0};
        std::string err = emu_call(mcp_emu_cmos_op, &op);
        if (!err.empty())
                return mcp_error_result(err);
        int sum = 0;
        for (int i = 0x10; i <= 0x2d; i++)
                sum += buf[i];
        int stored = (buf[0x2e] << 8) | buf[0x2f];
        return mcp_text_result(hex_dump(0, buf, 128) + strf("AT checksum (0x10-0x2D, at 0x2E-0x2F): stored %04X, computed %04X%s\n",
                                                            stored, sum & 0xffff, stored == (sum & 0xffff) ? "" : " (mismatch)"));
}

static void fix_checksum_on_emu(void *result) { *(int *)result = mcp_cmos_fix_checksum(); }

static Json tool_write_cmos(const Json &args) {
        std::vector<uint8_t> bytes;
        std::string out;
        if (args.has("bytes")) {
                int64_t offset = args["offset"].as_int(-1);
                if (offset < 0 || offset > 127)
                        return mcp_error_result("offset must be 0 to 127.");
                if (!parse_bytes(args["bytes"], bytes) || bytes.empty() || offset + bytes.size() > 128)
                        return mcp_error_result("bytes must be hex or an array of numbers, within the 128 bytes of CMOS.");
                mcp_mem_op_t op = {(uint32_t)offset, (uint32_t)bytes.size(), bytes.data(), 1};
                std::string err = emu_call(mcp_emu_cmos_op, &op);
                if (!err.empty())
                        return mcp_error_result(err);
                out = strf("Wrote %u byte(s) at CMOS %02Xh.", (unsigned)bytes.size(), (unsigned)offset);
        }
        if (args["fix_checksum"].as_bool()) {
                int sum = 0;
                std::string err = emu_call(fix_checksum_on_emu, &sum);
                if (!err.empty())
                        return mcp_error_result(err);
                out += strf("%sChecksum set to %04X.", out.empty() ? "" : " ", sum);
        }
        if (out.empty())
                return mcp_error_result("Give offset and bytes, or fix_checksum.");
        return mcp_text_result(out + " The NVR file is saved.");
}

static Json tool_log_tail(const Json &args) {
        int64_t lines = args["lines"].as_int(40);
        if (lines < 1)
                lines = 1;
        const char *path = mcp_log_path();
        FILE *f = path && path[0] ? fopen(path, "rb") : NULL;
        if (!f)
                return mcp_error_result("This machine has no log file.");
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        long start = size > 256 * 1024 ? size - 256 * 1024 : 0;
        fseek(f, start, SEEK_SET);
        std::string data(size - start, 0);
        size_t n = fread(&data[0], 1, data.size(), f);
        fclose(f);
        data.resize(n);
        size_t pos = data.size();
        if (pos && data[pos - 1] == '\n')
                pos--;
        int64_t count = 0;
        while (pos > 0 && count < lines) {
                pos = data.rfind('\n', pos - 1);
                if (pos == std::string::npos) {
                        pos = 0;
                        break;
                }
                count++;
        }
        if (pos > 0 || (pos == 0 && data[0] == '\n'))
                pos++;
        return mcp_text_result(std::string(path) + ":\n" + data.substr(pos));
}

/* ---- The table ---- */

#define NO_ARGS "{\"type\":\"object\",\"properties\":{}}"

const McpTool mcp_machine_tools[] = {
        {"status",
         "The machine: name, model, CPU, memory, whether it is running or paused, emulated time, speed, video mode, and "
         "its game ports with the one the joystick is plugged into.",
         NO_ARGS, tool_status},
        {"screenshot",
         "The current screen as a PNG image (the emulated frame, at its own resolution). Optionally also saved to a file.",
         "{\"type\":\"object\",\"properties\":{\"save_path\":{\"type\":\"string\",\"description\":\"Also save the PNG to this "
         "file.\"}}}",
         tool_screenshot},
        {"read_text_screen",
         "The text mode screen as text (CP437 shown as Unicode), with the video mode and the cursor position. In a graphics "
         "mode it says so: use screenshot then.",
         "{\"type\":\"object\",\"properties\":{\"attributes\":{\"type\":\"boolean\",\"description\":\"Also return the colour "
         "attribute of every cell, in hex.\"},\"force\":{\"type\":\"boolean\",\"description\":\"Read the text memory even if the "
         "BIOS video mode is not a text mode.\"}}}",
         tool_read_text_screen},
        {"wait_for_text",
         "Waits until text appears on the text screen, in emulated time (it advances only while the machine runs). Returns the "
         "screen when found, or an error with the screen on timeout.",
         "{\"type\":\"object\",\"properties\":{\"text\":{\"type\":\"string\",\"description\":\"Text to look for, on one "
         "row.\"},\"regex\":{\"type\":\"boolean\",\"description\":\"text is an ECMAScript regular expression.\"},"
         "\"ignore_case\":{\"type\":\"boolean\"},\"timeout_ms\":{\"type\":\"integer\",\"description\":\"Emulated ms to wait "
         "(default 30000).\"},\"real_timeout_ms\":{\"type\":\"integer\",\"description\":\"Real ms to wait at most (default "
         "120000).\"}},\"required\":[\"text\"]}",
         tool_wait_for_text},
        {"send_keys",
         "Presses keys on the emulated keyboard (US layout). keys: combinations pressed in order, such as \"F1\", \"Enter\", "
         "\"Ctrl+Alt+Del\", \"Shift+Tab\", \"Alt+F\", \"Up\", \"y\". text: typed after the keys, \\n is Enter. Times are in emulated "
         "ms. Waits until all are pressed unless wait is false.",
         "{\"type\":\"object\",\"properties\":{\"keys\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"Key "
         "names joined by +: Esc Enter Tab Backspace Space F1-F12 Up Down Left Right Home End PgUp PgDn Ins Del Ctrl Alt Shift "
         "RCtrl RAlt CapsLock NumLock ScrollLock KP0-KP9 KPEnter Win Menu, a letter, digit or symbol, or 0x.. for a raw key "
         "code.\"},\"text\":{\"type\":\"string\",\"description\":\"Printable ASCII to type.\"},\"hold_ms\":{\"type\":\"integer\","
         "\"description\":\"How long each key is held (default 50).\"},\"delay_ms\":{\"type\":\"integer\",\"description\":\"Pause "
         "after each key (default 50).\"},\"wait\":{\"type\":\"boolean\",\"description\":\"Wait until the keys are pressed "
         "(default true).\"}}}",
         tool_send_keys},
        {"mouse_move",
         "Moves the emulated mouse by dx, dy mickeys (relative: right and down are positive), keeping the buttons as they are "
         "(drag with mouse_button). The guest's driver decides how far the pointer goes: check with a screenshot and correct.",
         "{\"type\":\"object\",\"properties\":{\"dx\":{\"type\":\"integer\"},\"dy\":{\"type\":\"integer\"},\"step\":{"
         "\"type\":\"integer\",\"description\":\"Largest move per poll (default 2); bigger steps let the guest's mouse "
         "acceleration in (Windows doubles moves of 3 or more).\"},\"wait\":{\"type\":\"boolean\"}}}",
         tool_mouse_move},
        {"mouse_click", "Clicks a mouse button (left by default), after an optional relative move. double for a double click.",
         "{\"type\":\"object\",\"properties\":{\"button\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"middle\"]},"
         "\"double\":{\"type\":\"boolean\"},\"dx\":{\"type\":\"integer\"},\"dy\":{\"type\":\"integer\"},\"step\":{\"type\":"
         "\"integer\"},\"hold_ms\":{\"type\":\"integer\",\"description\":\"Default 80.\"},\"wait\":{\"type\":\"boolean\"}}}",
         tool_mouse_click},
        {"mouse_button", "Presses or releases a mouse button and keeps it so (for dragging with mouse_move).",
         "{\"type\":\"object\",\"properties\":{\"button\":{\"type\":\"string\",\"enum\":[\"left\",\"right\",\"middle\"]},"
         "\"down\":{\"type\":\"boolean\"},\"wait\":{\"type\":\"boolean\"}},\"required\":[\"down\"]}",
         tool_mouse_button},
        {"mouse_scroll", "Turns the mouse wheel (for guests and mice that have one): positive down, negative up.",
         "{\"type\":\"object\",\"properties\":{\"amount\":{\"type\":\"integer\"},\"wait\":{\"type\":\"boolean\"}},"
         "\"required\":[\"amount\"]}",
         tool_mouse_scroll},
        {"insert_floppy", "Inserts a floppy disk image into drive A: or B:.",
         "{\"type\":\"object\",\"properties\":{\"drive\":{\"type\":\"string\",\"enum\":[\"A\",\"B\"]},\"path\":{\"type\":"
         "\"string\",\"description\":\"Image file on the host.\"}},\"required\":[\"drive\",\"path\"]}",
         tool_insert_floppy},
        {"eject_floppy", "Ejects the floppy disk from drive A: or B:.",
         "{\"type\":\"object\",\"properties\":{\"drive\":{\"type\":\"string\",\"enum\":[\"A\",\"B\"]}},\"required\":[\"drive\"]}",
         tool_eject_floppy},
        {"insert_cdrom",
         "Loads a CD-ROM or DVD image (.iso or .cue) into the CD-ROM drive. For a recorder model (PCemCDRW, PCemDVDRW): "
         "blank puts a new blank disc at path (overwriting it) for the machine to burn: cd-r or cd-rw, and with the DVD "
         "recorder dvd-r, dvd-rw, dvd+r or dvd+rw (4.7 GB; a DVD+RW comes unformatted, the machine formats it). "
         "rewritable loads the image as a CD-RW (a DVD+RW if bigger than a CD) the machine can blank or format and burn "
         "again. A recordable disc keeps its state in path + \".burn\"; once closed, path is a plain ISO.",
         "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"blank\":{\"type\":\"string\","
         "\"enum\":[\"cd-r\",\"cd-rw\",\"dvd-r\",\"dvd-rw\",\"dvd+r\",\"dvd+rw\"]},\"minutes\":{\"type\":"
         "\"integer\",\"description\":\"Size of a blank CD: 74 (650 MB) or 80 (700 MB, the default), 1-99.\"},"
         "\"rewritable\":{\"type\":\"boolean\"}},\"required\":[\"path\"]}",
         tool_insert_cdrom},
        {"eject_cdrom", "Empties the CD-ROM drive.", NO_ARGS, tool_eject_cdrom},
        {"insert_tape",
         "Puts a tape image (.tap, .tzx, .pzx or .wav) in the cassette recorder, stopped at the start. The recorder "
         "reaches the machine through the cassette interface on a parallel port, or a sound card's input (Settings, Cassette recorder).",
         "{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}",
         tool_insert_tape},
        {"eject_tape", "Takes the tape out of the cassette recorder.", NO_ARGS, tool_eject_tape},
        {"tape",
         "Presses a key of the cassette recorder and tells its state: position, counter, block. The tape moves in "
         "emulated time and stops by itself at the end and at the stop marks of TZX files.",
         "{\"type\":\"object\",\"properties\":{\"action\":{\"type\":\"string\",\"enum\":[\"status\",\"play\",\"stop\","
         "\"pause\",\"rewind\",\"fast_forward\",\"reset_counter\"],\"description\":\"Default status; pause toggles.\"}}}",
         tool_tape},
        {"list_media", "What is in the floppy drives, the CD-ROM drive and the cassette recorder.", NO_ARGS, tool_list_media},
        {"pause", "Pauses the machine: emulated time stops.", NO_ARGS, tool_pause},
        {"resume", "Resumes the machine.", NO_ARGS, tool_resume},
        {"reset", "Resets the machine: hard (power cycle, the default), soft (reset button) or ctrl_alt_del.",
         "{\"type\":\"object\",\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"hard\",\"soft\",\"ctrl_alt_del\"]}}}",
         tool_reset},
        {"stop",
         "Shuts the machine down cleanly, as closing its window: saves the CMOS (NVR) and the configuration and closes the disk "
         "images. The process then exits.",
         NO_ARGS, tool_stop},
        {"run_for", "Runs the machine for ms of emulated time, then pauses it. Waits until then unless wait is false.",
         "{\"type\":\"object\",\"properties\":{\"ms\":{\"type\":\"integer\"},\"wait\":{\"type\":\"boolean\"},\"real_timeout_ms\":{"
         "\"type\":\"integer\",\"description\":\"Real ms to wait at most (default 300000).\"}},\"required\":[\"ms\"]}",
         tool_run_for},
        {"speed", "Gets or sets the emulation speed: a multiplier of real time (1 = normal), or \"unlimited\".",
         "{\"type\":\"object\",\"properties\":{\"multiplier\":{\"type\":[\"integer\",\"string\"],\"description\":\"1-64, "
         "\\\"normal\\\" or \\\"unlimited\\\"; leave out to read it.\"}}}",
         tool_speed},
        {"read_registers", "The CPU registers: general, EIP, flags, segments (selector, base, limit), control registers, mode.",
         NO_ARGS, tool_read_registers},
        {"read_memory", "Reads physical memory (RAM, ROM, video memory: as the CPU sees it at that address).",
         "{\"type\":\"object\",\"properties\":{\"address\":{\"type\":[\"integer\",\"string\"],\"description\":\"Physical address: "
         "a number, \\\"0xF0000\\\", \\\"F0000h\\\" or \\\"F000:FFF0\\\".\"},\"length\":{\"type\":\"integer\",\"description\":\"1 "
         "to 65536 (default 256).\"},\"format\":{\"type\":\"string\",\"enum\":[\"dump\",\"hex\",\"base64\"]}},\"required\":["
         "\"address\"]}",
         tool_read_memory},
        {"write_memory", "Writes bytes to physical memory.",
         "{\"type\":\"object\",\"properties\":{\"address\":{\"type\":[\"integer\",\"string\"]},\"bytes\":{\"type\":[\"string\","
         "\"array\"],\"description\":\"Hex (\\\"90 90 CC\\\") or an array of numbers.\"}},\"required\":[\"address\",\"bytes\"]}",
         tool_write_memory},
        {"read_port",
         "Reads an I/O port as the CPU would (IN), 8, 16 or 32 bits wide: count reads in a row. Beware: reading some ports "
         "changes the device (a UART's data register, the keyboard controller's output).",
         "{\"type\":\"object\",\"properties\":{\"port\":{\"type\":[\"integer\",\"string\"],\"description\":\"0x3F8, "
         "3F8h or a number.\"},\"width\":{\"type\":\"integer\",\"enum\":[8,16,32],\"description\":\"Bits per access, "
         "default 8. PCI configuration (0xCF8) needs 32.\"},\"count\":{\"type\":\"integer\"}},\"required\":[\"port\"]}",
         tool_read_port},
        {"write_port",
         "Writes to an I/O port as the CPU would (OUT): bytes (8 bits each), or values of width bits (8, 16 or 32) such as "
         "0x80001000 to 0xCF8 with width 32.",
         "{\"type\":\"object\",\"properties\":{\"port\":{\"type\":[\"integer\",\"string\"]},\"bytes\":{\"type\":[\"string\","
         "\"array\"],\"description\":\"8-bit writes: hex (\\\"0A0B\\\") or an array of numbers.\"},\"width\":{\"type\":\"integer\","
         "\"enum\":[8,16,32]},\"values\":{\"type\":[\"integer\",\"string\",\"array\"],\"description\":\"One value or an array, "
         "numbers or strings (\\\"0x80001000\\\"), each width bits.\"}},\"required\":[\"port\"]}",
         tool_write_port},
        {"watch_ports",
         "Starts recording the machine's accesses (IN, OUT, also INS/OUTS) to I/O ports or ranges of them, on top of those "
         "already watched; read_port_log returns them. Each access as the CPU makes it: a 16-bit IN is one access, even "
         "where the device answers it a byte at a time. The MCP's own read_port and write_port are not recorded. The log "
         "keeps log_size accesses: once full, later ones are counted as dropped.",
         "{\"type\":\"object\",\"properties\":{\"ports\":{\"type\":[\"integer\",\"string\",\"array\"],\"description\":\"A "
         "port or a range (0x60, \\\"3F8h\\\", \\\"0x60-0x64\\\", \\\"3F8h-3FFh\\\"), or an array of them.\"},\"direction\":{"
         "\"type\":\"string\",\"enum\":[\"both\",\"in\",\"out\"],\"description\":\"Default both.\"},\"log_size\":{\"type\":"
         "\"integer\",\"description\":\"How many accesses the log keeps, 1 to 262144 (default 4096); setting it empties the "
         "log.\"}},\"required\":[\"ports\"]}",
         tool_watch_ports},
        {"read_port_log",
         "Takes the port accesses recorded since the last call (watch_ports), oldest first: number, emulated time, CS:IP of "
         "the instruction, in or out, port, width and value. Also says how many were dropped while the log was full: they "
         "came after the last one kept.",
         "{\"type\":\"object\",\"properties\":{\"max\":{\"type\":\"integer\",\"description\":\"Most accesses to take "
         "(default 1000); the rest stay for the next call.\"},\"format\":{\"type\":\"string\",\"enum\":[\"text\",\"json\"]}}}",
         tool_read_port_log},
        {"unwatch_ports",
         "Stops recording accesses to ports or ranges (all of them without ports). What the log holds can still be read.",
         "{\"type\":\"object\",\"properties\":{\"ports\":{\"type\":[\"integer\",\"string\",\"array\"]},\"direction\":{"
         "\"type\":\"string\",\"enum\":[\"both\",\"in\",\"out\"]}}}",
         tool_unwatch_ports},
        {"read_sound",
         "What the machine sent to its speakers in the last ms of emulated time (as its sound devices mixed it, before the "
         "host's volume): the first line says the size and the peaks, the second is the samples in base64.",
         "{\"type\":\"object\",\"properties\":{\"ms\":{\"type\":\"integer\",\"description\":\"1 to 2000 (default 100).\"}}}",
         tool_read_sound},
        {"read_cmos", "The 128 bytes of CMOS (NVR) memory, and whether the standard AT checksum matches.", NO_ARGS, tool_read_cmos},
        {"write_cmos",
         "Writes CMOS bytes and/or recomputes the AT checksum (bytes 0x10-0x2D, stored at 0x2E-0x2F), then saves the NVR file.",
         "{\"type\":\"object\",\"properties\":{\"offset\":{\"type\":\"integer\"},\"bytes\":{\"type\":[\"string\",\"array\"]},"
         "\"fix_checksum\":{\"type\":\"boolean\"}}}",
         tool_write_cmos},
        {"log_tail", "The last lines of the machine's log file.",
         "{\"type\":\"object\",\"properties\":{\"lines\":{\"type\":\"integer\",\"description\":\"Default 40.\"}}}", tool_log_tail},
        {"ui_windows",
         "The machine's own windows on the host (not the emulated screen): the machine window, the settings dialog, message "
         "boxes, file dialogs. Each has an id (w...) for ui_tree, ui_act and ui_screenshot. A window \"blocked by a dialog\" "
         "waits for the dialog on top of it.",
         NO_ARGS, mcp_ui_windows},
        {"ui_tree",
         "The controls of one of the machine's windows, each with an id (c12; h... in a dialog of Windows' own) and its "
         "kind, label, value and items (* marks the selected one), the window's menus and the items of its trees. Ids "
         "change when the window changes: list again after an action. Without window: the dialog waiting for an answer, "
         "else the active window.",
         "{\"type\":\"object\",\"properties\":{\"window\":{\"type\":\"string\",\"description\":\"An id from "
         "ui_windows.\"},\"menus\":{\"type\":\"boolean\",\"description\":\"List every menu item too (default: only the "
         "menus' names).\"}}}",
         mcp_ui_tree},
        {"ui_act",
         "Uses a control of one of the machine's windows as a person would, running the same handlers: click (buttons, "
         "checkboxes, radio buttons), select (an item of a list or choice, by its text or number; or a tab), set_text "
         "(text and spin boxes), check (value true or false), tree_select (value: the path from the top, \"Machine > "
         "Motherboard\"), menu (value \"Menu > Item\", no target), close (the window, as its close box). An action that "
         "opens a modal dialog answers before the dialog closes: use ui_windows and ui_tree on it.",
         "{\"type\":\"object\",\"properties\":{\"window\":{\"type\":\"string\",\"description\":\"An id from "
         "ui_windows; default: the dialog waiting for an answer, else the active window.\"},\"action\":{\"type\":"
         "\"string\",\"enum\":[\"click\",\"select\",\"set_text\",\"check\",\"tree_select\",\"menu\",\"close\"]},"
         "\"target\":{\"type\":\"string\",\"description\":\"The control: an id from ui_tree (c12, h...), or its name or "
         "label.\"},\"value\":{\"type\":[\"string\",\"integer\",\"boolean\"]}},\"required\":[\"action\"]}",
         mcp_ui_act},
        {"ui_screenshot", "A picture of one of the machine's windows on the host (the settings dialog, a message box...).",
         "{\"type\":\"object\",\"properties\":{\"window\":{\"type\":\"string\",\"description\":\"An id from "
         "ui_windows; default: the dialog waiting for an answer, else the active window.\"},\"save_path\":{\"type\":"
         "\"string\",\"description\":\"Also save the PNG to this file.\"}}}",
         mcp_ui_screenshot},
};

const int mcp_machine_tool_count = sizeof(mcp_machine_tools) / sizeof(mcp_machine_tools[0]);
