/* MCP server: the answer of read_port_log (mcp-portlog-text.cc). */
#ifndef _MCP_PORTLOG_TEXT_H_
#define _MCP_PORTLOG_TEXT_H_

#include <string>

#include "mcp-portlog.h"

/* The n accesses taken from the log, as text or as JSON. dropped and left: see mcp_portlog_take() and
   mcp_portlog_count(); now_us is the emulated time, watched what mcp_portlog_describe() said. */
std::string mcp_portlog_text(const mcp_port_access_t *got, int n, uint64_t dropped, int left, double now_us,
                             const std::string &watched, bool json);

#endif /* _MCP_PORTLOG_TEXT_H_ */
