/* MetaPC - MCP server: the I/O port accesses watched by watch_ports, kept until read_port_log takes them
   (src/mcp/mcp-portlog.c). It has no lock: the emulation thread records into it, and the server's
   thread reaches it only through mcp_emu_call(), between two slices. */
#ifndef _MCP_PORTLOG_H_
#define _MCP_PORTLOG_H_

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MCP_PORTLOG_IN 1
#define MCP_PORTLOG_OUT 2
#define MCP_PORTLOG_BOTH (MCP_PORTLOG_IN | MCP_PORTLOG_OUT)

#define MCP_PORTLOG_DEFAULT_SIZE 4096
#define MCP_PORTLOG_MAX_SIZE 262144
/* The most accesses one take gives: about 1.5 MB of JSON. Tens of MB in one answer end the client's
   connection. */
#define MCP_PORTLOG_MAX_TAKE 10000

typedef struct mcp_port_access_t {
        uint64_t seq;   /* counts every access recorded since the log was made, dropped ones too */
        double time_us; /* emulated time */
        uint32_t ip;
        uint32_t val;
        uint16_t code_seg; /* CS (not "cs": x86.h defines that) */
        uint16_t port;
        uint8_t width; /* 8, 16 or 32 */
        uint8_t out;   /* 1 for OUT, 0 for IN */
        uint8_t cpu;   /* the CPU that made it (0 with one CPU) */
} mcp_port_access_t;

/* Watches ports first..last for the directions in dirs (MCP_PORTLOG_IN, _OUT), on top of those watched. */
void mcp_portlog_watch(uint16_t first, uint16_t last, int dirs);
/* Stops watching ports first..last for the directions in dirs. */
void mcp_portlog_unwatch(uint16_t first, uint16_t last, int dirs);
void mcp_portlog_unwatch_all(void);
/* Nonzero if any port is watched. */
int mcp_portlog_watching(void);
/* Nonzero if an access of width bits at port, in direction dir, touches a watched port. */
int mcp_portlog_watched(uint16_t port, int width, int dir);
/* The watched ranges as text ("0060-0064 in/out, 03F8-03FF out"), or "none". */
int mcp_portlog_describe(char *buf, int size);

/* How many accesses the log keeps: 1 to MCP_PORTLOG_MAX_SIZE. A new size empties it. */
void mcp_portlog_set_size(int size);
int mcp_portlog_size(void);
/* Records an access if it touches a watched port. When the log is full the access is dropped (the ones
   recorded first stay) and counted. seq and the dropped count are filled in here. */
void mcp_portlog_record(const mcp_port_access_t *access);
/* Takes up to max accesses, and never more than MCP_PORTLOG_MAX_TAKE, the oldest first, into out;
   returns how many. *dropped gets how many were dropped while the log was full: they all came after the
   last access in the log. The count starts again from 0 once a take empties the log (the next access
   recorded comes after them). */
int mcp_portlog_take(mcp_port_access_t *out, int max, uint64_t *dropped);
/* Accesses in the log, not yet taken. */
int mcp_portlog_count(void);
/* Empties the log and its dropped count. */
void mcp_portlog_clear(void);

#ifdef __cplusplus
}
#endif

#endif /* _MCP_PORTLOG_H_ */
