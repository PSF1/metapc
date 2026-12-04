/* MCP server: the tools that look at and use the machine's own windows (the settings dialog,
   message boxes, file dialogs), in src/wx-ui/wx-mcp-ui.cc. They run in the server's threads and
   reach the interface's thread themselves. */
#ifndef _MCP_UI_H_
#define _MCP_UI_H_

#include "mcp-json.h"

Json mcp_ui_windows(const Json &args);
Json mcp_ui_tree(const Json &args);
Json mcp_ui_screenshot(const Json &args);
Json mcp_ui_act(const Json &args);

#endif /* _MCP_UI_H_ */
