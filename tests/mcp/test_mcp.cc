/*
  Unit tests for the MCP server's own pieces (src/mcp/): the JSON value,
  the loopback HTTP used between the launcher and a machine, and the log of
  watched port accesses. Driving a real machine: see boot_test.py and
  tests/machine/port_watch.py.
*/
#include <stdio.h>
#include <string.h>
#include <string>
#include <thread>
#include <vector>

#include "mcp-json.h"
#include "mcp-net.h"
#include "mcp-portlog.h"
#include "mcp-portlog-text.h"

static int failures = 0;

#define CHECK(cond)                                                                                                              \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond);                                 \
                        failures++;                                                                                              \
                }                                                                                                                \
        } while (0)

static void test_json() {
        Json j;
        std::string err;

        CHECK(Json::parse("{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"send_keys\","
                          "\"arguments\":{\"keys\":[\"Ctrl+Alt+Del\",\"F1\"],\"wait\":false,\"hold_ms\":50.5}}}",
                          j, &err));
        CHECK(j["id"].as_int() == 7);
        CHECK(j["method"].as_string() == "tools/call");
        const Json &args = j["params"]["arguments"];
        CHECK(args["keys"].size() == 2);
        CHECK(args["keys"][1].as_string() == "F1");
        CHECK(args["wait"].is_bool() && !args["wait"].as_bool(true));
        CHECK(args["hold_ms"].as_number() == 50.5);
        CHECK(args["missing"].is_null());
        CHECK(args["missing"]["deeper"].is_null());
        CHECK(!j.has("result") && j.has("params"));

        /* Escapes, \u (with a surrogate pair), and back. */
        CHECK(Json::parse("\"a\\\"b\\\\c\\n\\t\\u00e9\\ud83d\\ude00\"", j, &err));
        CHECK(j.as_string() == "a\"b\\c\n\t\xc3\xa9\xf0\x9f\x98\x80");
        CHECK(j.dump() == "\"a\\\"b\\\\c\\n\\t\xc3\xa9\xf0\x9f\x98\x80\"");
        CHECK(Json(std::string("\x01")).dump() == "\"\\u0001\"");

        /* Numbers: whole ones without a decimal point. */
        CHECK(Json(42).dump() == "42");
        CHECK(Json(-3).dump() == "-3");
        CHECK(Json(0.25).dump() == "0.25");
        CHECK(Json((int64_t)4294967296LL).dump() == "4294967296");

        /* Building, and setting a member twice. */
        Json o = Json::object();
        o.set("a", 1);
        o.set("b", Json::array());
        o.set("a", "x");
        CHECK(o.dump() == "{\"a\":\"x\",\"b\":[]}");
        Json a = Json::array();
        a.push(true);
        a.push(Json());
        CHECK(a.dump() == "[true,null]");

        /* Round trip. */
        std::string text = "{\"x\":[1,2,{\"y\":null}],\"z\":\"\"}";
        CHECK(Json::parse(text, j, &err) && j.dump() == text);

        /* Bad input. */
        const char *bad[] = {"", "{", "[1,]", "{\"a\" 1}", "tru", "\"open", "1 2", "{\"a\":1,}", "\"\\x\"", "-"};
        for (const char *b : bad) {
                if (Json::parse(b, j, &err)) {
                        fprintf(stderr, "parsed bad JSON: %s\n", b);
                        failures++;
                }
        }
        std::string deep(100, '[');
        CHECK(!Json::parse(deep, j, &err));
}

static void serve(mcp_socket_t listener, int requests) {
        for (int i = 0; i < requests; i++) {
                mcp_socket_t s = net_accept(listener);
                HttpRequest req;
                if (net_http_read_request(s, req)) {
                        if (req.method == "POST" && req.path == "/mcp")
                                net_http_write_response(s, 200, "OK", "application/json", "{\"echo\":" + req.body + "}");
                        else
                                net_http_write_response(s, 405, "Method Not Allowed", "text/plain", "no\n");
                }
                net_close(s);
        }
}

static void test_http() {
        CHECK(net_init());
        int port = net_free_port();
        CHECK(port > 0);
        mcp_socket_t listener = net_listen(port);
        CHECK(listener != MCP_BAD_SOCKET);
        if (listener == MCP_BAD_SOCKET)
                return;
        std::thread server(serve, listener, 2);

        int status = 0;
        std::string body, err;
        CHECK(net_http_post(port, "[1,2,3]", status, body, err));
        CHECK(status == 200);
        CHECK(body == "{\"echo\":[1,2,3]}");

        /* A body bigger than one read. */
        std::string big = "\"" + std::string(300000, 'x') + "\"";
        CHECK(net_http_post(port, big, status, body, err));
        CHECK(status == 200 && body.size() == big.size() + 9);

        server.join();
        net_close(listener);

        /* Nobody listening: an error, not a hang. */
        CHECK(!net_http_post(port, "{}", status, body, err));
        CHECK(!err.empty());
}

static mcp_port_access_t make_access(uint16_t port, int width, int out, uint32_t val) {
        mcp_port_access_t a;
        memset(&a, 0, sizeof(a));
        a.port = port;
        a.width = (uint8_t)width;
        a.out = (uint8_t)out;
        a.val = val;
        a.code_seg = 0x1000;
        a.ip = val; /* to tell them apart */
        return a;
}

static void record(uint16_t port, int width, int out, uint32_t val) {
        mcp_port_access_t a = make_access(port, width, out, val);
        mcp_portlog_record(&a);
}

static std::string describe() {
        char buf[256];
        mcp_portlog_describe(buf, sizeof(buf));
        return buf;
}

static void test_portlog() {
        mcp_port_access_t got[16];
        uint64_t dropped = 99;

        mcp_portlog_unwatch_all();
        mcp_portlog_set_size(8);
        CHECK(!mcp_portlog_watching());
        CHECK(describe() == "none");

        /* Nothing watched: nothing recorded. */
        record(0x60, 8, 0, 1);
        CHECK(mcp_portlog_count() == 0);

        /* Ranges and directions. */
        mcp_portlog_watch(0x60, 0x64, MCP_PORTLOG_BOTH);
        mcp_portlog_watch(0x3f8, 0x3ff, MCP_PORTLOG_OUT);
        mcp_portlog_watch(0x80, 0x80, MCP_PORTLOG_IN);
        CHECK(mcp_portlog_watching());
        CHECK(describe() == "0060-0064 in/out, 0080 in, 03F8-03FF out");
        CHECK(mcp_portlog_watched(0x64, 8, MCP_PORTLOG_IN));
        CHECK(!mcp_portlog_watched(0x65, 8, MCP_PORTLOG_IN));
        CHECK(mcp_portlog_watched(0x3f8, 8, MCP_PORTLOG_OUT));
        CHECK(!mcp_portlog_watched(0x3f8, 8, MCP_PORTLOG_IN));
        /* A wide access is watched if any byte it covers is. */
        CHECK(mcp_portlog_watched(0x3f6, 32, MCP_PORTLOG_OUT));
        CHECK(!mcp_portlog_watched(0x3f6, 16, MCP_PORTLOG_OUT));
        CHECK(mcp_portlog_watched(0xffff, 16, MCP_PORTLOG_IN) == 0);

        /* In order, with what was given; unwatched accesses left out. */
        record(0x60, 8, 1, 0x11);
        record(0x3f8, 8, 0, 0x22); /* in from an out-only port */
        record(0x3f8, 8, 1, 0x33);
        record(0x64, 16, 0, 0x4455);
        record(0x80, 8, 1, 0x66); /* out to an in-only port */
        record(0x80, 8, 0, 0x77);
        CHECK(mcp_portlog_count() == 4);
        int n = mcp_portlog_take(got, 2, &dropped);
        CHECK(n == 2 && dropped == 0);
        CHECK(got[0].port == 0x60 && got[0].out == 1 && got[0].val == 0x11 && got[0].code_seg == 0x1000 && got[0].ip == 0x11);
        CHECK(got[1].port == 0x3f8 && got[1].val == 0x33);
        CHECK(got[1].seq == got[0].seq + 1);
        n = mcp_portlog_take(got, 16, &dropped);
        CHECK(n == 2 && dropped == 0);
        CHECK(got[0].port == 0x64 && got[0].width == 16 && got[0].val == 0x4455 && !got[0].out);
        CHECK(got[1].port == 0x80 && got[1].val == 0x77);
        CHECK(mcp_portlog_take(got, 16, &dropped) == 0);

        /* Full: the first ones stay, the rest are counted. */
        for (uint32_t i = 0; i < 11; i++)
                record(0x61, 8, 1, i);
        CHECK(mcp_portlog_count() == 8);
        n = mcp_portlog_take(got, 3, &dropped);
        CHECK(n == 3 && dropped == 3 && got[0].val == 0 && got[2].val == 2);
        n = mcp_portlog_take(got, 16, &dropped);
        CHECK(n == 5 && dropped == 3 && got[4].val == 7);
        /* The log emptied: the count starts again, and the next access shows the gap in seq. */
        uint64_t last = got[4].seq;
        record(0x61, 8, 1, 100);
        n = mcp_portlog_take(got, 16, &dropped);
        CHECK(n == 1 && dropped == 0 && got[0].seq == last + 4);

        /* The ring goes round. */
        for (int round = 0; round < 3; round++) {
                for (uint32_t i = 0; i < 6; i++)
                        record(0x62, 8, 1, round * 10 + i);
                n = mcp_portlog_take(got, 16, &dropped);
                CHECK(n == 6 && dropped == 0 && got[0].val == (uint32_t)round * 10 && got[5].val == (uint32_t)round * 10 + 5);
        }

        /* Unwatching part of a range. */
        mcp_portlog_unwatch(0x62, 0x63, MCP_PORTLOG_BOTH);
        mcp_portlog_unwatch(0x3f8, 0x3ff, MCP_PORTLOG_IN); /* not watched that way: no change */
        CHECK(describe() == "0060-0061 in/out, 0064 in/out, 0080 in, 03F8-03FF out");
        mcp_portlog_unwatch(0x60, 0x64, MCP_PORTLOG_OUT);
        CHECK(describe() == "0060-0061 in, 0064 in, 0080 in, 03F8-03FF out");
        mcp_portlog_unwatch(0, 0xffff, MCP_PORTLOG_BOTH);
        CHECK(!mcp_portlog_watching() && describe() == "none");

        /* The last port, and a new size empties the log. */
        mcp_portlog_watch(0xfffe, 0xffff, MCP_PORTLOG_IN);
        CHECK(describe() == "FFFE-FFFF in");
        record(0xffff, 8, 0, 1);
        CHECK(mcp_portlog_count() == 1);
        mcp_portlog_set_size(0);
        CHECK(mcp_portlog_size() == 1 && mcp_portlog_count() == 0);
        record(0xffff, 8, 0, 1);
        record(0xffff, 8, 0, 2);
        CHECK(mcp_portlog_take(got, 16, &dropped) == 1 && dropped == 1);
        mcp_portlog_set_size(MCP_PORTLOG_MAX_SIZE + 1);
        CHECK(mcp_portlog_size() == MCP_PORTLOG_MAX_SIZE);
        record(0xffff, 8, 0, 3);
        mcp_portlog_clear();
        CHECK(mcp_portlog_count() == 0);
        mcp_portlog_unwatch_all();
        mcp_portlog_set_size(MCP_PORTLOG_DEFAULT_SIZE);
}

/* read_port_log on a full log, asking for all of it: no answer is larger than a client takes (issue #63),
   and each call goes on where the last one stopped. */
static void test_portlog_answers(bool json) {
        const size_t most_bytes = 2 * 1024 * 1024;
        std::vector<mcp_port_access_t> got(MCP_PORTLOG_MAX_SIZE);
        uint64_t dropped, next = 0;
        size_t largest = 0;
        int taken = 0, calls = 0;

        mcp_portlog_set_size(MCP_PORTLOG_MAX_SIZE);
        mcp_portlog_watch(0xfffc, 0xffff, MCP_PORTLOG_BOTH);
        for (int i = 0; i < MCP_PORTLOG_MAX_SIZE + 5; i++) {
                /* The longest values: what an access takes in the answer depends on them. */
                mcp_port_access_t a = make_access(0xfffc, 32, 1, 0xffffffff);
                a.code_seg = 0xffff;
                a.cpu = 1;
                a.time_us = 86400e6 + i / 3.0;
                mcp_portlog_record(&a);
        }
        while (mcp_portlog_count() && calls < MCP_PORTLOG_MAX_SIZE) {
                int n = mcp_portlog_take(got.data(), (int)got.size(), &dropped);
                std::string text = mcp_portlog_text(got.data(), n, dropped, mcp_portlog_count(), 86401e6, describe(), json);
                std::string line = Json(text).dump(); /* as it travels: a string inside the answer's JSON */

                if (line.size() > largest)
                        largest = line.size();
                CHECK(n > 0 && dropped == 5);
                CHECK(calls == 0 || got[0].seq == next);
                CHECK(got[n - 1].seq == got[0].seq + n - 1);
                if (json) {
                        Json j;
                        CHECK(Json::parse(text, j));
                        CHECK(j["accesses"].size() == (size_t)n && j["left"].as_int() == mcp_portlog_count());
                }
                next = got[n - 1].seq + 1;
                taken += n;
                calls++;
        }
        CHECK(taken == MCP_PORTLOG_MAX_SIZE);
        CHECK(largest <= most_bytes);
        fprintf(stdout, "read_port_log, %s: %d calls, the largest answer %u bytes\n", json ? "json" : "text", calls,
                (unsigned)largest);
        mcp_portlog_unwatch_all();
        mcp_portlog_set_size(MCP_PORTLOG_DEFAULT_SIZE);
}

int main() {
        test_json();
        test_http();
        test_portlog();
        test_portlog_answers(false);
        test_portlog_answers(true);
        if (failures) {
                fprintf(stderr, "%d check(s) failed\n", failures);
                return 1;
        }
        printf("MCP tests passed\n");
        return 0;
}
