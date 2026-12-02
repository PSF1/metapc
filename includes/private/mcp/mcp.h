/* MetaPC - MCP server: lets an agent (an MCP client) drive an emulated machine. See src/mcp/. */
#ifndef _MCP_H_
#define _MCP_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Called first thing in main(). With --mcp and no --config this process is the MCP launcher: it
   runs it and returns 1, with the exit code in *exit_code. Otherwise it notes --mcp / --mcp-port
   (and, for --mcp, takes stdin and stdout for the protocol) and returns 0. */
int mcp_early_main(int argc, char **argv, int *exit_code);

/* True if this machine is driven by an MCP client (--mcp or --mcp-port). */
int mcp_active(void);

/* Starts the server threads, if asked for. Called once the emulator is set up. */
void mcp_start(void);

/* Emulation thread hooks (see mainthread() in sdl2-emu.c). */
void mcp_emu_poll(void);         /* every loop, running or paused: runs the calls queued by the server */
void mcp_emu_tick(void);         /* after each runpc() (10 ms of emulated time) */
void mcp_emu_thread_exit(void);  /* the emulation thread is ending */

/* Keys pressed by the MCP client, ORed into pcem_key[] by keyboard_poll_host(). */
extern uint8_t mcp_key_state[272];

/* Mouse movement and buttons from the MCP client, added by mouse_poll_host(). */
extern int mcp_mouse_dx, mcp_mouse_dy, mcp_mouse_dz, mcp_mouse_buttons;

#ifdef __cplusplus
}
#endif

#endif /* _MCP_H_ */
