/*
  MCP server: sockets and a minimal HTTP/1.1, enough for MCP's Streamable
  HTTP transport between the launcher and a machine, or an MCP client that
  connects to a machine started with --mcp-port. Only 127.0.0.1 is used.
*/
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef int socklen_t;
#define CLOSESOCKET closesocket
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#define CLOSESOCKET close
#endif

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp-net.h"

#define HTTP_MAX_BODY (64 * 1024 * 1024)

bool net_init() {
#ifdef _WIN32
        static bool done = false;
        if (!done) {
                WSADATA wsa;
                if (WSAStartup(MAKEWORD(2, 2), &wsa))
                        return false;
                done = true;
        }
#endif
        return true;
}

static void loopback(struct sockaddr_in &addr, int port) {
        memset(&addr, 0, sizeof(addr));
        addr.sin_family = AF_INET;
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        addr.sin_port = htons((uint16_t)port);
}

mcp_socket_t net_listen(int port) {
        struct sockaddr_in addr;
        if (!net_init())
                return MCP_BAD_SOCKET;
        mcp_socket_t s = (mcp_socket_t)socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == MCP_BAD_SOCKET)
                return MCP_BAD_SOCKET;
#ifndef _WIN32
        int one = 1;
        setsockopt((int)s, SOL_SOCKET, SO_REUSEADDR, (const char *)&one, sizeof(one));
#endif
        loopback(addr, port);
        if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) || listen(s, 8)) {
                CLOSESOCKET(s);
                return MCP_BAD_SOCKET;
        }
        return s;
}

mcp_socket_t net_accept(mcp_socket_t listener) {
        mcp_socket_t s = (mcp_socket_t)accept(listener, NULL, NULL);
        return s;
}

void net_close(mcp_socket_t s) {
        if (s != MCP_BAD_SOCKET)
                CLOSESOCKET(s);
}

int net_free_port() {
        struct sockaddr_in addr;
        socklen_t len = sizeof(addr);
        mcp_socket_t s = net_listen(0);
        if (s == MCP_BAD_SOCKET)
                return 0;
        int port = 0;
        if (!getsockname(s, (struct sockaddr *)&addr, &len))
                port = ntohs(addr.sin_port);
        net_close(s);
        return port;
}

static bool send_all(mcp_socket_t s, const char *data, size_t len) {
        while (len) {
                int n = send(s, data, len > 1 << 20 ? 1 << 20 : (int)len, 0);
                if (n <= 0)
                        return false;
                data += n;
                len -= n;
        }
        return true;
}

/* Reads the head (up to the blank line) and as much of the body as came with it. */
static bool read_head(mcp_socket_t s, std::string &head, std::string &rest) {
        std::string buf;
        char tmp[4096];
        while (true) {
                size_t pos = buf.find("\r\n\r\n");
                if (pos != std::string::npos) {
                        head = buf.substr(0, pos);
                        rest = buf.substr(pos + 4);
                        return true;
                }
                if (buf.size() > 64 * 1024)
                        return false;
                int n = recv(s, tmp, sizeof(tmp), 0);
                if (n <= 0)
                        return false;
                buf.append(tmp, n);
        }
}

static void parse_headers(const std::string &head, std::string &first_line, std::map<std::string, std::string> &headers) {
        size_t pos = 0;
        bool first = true;
        while (pos <= head.size()) {
                size_t eol = head.find("\r\n", pos);
                if (eol == std::string::npos)
                        eol = head.size();
                std::string line = head.substr(pos, eol - pos);
                pos = eol + 2;
                if (first) {
                        first_line = line;
                        first = false;
                        continue;
                }
                size_t colon = line.find(':');
                if (colon == std::string::npos)
                        continue;
                std::string name = line.substr(0, colon), value = line.substr(colon + 1);
                for (auto &c : name)
                        c = tolower((unsigned char)c);
                while (!value.empty() && (value[0] == ' ' || value[0] == '\t'))
                        value.erase(0, 1);
                while (!value.empty() && (value.back() == ' ' || value.back() == '\t'))
                        value.pop_back();
                headers[name] = value;
        }
}

static bool read_body(mcp_socket_t s, const std::map<std::string, std::string> &headers, std::string &body, bool until_close) {
        auto it = headers.find("content-length");
        char tmp[65536];
        if (it == headers.end()) {
                if (!until_close)
                        return true;
                while (true) {
                        int n = recv(s, tmp, sizeof(tmp), 0);
                        if (n <= 0)
                                return true;
                        body.append(tmp, n);
                        if (body.size() > HTTP_MAX_BODY)
                                return false;
                }
        }
        size_t len = strtoul(it->second.c_str(), NULL, 10);
        if (len > HTTP_MAX_BODY)
                return false;
        while (body.size() < len) {
                int n = recv(s, tmp, sizeof(tmp), 0);
                if (n <= 0)
                        return false;
                body.append(tmp, n);
        }
        body.resize(len);
        return true;
}

bool net_http_read_request(mcp_socket_t s, HttpRequest &req) {
        std::string head, first;
        if (!read_head(s, head, req.body))
                return false;
        parse_headers(head, first, req.headers);
        size_t sp1 = first.find(' '), sp2 = first.find(' ', sp1 + 1);
        if (sp1 == std::string::npos || sp2 == std::string::npos)
                return false;
        req.method = first.substr(0, sp1);
        req.path = first.substr(sp1 + 1, sp2 - sp1 - 1);
        return read_body(s, req.headers, req.body, false);
}

void net_http_write_response(mcp_socket_t s, int status, const char *reason, const char *content_type, const std::string &body,
                             const char *extra_headers) {
        char head[512];
        snprintf(head, sizeof(head),
                 "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n%s\r\n", status, reason,
                 content_type, (unsigned)body.size(), extra_headers);
        if (send_all(s, head, strlen(head)))
                send_all(s, body.data(), body.size());
}

bool net_http_post(int port, const std::string &body, int &status, std::string &response, std::string &error) {
        struct sockaddr_in addr;
        if (!net_init()) {
                error = "sockets are not available";
                return false;
        }
        mcp_socket_t s = (mcp_socket_t)socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (s == MCP_BAD_SOCKET) {
                error = "cannot create a socket";
                return false;
        }
        loopback(addr, port);
        if (connect(s, (struct sockaddr *)&addr, sizeof(addr))) {
                CLOSESOCKET(s);
                error = "cannot connect to 127.0.0.1:" + std::to_string(port);
                return false;
        }
        char head[256];
        snprintf(head, sizeof(head),
                 "POST /mcp HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nContent-Type: application/json\r\n"
                 "Accept: application/json, text/event-stream\r\nContent-Length: %u\r\nConnection: close\r\n\r\n",
                 port, (unsigned)body.size());
        if (!send_all(s, head, strlen(head)) || !send_all(s, body.data(), body.size())) {
                CLOSESOCKET(s);
                error = "the machine closed the connection";
                return false;
        }
        std::string rhead, first;
        std::map<std::string, std::string> headers;
        response.clear();
        if (!read_head(s, rhead, response)) {
                CLOSESOCKET(s);
                error = "no answer from the machine (it may have stopped)";
                return false;
        }
        parse_headers(rhead, first, headers);
        size_t sp = first.find(' ');
        status = sp == std::string::npos ? 0 : atoi(first.c_str() + sp + 1);
        bool ok = read_body(s, headers, response, true);
        CLOSESOCKET(s);
        if (!ok)
                error = "the answer from the machine was cut short";
        return ok;
}
