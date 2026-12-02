/*
  Unit tests for the MCP server's own pieces (src/mcp/): the JSON value and
  the loopback HTTP used between the launcher and a machine. Driving a real
  machine needs ROMs: see boot_test.py.
*/
#include <stdio.h>
#include <string.h>
#include <string>
#include <thread>

#include "mcp-json.h"
#include "mcp-net.h"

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

int main() {
        test_json();
        test_http();
        if (failures) {
                fprintf(stderr, "%d check(s) failed\n", failures);
                return 1;
        }
        printf("MCP tests passed\n");
        return 0;
}
