/*
  MCP launcher: pcem --mcp, without --config. An MCP client (Claude Code, for
  instance) can keep it configured for good: it lists the machines, starts
  one in its own process with --mcp-port, and passes that machine's tools on,
  so the client sees one server whose tools act on the machine started last.

  The machine runs with its window, like any other: started by a client on
  the desktop, the window shows there. On Windows, show_on_desktop starts it
  through the Task Scheduler in the session of the user at the desktop, for
  a client that runs elsewhere (over SSH).

  When the client goes away (stdin closes), a machine started here is
  stopped cleanly.
*/
#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#else
#include <dirent.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include <algorithm>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>

#include "mcp-net.h"
#include "mcp-server.h"

extern "C" {
#include "paths.h"
}

static int machine_port = 0;        /* 0: no machine */
static long machine_pid = 0;
static bool machine_ours = false;   /* started here, so stopped when the client goes */
static std::string machine_name;
static std::string data_dir;

static const char *launcher_instructions =
        "MetaPC, a PC emulator. list_machines shows the machines; start_machine starts one (its window opens on the "
        "desktop) and the other tools then drive it: read_text_screen and screenshot to see it, send_keys to type, mouse_move and mouse_click for the mouse, "
        "wait_for_text to wait in emulated time, run_for to run a fixed time, insert_floppy, insert_cdrom and insert_tape for media (tape drives the cassette recorder), "
        "read_memory, read_registers, read_cmos and read_sound to look inside, watch_ports and read_port_log to record port accesses, stop to shut it down cleanly. ui_windows, ui_tree, "
        "ui_act and ui_screenshot see and use the machine's own windows (its Settings dialog, message boxes, file "
        "dialogs). One machine at a time.";

/* ---- Processes ---- */

static std::string exe_path() {
#ifdef _WIN32
        char buf[MAX_PATH * 2];
        DWORD n = GetModuleFileNameA(NULL, buf, sizeof(buf));
        return std::string(buf, n);
#elif defined(__APPLE__)
        char buf[4096];
        uint32_t size = sizeof(buf);
        if (_NSGetExecutablePath(buf, &size) == 0)
                return buf;
        return "pcem";
#else
        char buf[4096];
        ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1);
        if (n > 0)
                return std::string(buf, n);
        return "pcem";
#endif
}

static bool process_alive(long pid) {
        if (pid <= 0)
                return false;
#ifdef _WIN32
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, (DWORD)pid);
        if (!h)
                return false;
        DWORD code = 0;
        bool alive = GetExitCodeProcess(h, &code) && code == STILL_ACTIVE;
        CloseHandle(h);
        return alive;
#else
        int status;
        if (waitpid((pid_t)pid, &status, WNOHANG) == (pid_t)pid)
                return false;
        return kill((pid_t)pid, 0) == 0;
#endif
}

#ifdef _WIN32
static std::string quote(const std::string &s) { return "\"" + s + "\""; }

/* Runs a command line and waits for it; its exit code, or -1. */
static int run_hidden(const std::string &cmdline) {
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        std::vector<char> cmd(cmdline.begin(), cmdline.end());
        cmd.push_back(0);
        if (!CreateProcessA(NULL, cmd.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi))
                return -1;
        WaitForSingleObject(pi.hProcess, 30000);
        DWORD code = (DWORD)-1;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        return (int)code;
}
#endif

/* Starts the machine process; its pid, or 0. */
static long spawn_machine(const std::vector<std::string> &args, bool on_desktop, std::string &error) {
#ifdef _WIN32
        std::string cmdline;
        for (const std::string &a : args)
                cmdline += (cmdline.empty() ? "" : " ") + quote(a);
        if (on_desktop) {
                /* The task runs in the session of the user who is logged on at the desktop (/it). */
                std::string task = "MetaPC-MCP-" + args.back();
                std::string tr;
                for (const std::string &a : args)
                        tr += (tr.empty() ? "" : " ") + std::string("\\\"") + a + "\\\"";
                if (tr.size() > 261) {
                        error = "The command line is too long for the Task Scheduler (261 characters).";
                        return 0;
                }
                int r = run_hidden("schtasks /create /tn " + quote(task) + " /tr \"" + tr + "\" /sc once /st 00:00 /it /f");
                if (r != 0) {
                        error = "schtasks /create failed (" + std::to_string(r) + ").";
                        return 0;
                }
                r = run_hidden("schtasks /run /tn " + quote(task));
                run_hidden("schtasks /delete /tn " + quote(task) + " /f");
                if (r != 0) {
                        error = "schtasks /run failed (" + std::to_string(r) + "): is anyone logged on at the desktop?";
                        return 0;
                }
                return -1; /* running, pid not known yet: asked to the machine once it answers */
        }
        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        std::vector<char> cmd(cmdline.begin(), cmdline.end());
        cmd.push_back(0);
        if (!CreateProcessA(NULL, cmd.data(), NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
                error = "CreateProcess failed (" + std::to_string(GetLastError()) + ").";
                return 0;
        }
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return (long)pi.dwProcessId;
#else
        (void)on_desktop;
        pid_t pid = fork();
        if (pid < 0) {
                error = "fork failed.";
                return 0;
        }
        if (pid == 0) {
                /* stdout is the launcher's protocol channel: the machine must not write to it. */
                FILE *null = fopen("/dev/null", "r+");
                if (null) {
                        dup2(fileno(null), 0);
                        dup2(fileno(null), 1);
                }
                std::vector<char *> argv;
                for (const std::string &a : args)
                        argv.push_back((char *)a.c_str());
                argv.push_back(NULL);
                execv(argv[0], argv.data());
                _exit(127);
        }
        return (long)pid;
#endif
}

/* ---- Talking to the machine ---- */

static int rpc_id = 0;

/* Sends a JSON-RPC request to the machine; false (and why) if it could not be reached. */
static bool machine_request(const char *method, const Json &params, Json &result, std::string &error) {
        Json req = Json::object();
        req.set("jsonrpc", "2.0");
        req.set("id", ++rpc_id);
        req.set("method", method);
        req.set("params", params);
        int status;
        std::string body;
        if (!net_http_post(machine_port, req.dump(), status, body, error))
                return false;
        Json answer;
        if (status != 200 || !Json::parse(body, answer)) {
                error = "bad answer from the machine (HTTP " + std::to_string(status) + ")";
                return false;
        }
        if (answer.has("error")) {
                error = answer["error"]["message"].as_string();
                return false;
        }
        result = answer["result"];
        return true;
}

static bool call_machine_tool(const char *name, const Json &args, Json &result, std::string &error) {
        Json params = Json::object();
        params.set("name", name);
        params.set("arguments", args);
        return machine_request("tools/call", params, result, error);
}

static std::string result_text(const Json &result) {
        std::string out;
        const Json &content = result["content"];
        for (size_t i = 0; i < content.size(); i++)
                if (content[i]["type"].as_string() == "text")
                        out += content[i]["text"].as_string();
        return out;
}

/* Asks the machine for its process id (in status). */
static long machine_pid_from_status() {
        Json result;
        std::string error;
        if (!call_machine_tool("status", Json::object(), result, error))
                return 0;
        std::string text = result_text(result);
        size_t pos = text.find("Process id: ");
        return pos == std::string::npos ? 0 : atol(text.c_str() + pos + 12);
}

static void forget_machine() {
        machine_port = 0;
        machine_pid = 0;
        machine_ours = false;
        machine_name.clear();
}

/* Stops the machine and waits for its process to end. */
static std::string stop_machine(int wait_ms) {
        Json result;
        std::string error;
        if (!call_machine_tool("stop", Json::object(), result, error)) {
                forget_machine();
                return "The machine did not answer (" + error + "); it may have stopped already.";
        }
        uint32_t start = mcp_now_ms();
        while (machine_pid > 0 && process_alive(machine_pid) && (int)(mcp_now_ms() - start) < wait_ms)
                mcp_sleep_ms(100);
        bool ended = machine_pid <= 0 || !process_alive(machine_pid);
        std::string name = machine_name;
        forget_machine();
        return ended ? "Machine " + name + " stopped: CMOS and configuration saved, disk images closed."
                     : "Asked machine " + name + " to stop, but its process was still running after " +
                               std::to_string(wait_ms / 1000) + " s.";
}

/* ---- Launcher tools ---- */

static std::vector<std::string> machine_names() {
        std::vector<std::string> names;
        std::string dir = configs_path;
#ifdef _WIN32
        WIN32_FIND_DATAA found;
        HANDLE h = FindFirstFileA((dir + "*.cfg").c_str(), &found);
        if (h != INVALID_HANDLE_VALUE) {
                do {
                        std::string n = found.cFileName;
                        names.push_back(n.substr(0, n.size() - 4));
                } while (FindNextFileA(h, &found));
                FindClose(h);
        }
#else
        DIR *d = opendir(dir.c_str());
        if (d) {
                struct dirent *e;
                while ((e = readdir(d))) {
                        std::string n = e->d_name;
                        if (n.size() > 4 && n.substr(n.size() - 4) == ".cfg")
                                names.push_back(n.substr(0, n.size() - 4));
                }
                closedir(d);
        }
#endif
        std::sort(names.begin(), names.end());
        return names;
}

static Json tool_list_machines(const Json &args) {
        std::vector<std::string> names = machine_names();
        std::string out = "Machines in " + std::string(configs_path) + ":\n";
        for (const std::string &n : names)
                out += "  " + n + (n == machine_name && machine_port ? "  (driven now)" : "") + "\n";
        if (names.empty())
                out += "  (none)\n";
        return mcp_text_result(out);
}

static std::string log_tail_of(const std::string &name) {
        std::string path = std::string(logs_path) + name + ".log";
        FILE *f = fopen(path.c_str(), "rb");
        if (!f)
                return "";
        fseek(f, 0, SEEK_END);
        long size = ftell(f);
        long start = size > 2000 ? size - 2000 : 0;
        fseek(f, start, SEEK_SET);
        std::string data(size - start, 0);
        data.resize(fread(&data[0], 1, data.size(), f));
        fclose(f);
        return "\nEnd of " + path + ":\n" + data;
}

static Json tool_start_machine(const Json &args) {
        std::string name = args["name"].as_string();
        if (name.empty())
                return mcp_error_result("name is required (see list_machines).");
        if (machine_port) {
                if (machine_pid > 0 && !process_alive(machine_pid))
                        forget_machine();
                else
                        return mcp_error_result("Machine " + machine_name + " is being driven: stop it (or detach) first.");
        }
        std::string cfg = std::string(configs_path) + name + ".cfg";
        FILE *f = fopen(cfg.c_str(), "rb");
        if (!f)
                return mcp_error_result("No machine called " + name + " (" + cfg + "). See list_machines.");
        fclose(f);

        int port = net_free_port();
        if (!port)
                return mcp_error_result("No free TCP port on 127.0.0.1.");
        std::vector<std::string> argv = {exe_path(), "--config", cfg};
        if (!data_dir.empty()) {
                argv.push_back("--data-dir");
                argv.push_back(data_dir);
        }
        if (args["paused"].as_bool())
                argv.push_back("--mcp-paused");
        argv.push_back("--mcp-port");
        argv.push_back(std::to_string(port));

        std::string error;
        long pid = spawn_machine(argv, args["show_on_desktop"].as_bool(), error);
        if (!pid)
                return mcp_error_result("Could not start " + name + ": " + error);

        machine_port = port;
        machine_name = name;
        machine_ours = true;
        machine_pid = pid > 0 ? pid : 0;

        /* Wait for its server, then for the emulation to run. */
        uint32_t start = mcp_now_ms();
        int timeout = (int)args["timeout_ms"].as_int(60000);
        while (true) {
                Json result;
                if (call_machine_tool("status", Json::object(), result, error)) {
                        std::string text = result_text(result);
                        if (text.find("State: not running") == std::string::npos) {
                                if (!machine_pid)
                                        machine_pid = machine_pid_from_status();
                                return mcp_text_result("Started " + name + " (port " + std::to_string(port) + ").\n" + text);
                        }
                }
                if ((machine_pid > 0 && !process_alive(machine_pid)) || (int)(mcp_now_ms() - start) > timeout) {
                        bool ended = machine_pid > 0 && !process_alive(machine_pid);
                        forget_machine();
                        return mcp_error_result(std::string(ended ? "The machine process ended while starting."
                                                                  : "The machine did not start in time.") +
                                                log_tail_of(name));
                }
                mcp_sleep_ms(250);
        }
}

static Json tool_attach(const Json &args) {
        int port = (int)args["port"].as_int(0);
        if (port <= 0 || port > 65535)
                return mcp_error_result("port is required: the --mcp-port of a running machine.");
        if (machine_port)
                return mcp_error_result("Machine " + machine_name + " is being driven: stop it (or detach) first.");
        machine_port = port;
        Json result;
        std::string error;
        if (!call_machine_tool("status", Json::object(), result, error)) {
                machine_port = 0;
                return mcp_error_result("No machine answers on port " + std::to_string(port) + ": " + error);
        }
        std::string text = result_text(result);
        size_t pos = text.find("Machine: ");
        machine_name = pos == std::string::npos ? "?" : text.substr(pos + 9, text.find('\n', pos) - pos - 9);
        machine_pid = machine_pid_from_status();
        machine_ours = false;
        return mcp_text_result("Attached to the machine on port " + std::to_string(port) + ".\n" + text);
}

static Json tool_detach(const Json &args) {
        if (!machine_port)
                return mcp_error_result("No machine is being driven.");
        std::string name = machine_name;
        forget_machine();
        return mcp_text_result("Detached from " + name + "; it keeps running.");
}

static const McpTool launcher_tools[] = {
        {"list_machines", "The machines (configurations) there are, by name.", "{\"type\":\"object\",\"properties\":{}}",
         tool_list_machines},
        {"start_machine",
         "Starts a machine in its own process and drives it with the other tools. Waits until it runs. Only one machine at a "
         "time.",
         "{\"type\":\"object\",\"properties\":{\"name\":{\"type\":\"string\",\"description\":\"From list_machines.\"},\"paused\":{"
         "\"type\":\"boolean\",\"description\":\"Start paused, before the first instruction runs (use run_for or resume).\"},"
         "\"show_on_desktop\":{\"type\":\"boolean\",\"description\":\"Windows: start it in the session of the user at the desktop, "
         "so the window shows there even when this client runs elsewhere (over SSH).\"},\"timeout_ms\":{\"type\":\"integer\"}},"
         "\"required\":[\"name\"]}",
         tool_start_machine},
        {"attach", "Drives a machine that is already running with --mcp-port.",
         "{\"type\":\"object\",\"properties\":{\"port\":{\"type\":\"integer\"}},\"required\":[\"port\"]}", tool_attach},
        {"detach", "Stops driving the machine, leaving it running.", "{\"type\":\"object\",\"properties\":{}}", tool_detach},
};

static const int launcher_tool_count = sizeof(launcher_tools) / sizeof(launcher_tools[0]);

/* ---- The protocol ---- */

static std::string launcher_handle(const std::string &text) {
        Json msg;
        std::string err;
        if (!Json::parse(text, msg, &err))
                return mcp_rpc_error(Json(), -32700, "Parse error: " + err);
        const Json &id = msg["id"];
        const std::string &method = msg["method"].as_string();
        bool notification = !msg.has("id");

        if (method == "initialize")
                return mcp_rpc_result(id, mcp_initialize_result(msg["params"], (std::string(launcher_instructions) + mcp_usage_tips).c_str()));
        if (notification)
                return "";
        if (method == "ping")
                return mcp_rpc_result(id, Json::object());
        if (method == "tools/list") {
                Json tools = Json::array(), r = Json::object();
                for (int i = 0; i < launcher_tool_count; i++)
                        tools.push(mcp_tool_descriptor(launcher_tools[i]));
                for (int i = 0; i < mcp_machine_tool_count; i++)
                        tools.push(mcp_tool_descriptor(mcp_machine_tools[i]));
                r.set("tools", tools);
                return mcp_rpc_result(id, r);
        }
        if (method == "tools/call") {
                const std::string &name = msg["params"]["name"].as_string();
                Json args = msg["params"]["arguments"];
                if (!args.is_object())
                        args = Json::object();
                for (int i = 0; i < launcher_tool_count; i++)
                        if (name == launcher_tools[i].name)
                                return mcp_rpc_result(id, launcher_tools[i].run(args));
                for (int i = 0; i < mcp_machine_tool_count; i++) {
                        if (name != mcp_machine_tools[i].name)
                                continue;
                        if (!machine_port)
                                return mcp_rpc_result(id, mcp_error_result("No machine is running: call start_machine first (see "
                                                                           "list_machines)."));
                        if (name == "stop")
                                return mcp_rpc_result(id, mcp_text_result(stop_machine(30000)));
                        Json result;
                        if (!call_machine_tool(name.c_str(), args, result, err)) {
                                if (machine_pid > 0 && !process_alive(machine_pid)) {
                                        std::string gone = machine_name;
                                        forget_machine();
                                        return mcp_rpc_result(id, mcp_error_result("Machine " + gone + " has ended." +
                                                                                   log_tail_of(gone)));
                                }
                                return mcp_rpc_result(id, mcp_error_result("The machine did not answer: " + err));
                        }
                        return mcp_rpc_result(id, result);
                }
                return mcp_rpc_error(id, -32602, "Unknown tool: " + name);
        }
        return mcp_rpc_error(id, -32601, "Method not found: " + method);
}

int mcp_launcher_main(int argc, char **argv) {
        mcp_stdio_take();
        for (int i = 1; i + 1 < argc; i++)
                if (!strcmp(argv[i], "--data-dir")) {
                        data_dir = argv[i + 1];
                        set_pcem_path_override(argv[i + 1]);
                }
        paths_init();
        net_init();
        fprintf(stderr, "MetaPC MCP launcher: machines in %s\n", configs_path);

        std::string line;
        while (mcp_stdio_read_line(line)) {
                if (line.empty())
                        continue;
                std::string answer = launcher_handle(line);
                if (!answer.empty())
                        mcp_stdio_write_line(answer);
        }
        if (machine_port && machine_ours)
                fprintf(stderr, "MetaPC MCP launcher: %s\n", stop_machine(30000).c_str());
        return 0;
}
