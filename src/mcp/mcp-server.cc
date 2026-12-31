/*
  MCP server for a machine: lets an agent (an MCP client such as Claude Code)
  drive the emulated machine: see the screen, press keys, change disks, pause,
  reset, read and write memory and CMOS.

    pcem --config FILE --mcp            the protocol on stdin and stdout
    pcem --config FILE --mcp-port N     on http://127.0.0.1:N/mcp (MCP's
                                        Streamable HTTP, JSON answers only)
    pcem --mcp                          the launcher: starts machines and
                                        passes their tools on (mcp-launcher.cc)
    --mcp-paused                        start the machine paused

  Messages are JSON-RPC 2.0, one per line on stdio. The tools are in
  mcp-tools.cc; what they do to the machine, in mcp-emu.c.
*/
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <fcntl.h>
/* The CRT's <io.h> is hidden by includes/private/io.h. */
extern "C" {
int _dup(int);
int _dup2(int, int);
int _close(int);
int _open(const char *, int, ...);
}
#else
#include <unistd.h>
#include <fcntl.h>
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <chrono>
#include <mutex>
#include <thread>

#include "mcp-server.h"
#include "mcp-net.h"

extern "C" {
#include "mcp.h"
#include "mcp-emu.h"
}

static int mcp_stdio = 0;
static int mcp_port = 0;
static int mcp_paused = 0;

const char *mcp_usage_tips =
        " Tips: the guest acts like a real PC. A key pressed the very moment a prompt appears may be thrown away "
        "by the program (BIOSes flush the keyboard right after asking): run_for 200-500 ms first. Do not type the next "
        "command while the previous one runs (DOS shells drop typeahead while loading from disk): wait_for_text the "
        "prompt. Text in a graphics mode cannot be read: use screenshot. The mouse is relative: move, take a "
        "screenshot, correct; with the default step a mickey is about a pixel in Windows. Start paused and use "
        "run_for when a run must be repeatable. speed unlimited makes boots fast; set it back to 1 before typing.";

static std::string machine_instructions =
        std::string("Drives one emulated PC (MetaPC). The machine runs on its own; emulated time only passes while it is "
                    "not paused. Use read_text_screen for text mode screens and screenshot for graphics. wait_for_text "
                    "waits in emulated time for text to appear. send_keys types text and presses keys (F1, Enter, "
                    "Ctrl+Alt+Del); mouse_move, mouse_click, mouse_button and mouse_scroll drive the mouse. run_for runs a "
                    "number of emulated milliseconds and pauses. read_memory, read_registers, read_port and read_cmos look "
                    "inside; watch_ports and read_port_log record the port accesses the machine makes; write_cmos fixes CMOS settings. stop shuts the machine down cleanly, saving the CMOS and the "
                    "disk images. ui_windows, ui_tree, ui_act and ui_screenshot see and use the machine's own windows on "
                    "the host: its menus (Settings), the settings dialog, message boxes and file dialogs.") +
        mcp_usage_tips;

/* ---- Time ---- */

uint32_t mcp_now_ms() {
        using namespace std::chrono;
        return (uint32_t)duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
}

void mcp_sleep_ms(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

/* ---- Standard input and output ---- */

#ifdef _WIN32
static HANDLE stdio_in = INVALID_HANDLE_VALUE, stdio_out = INVALID_HANDLE_VALUE;
#else
static int stdio_in = -1, stdio_out = -1;
#endif
static std::mutex stdio_write_lock;
static std::string stdio_buffer;

void mcp_stdio_take() {
#ifdef _WIN32
        /* Own copies: the CRT's descriptors 0 and 1 share these handles, and replacing descriptor 1
           below closes its handle. */
        HANDLE self = GetCurrentProcess();
        if (!DuplicateHandle(self, GetStdHandle(STD_INPUT_HANDLE), self, &stdio_in, 0, FALSE, DUPLICATE_SAME_ACCESS))
                stdio_in = INVALID_HANDLE_VALUE;
        if (!DuplicateHandle(self, GetStdHandle(STD_OUTPUT_HANDLE), self, &stdio_out, 0, FALSE, DUPLICATE_SAME_ACCESS))
                stdio_out = INVALID_HANDLE_VALUE;
        /* From now on, what the program prints goes to stderr. */
        HANDLE err = GetStdHandle(STD_ERROR_HANDLE);
        SetStdHandle(STD_OUTPUT_HANDLE, err);
        fflush(stdout);
        int fd = -1;
        if (err && err != INVALID_HANDLE_VALUE)
                fd = _dup(2);
        if (fd < 0)
                fd = _open("NUL", _O_WRONLY);
        if (fd >= 0) {
                _dup2(fd, 1);
                _close(fd);
        }
#else
        stdio_in = dup(0);
        stdio_out = dup(1);
        fflush(stdout);
        dup2(2, 1);
#endif
}

bool mcp_stdio_read_line(std::string &line) {
        while (true) {
                size_t pos = stdio_buffer.find('\n');
                if (pos != std::string::npos) {
                        line = stdio_buffer.substr(0, pos);
                        stdio_buffer.erase(0, pos + 1);
                        if (!line.empty() && line.back() == '\r')
                                line.pop_back();
                        return true;
                }
                char buf[4096];
#ifdef _WIN32
                DWORD n = 0;
                if (stdio_in == INVALID_HANDLE_VALUE || !ReadFile(stdio_in, buf, sizeof(buf), &n, NULL) || n == 0)
                        return false;
#else
                ssize_t n = read(stdio_in, buf, sizeof(buf));
                if (n <= 0)
                        return false;
#endif
                stdio_buffer.append(buf, n);
        }
}

void mcp_stdio_write_line(const std::string &line) {
        std::lock_guard<std::mutex> guard(stdio_write_lock);
        std::string out = line + "\n";
        const char *p = out.data();
        size_t left = out.size();
        while (left) {
#ifdef _WIN32
                DWORD n = 0;
                if (!WriteFile(stdio_out, p, (DWORD)left, &n, NULL) || n == 0)
                        return;
#else
                ssize_t n = write(stdio_out, p, left);
                if (n <= 0)
                        return;
#endif
                p += n;
                left -= n;
        }
}

/* ---- JSON-RPC and MCP ---- */

Json mcp_text_result(const std::string &text) {
        Json r = Json::object(), content = Json::array(), item = Json::object();
        item.set("type", "text");
        item.set("text", text);
        content.push(item);
        r.set("content", content);
        return r;
}

Json mcp_error_result(const std::string &text) {
        Json r = mcp_text_result(text);
        r.set("isError", true);
        return r;
}

std::string mcp_rpc_result(const Json &id, const Json &result) {
        Json r = Json::object();
        r.set("jsonrpc", "2.0");
        r.set("id", id);
        r.set("result", result);
        return r.dump();
}

std::string mcp_rpc_error(const Json &id, int code, const std::string &message) {
        Json r = Json::object(), e = Json::object();
        e.set("code", code);
        e.set("message", message);
        r.set("jsonrpc", "2.0");
        r.set("id", id);
        r.set("error", e);
        return r.dump();
}

Json mcp_tool_descriptor(const McpTool &tool) {
        Json t = Json::object(), schema;
        std::string err;
        t.set("name", tool.name);
        t.set("description", tool.description);
        if (!Json::parse(tool.input_schema, schema, &err)) {
                fprintf(stderr, "MCP: bad schema for %s: %s\n", tool.name, err.c_str());
                schema = Json::object();
                schema.set("type", "object");
        }
        t.set("inputSchema", schema);
        return t;
}

Json mcp_initialize_result(const Json &params, const char *instructions) {
        static const char *versions[] = {"2025-06-18", "2025-03-26", "2024-11-05"};
        std::string version = versions[0];
        const std::string &asked = params["protocolVersion"].as_string();
        for (const char *v : versions)
                if (asked == v)
                        version = v;
        Json r = Json::object(), caps = Json::object(), info = Json::object();
        caps.set("tools", Json::object());
        info.set("name", MCP_SERVER_NAME);
        info.set("version", PCEM_VERSION_STRING);
        r.set("protocolVersion", version);
        r.set("capabilities", caps);
        r.set("serverInfo", info);
        r.set("instructions", instructions);
        return r;
}

/* ---- What the agent is doing (for the machine window's Agent panel) ---- */

static std::mutex activity_lock;
static mcp_activity_t activity;
static uint32_t error_times[8];
static int error_next;

static int activity_kind(const std::string &tool) {
        static const struct {
                const char *name;
                int kind;
        } kinds[] = {{"status", MCP_ACT_STATUS},        {"list_media", MCP_ACT_STATUS},      {"log_tail", MCP_ACT_STATUS},
                     {"screenshot", MCP_ACT_LOOK},      {"read_text_screen", MCP_ACT_LOOK},  {"wait_for_text", MCP_ACT_WAIT},
                     {"send_keys", MCP_ACT_TYPE},       {"mouse_move", MCP_ACT_MOUSE},       {"mouse_scroll", MCP_ACT_MOUSE},
                     {"mouse_click", MCP_ACT_CLICK},    {"mouse_button", MCP_ACT_CLICK},     {"run_for", MCP_ACT_RUN},
                     {"resume", MCP_ACT_RUN},           {"speed", MCP_ACT_RUN},              {"pause", MCP_ACT_PAUSE},
                     {"read_memory", MCP_ACT_INSPECT},  {"read_registers", MCP_ACT_INSPECT}, {"read_port", MCP_ACT_INSPECT},
                     {"watch_ports", MCP_ACT_INSPECT},  {"read_port_log", MCP_ACT_INSPECT},  {"unwatch_ports", MCP_ACT_INSPECT},
                     {"read_cmos", MCP_ACT_INSPECT},    {"read_sound", MCP_ACT_INSPECT},    {"write_memory", MCP_ACT_POKE},      {"write_port", MCP_ACT_POKE},
                     {"write_cmos", MCP_ACT_POKE},      {"insert_floppy", MCP_ACT_MEDIA},    {"eject_floppy", MCP_ACT_MEDIA},
                     {"insert_cdrom", MCP_ACT_MEDIA},   {"flip_cdrom", MCP_ACT_MEDIA},       {"eject_cdrom", MCP_ACT_MEDIA},      {"insert_tape", MCP_ACT_MEDIA},
                     {"eject_tape", MCP_ACT_MEDIA},     {"tape", MCP_ACT_MEDIA},      {"reset", MCP_ACT_RESET},
                     {"stop", MCP_ACT_STOP},            {"ui_windows", MCP_ACT_LOOK},        {"ui_tree", MCP_ACT_LOOK},
                     {"ui_screenshot", MCP_ACT_LOOK},   {"ui_act", MCP_ACT_CLICK}};
        for (const auto &k : kinds)
                if (tool == k.name)
                        return k.kind;
        return MCP_ACT_STATUS;
}

/* A short description of the call: the tool and its main argument. */
static std::string activity_text(const std::string &tool, const Json &args) {
        std::string s = tool;
        const char *keys[] = {"text", "keys", "ms", "button", "kind", "path", "address", "port", "action", "value"};
        for (const char *k : keys) {
                if (!args.has(k))
                        continue;
                std::string v = args[k].is_string() ? args[k].as_string() : args[k].dump();
                if (v.size() > 60)
                        v = v.substr(0, 57) + "...";
                s += std::string(" ") + v;
                break;
        }
        return s;
}

static void activity_begin(const std::string &tool, const Json &args) {
        std::lock_guard<std::mutex> guard(activity_lock);
        activity.calls++;
        activity.kind = activity_kind(tool);
        activity.busy = 1;
        activity.ok = 1;
        activity.found = 0;
        activity.started_ms = mcp_now_ms();
        activity.dx = (int)args["dx"].as_int(0);
        activity.dy = (int)args["dy"].as_int(0);
        std::string t = activity_text(tool, args);
        snprintf(activity.text, sizeof(activity.text), "%s", t.c_str());
}

static void activity_end(const Json &result) {
        std::lock_guard<std::mutex> guard(activity_lock);
        activity.busy = 0;
        activity.ended_ms = mcp_now_ms();
        activity.ok = !result["isError"].as_bool(false);
        activity.found = activity.ok && activity.kind == MCP_ACT_WAIT;
        if (!activity.ok)
                error_times[error_next++ % 8] = activity.ended_ms;
}

void mcp_get_activity(mcp_activity_t *a) {
        std::lock_guard<std::mutex> guard(activity_lock);
        *a = activity;
        a->now_ms = mcp_now_ms();
        a->recent_errors = 0;
        for (int i = 0; i < 8 && i < error_next; i++)
                if (a->now_ms - error_times[i] < 60000)
                        a->recent_errors++;
}

/* Handles one message; returns the answer, or "" for a notification. */
static std::string machine_handle(const std::string &text) {
        Json msg;
        std::string err;
        if (!Json::parse(text, msg, &err))
                return mcp_rpc_error(Json(), -32700, "Parse error: " + err);
        const Json &id = msg["id"];
        const std::string &method = msg["method"].as_string();
        bool notification = !msg.has("id");

        if (method == "initialize")
                return mcp_rpc_result(id, mcp_initialize_result(msg["params"], machine_instructions.c_str()));
        if (notification)
                return "";
        if (method == "ping")
                return mcp_rpc_result(id, Json::object());
        if (method == "tools/list") {
                Json tools = Json::array(), r = Json::object();
                for (int i = 0; i < mcp_machine_tool_count; i++)
                        tools.push(mcp_tool_descriptor(mcp_machine_tools[i]));
                r.set("tools", tools);
                return mcp_rpc_result(id, r);
        }
        if (method == "tools/call") {
                const std::string &name = msg["params"]["name"].as_string();
                for (int i = 0; i < mcp_machine_tool_count; i++) {
                        if (name == mcp_machine_tools[i].name) {
                                Json args = msg["params"]["arguments"];
                                if (!args.is_object())
                                        args = Json::object();
                                activity_begin(name, args);
                                Json result = mcp_machine_tools[i].run(args);
                                activity_end(result);
                                return mcp_rpc_result(id, result);
                        }
                }
                return mcp_rpc_error(id, -32602, "Unknown tool: " + name);
        }
        return mcp_rpc_error(id, -32601, "Method not found: " + method);
}

/* ---- Transports ---- */

static void stdio_thread() {
        std::string line;
        while (mcp_stdio_read_line(line)) {
                if (line.empty())
                        continue;
                std::string answer = machine_handle(line);
                if (!answer.empty())
                        mcp_stdio_write_line(answer);
        }
        /* The client has gone: shut the machine down cleanly. */
        fprintf(stderr, "MCP: the client closed stdin, stopping the machine\n");
        if (mcp_emu_alive())
                mcp_emu_request_stop();
        else if (!mcp_emu_stopping())
                exit(0); /* not while the UI thread is tearing the machine down and quitting */
}

/* Browsers may be talked into posting to localhost: only requests without an Origin, or from a
   local page, are taken. */
static bool origin_allowed(const HttpRequest &req) {
        auto it = req.headers.find("origin");
        if (it == req.headers.end())
                return true;
        const std::string &o = it->second;
        return o.rfind("http://127.0.0.1", 0) == 0 || o.rfind("http://localhost", 0) == 0;
}

static void http_thread(mcp_socket_t listener) {
        while (true) {
                mcp_socket_t s = net_accept(listener);
                if (s == MCP_BAD_SOCKET) {
                        mcp_sleep_ms(100);
                        continue;
                }
                HttpRequest req;
                if (!net_http_read_request(s, req)) {
                        net_close(s);
                        continue;
                }
                if (!origin_allowed(req))
                        net_http_write_response(s, 403, "Forbidden", "text/plain", "Origin not allowed\n");
                else if (req.method != "POST")
                        net_http_write_response(s, 405, "Method Not Allowed", "text/plain", "Use POST\n", "Allow: POST\r\n");
                else {
                        std::string answer = machine_handle(req.body);
                        if (answer.empty())
                                net_http_write_response(s, 202, "Accepted", "text/plain", "");
                        else
                                net_http_write_response(s, 200, "OK", "application/json", answer);
                }
                net_close(s);
        }
}

/* ---- Entry points ---- */

extern "C" int mcp_early_main(int argc, char **argv, int *exit_code) {
        int has_config = 0, want_stdio = 0;
        for (int i = 1; i < argc; i++) {
                if (!strcmp(argv[i], "--mcp"))
                        want_stdio = 1;
                else if (!strcmp(argv[i], "--mcp-paused"))
                        mcp_paused = 1;
                else if (!strcmp(argv[i], "--mcp-port") && i + 1 < argc)
                        mcp_port = atoi(argv[++i]);
                else if (!strcmp(argv[i], "--config"))
                        has_config = 1;
        }
        if (want_stdio && !has_config) {
                *exit_code = mcp_launcher_main(argc, argv);
                return 1;
        }
        if (want_stdio) {
                mcp_stdio = 1;
                mcp_stdio_take();
        }
        return 0;
}

extern "C" int mcp_active(void) { return mcp_stdio || mcp_port > 0; }

extern "C" void mcp_start(void) {
        if (!mcp_active())
                return;
        mcp_emu_init(mcp_paused);
        if (mcp_port > 0) {
                mcp_socket_t listener = net_listen(mcp_port);
                if (listener == MCP_BAD_SOCKET)
                        fprintf(stderr, "MCP: cannot listen on 127.0.0.1:%d\n", mcp_port);
                else {
                        fprintf(stderr, "MCP: listening on http://127.0.0.1:%d/mcp\n", mcp_port);
                        std::thread(http_thread, listener).detach();
                }
        }
        if (mcp_stdio)
                std::thread(stdio_thread).detach();
}
