/* MCP server: sockets on 127.0.0.1, and just enough HTTP/1.1 for MCP's Streamable HTTP transport
   (one POST per JSON-RPC message, answered with a JSON body). */
#ifndef _MCP_NET_H_
#define _MCP_NET_H_

#include <stdint.h>
#include <map>
#include <string>

typedef intptr_t mcp_socket_t;
#define MCP_BAD_SOCKET ((mcp_socket_t)-1)

bool net_init();
/* Listens on 127.0.0.1:port. */
mcp_socket_t net_listen(int port);
mcp_socket_t net_accept(mcp_socket_t listener);
void net_close(mcp_socket_t s);
/* A port that is free now on 127.0.0.1, or 0. */
int net_free_port();

struct HttpRequest {
        std::string method, path;
        std::map<std::string, std::string> headers; /* names in lower case */
        std::string body;
};
bool net_http_read_request(mcp_socket_t s, HttpRequest &req);
void net_http_write_response(mcp_socket_t s, int status, const char *reason, const char *content_type, const std::string &body,
                             const char *extra_headers = "");

/* POSTs body to http://127.0.0.1:port/mcp. True with the HTTP status and body; false (and why) if
   the server could not be reached. */
bool net_http_post(int port, const std::string &body, int &status, std::string &response, std::string &error);

#endif /* _MCP_NET_H_ */
