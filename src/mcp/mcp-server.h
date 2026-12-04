/* MCP server: what the machine server, its tools and the launcher share. */
#ifndef _MCP_SERVER_H_
#define _MCP_SERVER_H_

#include <stdint.h>
#include <string>

#include "mcp-json.h"

#define MCP_SERVER_NAME "metapc"

struct McpTool {
        const char *name;
        const char *description;
        const char *input_schema; /* JSON */
        Json (*run)(const Json &args);
};

/* Advice for the agent, in both servers' instructions. */
extern const char *mcp_usage_tips;

/* The tools of a machine (mcp-tools.cc). */
extern const McpTool mcp_machine_tools[];
extern const int mcp_machine_tool_count;

/* Tool results. */
Json mcp_text_result(const std::string &text);
Json mcp_error_result(const std::string &text);
/* An image of 0x00RRGGBB pixels as PNG, with its size (and saved to path, if not empty). */
Json mcp_png_result(const uint32_t *pixels, int width, int height, const std::string &path);

/* JSON-RPC. */
std::string mcp_rpc_result(const Json &id, const Json &result);
std::string mcp_rpc_error(const Json &id, int code, const std::string &message);
Json mcp_tool_descriptor(const McpTool &tool);
Json mcp_initialize_result(const Json &params, const char *instructions);

/* Standard input and output, kept for the protocol (the C stdout goes to stderr instead, so
   that log lines never get mixed into it). */
void mcp_stdio_take();
bool mcp_stdio_read_line(std::string &line); /* false at the end of the input */
void mcp_stdio_write_line(const std::string &line);

/* The launcher (mcp-launcher.cc): pcem --mcp without --config. */
int mcp_launcher_main(int argc, char **argv);

/* Real time, in ms. */
uint32_t mcp_now_ms();
void mcp_sleep_ms(int ms);

#endif /* _MCP_SERVER_H_ */
