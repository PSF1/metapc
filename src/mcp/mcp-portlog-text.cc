/*
  MCP server: the answer of read_port_log, as text or as JSON. Apart from
  mcp-tools.cc so that the unit test can measure it without a machine.
*/
#include <stdio.h>

#include "mcp-json.h"
#include "mcp-portlog-text.h"

static std::string as_json(const mcp_port_access_t *got, int n, uint64_t dropped, int left, double now_us,
                           const std::string &watched) {
        Json list = Json::array();
        for (int i = 0; i < n; i++) {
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
        r.set("dropped", (int64_t)dropped);
        r.set("left", left);
        r.set("now_us", now_us);
        r.set("watching", watched);
        return r.dump();
}

std::string mcp_portlog_text(const mcp_port_access_t *got, int n, uint64_t dropped, int left, double now_us,
                             const std::string &watched, bool json) {
        char buf[256];
        bool smp = false;

        if (json)
                return as_json(got, n, dropped, left, now_us, watched);
        for (int i = 0; i < n; i++)
                smp = smp || got[i].cpu;
        std::string out = std::to_string(n) + " access(es)";
        if (left)
                out += ", " + std::to_string(left) + " more in the log";
        if (dropped)
                out += ", " + std::to_string(dropped) + " dropped after the last one kept (the log was full)";
        snprintf(buf, sizeof(buf), ". Emulated time now %.3f us. Watching: ", now_us);
        out += buf + watched + ".\n";
        for (int i = 0; i < n; i++) {
                const mcp_port_access_t &a = got[i];
                snprintf(buf, sizeof(buf), "#%llu %.3f us ", (unsigned long long)a.seq, a.time_us);
                out += buf;
                if (smp)
                        out += "CPU " + std::to_string(a.cpu) + " ";
                snprintf(buf, sizeof(buf), "%04X:%0*X %-3s %04X %2d-bit %0*X\n", a.code_seg, a.ip > 0xffff ? 8 : 4, a.ip,
                         a.out ? "out" : "in", a.port, a.width, a.width / 4, a.val);
                out += buf;
        }
        return out;
}
