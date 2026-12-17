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
int mcp_emu_idle(int ms);        /* nothing to run: waits up to ms, less if a call comes in; 0: not
                                    driven by MCP, nothing waited */
void mcp_emu_tick(void);         /* after each runpc() (10 ms of emulated time) */
void mcp_emu_thread_exit(void);  /* the emulation thread is ending */

/* Keys pressed by the MCP client, ORed into pcem_key[] by keyboard_poll_host(). */
extern uint8_t mcp_key_state[272];

/* Mouse movement and buttons from the MCP client, added by mouse_poll_host(). */
extern int mcp_mouse_dx, mcp_mouse_dy, mcp_mouse_dz, mcp_mouse_buttons;

/* What the agent is doing, for the machine window's Agent panel (wx-agent.cc). */
enum {
        MCP_ACT_NONE,    /* no tool called yet */
        MCP_ACT_STATUS,  /* status, list_media, log_tail */
        MCP_ACT_LOOK,    /* screenshot, read_text_screen */
        MCP_ACT_WAIT,    /* wait_for_text */
        MCP_ACT_TYPE,    /* send_keys */
        MCP_ACT_MOUSE,   /* mouse_move, mouse_scroll */
        MCP_ACT_CLICK,   /* mouse_click, mouse_button */
        MCP_ACT_RUN,     /* run_for, resume, speed */
        MCP_ACT_PAUSE,   /* pause */
        MCP_ACT_INSPECT, /* read_memory, read_registers, read_port, read_cmos, read_sound */
        MCP_ACT_POKE,    /* write_memory, write_port, write_cmos */
        MCP_ACT_MEDIA,   /* insert/eject floppy and CD-ROM */
        MCP_ACT_RESET,   /* reset */
        MCP_ACT_STOP     /* stop */
};

typedef struct mcp_activity_t {
        int calls;          /* tool calls so far */
        int kind;           /* MCP_ACT_*, of the last call */
        int busy;           /* the call is still running */
        int ok;             /* when done: it worked */
        int found;          /* when done: a wait_for_text that found its text */
        uint32_t started_ms, ended_ms, now_ms; /* real time, same clock */
        int dx, dy;         /* mouse movement asked for */
        int recent_errors;  /* failed calls in the last minute */
        char text[160];     /* what it is doing, in words */
} mcp_activity_t;

void mcp_get_activity(mcp_activity_t *activity);

#ifdef __cplusplus
}
#endif

#endif /* _MCP_H_ */
