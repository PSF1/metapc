/*
  MCP server: the log of watched I/O port accesses (watch_ports,
  read_port_log, unwatch_ports).

  Which ports are watched is a bitmap per direction, a bit per port, so
  checking an access costs a lookup. The accesses go into a ring of a fixed
  size; once it is full, new ones are only counted, so the log always holds
  the accesses in order from the last read, without holes.

  Nothing here locks: the emulation thread records, and the server's thread
  watches, reads and clears only through mcp_emu_call() (mcp-emu.c).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp-portlog.h"

static uint8_t watched_in[0x10000 / 8], watched_out[0x10000 / 8];
static int watched_count; /* ports watched in either direction, both counted */

static mcp_port_access_t *ring;
static int ring_size = MCP_PORTLOG_DEFAULT_SIZE;
static int ring_head, ring_count;
static uint64_t next_seq;
static uint64_t dropped;

static int bit(const uint8_t *map, unsigned port) { return (map[port >> 3] >> (port & 7)) & 1; }

static void set_bits(uint8_t *map, uint16_t first, uint16_t last, int on) {
        unsigned p;
        for (p = first; p <= last; p++) {
                if (bit(map, p) == on)
                        continue;
                if (on)
                        map[p >> 3] |= 1 << (p & 7);
                else
                        map[p >> 3] &= ~(1 << (p & 7));
                watched_count += on ? 1 : -1;
        }
}

void mcp_portlog_watch(uint16_t first, uint16_t last, int dirs) {
        if (first > last)
                return;
        if (dirs & MCP_PORTLOG_IN)
                set_bits(watched_in, first, last, 1);
        if (dirs & MCP_PORTLOG_OUT)
                set_bits(watched_out, first, last, 1);
}

void mcp_portlog_unwatch(uint16_t first, uint16_t last, int dirs) {
        if (first > last)
                return;
        if (dirs & MCP_PORTLOG_IN)
                set_bits(watched_in, first, last, 0);
        if (dirs & MCP_PORTLOG_OUT)
                set_bits(watched_out, first, last, 0);
}

void mcp_portlog_unwatch_all(void) {
        memset(watched_in, 0, sizeof(watched_in));
        memset(watched_out, 0, sizeof(watched_out));
        watched_count = 0;
}

int mcp_portlog_watching(void) { return watched_count != 0; }

int mcp_portlog_watched(uint16_t port, int width, int dir) {
        const uint8_t *map = dir == MCP_PORTLOG_OUT ? watched_out : watched_in;
        int i;
        for (i = 0; i < width / 8; i++)
                if (bit(map, (uint16_t)(port + i)))
                        return 1;
        return 0;
}

static int dirs_of(unsigned port) { return bit(watched_in, port) | (bit(watched_out, port) << 1); }

int mcp_portlog_describe(char *buf, int size) {
        static const char *names[] = {"", "in", "out", "in/out"};
        unsigned p = 0;
        int len = 0;

        buf[0] = 0;
        while (p < 0x10000) {
                unsigned start = p;
                int dirs = dirs_of(p);
                while (p < 0x10000 && dirs_of(p) == dirs)
                        p++;
                if (!dirs)
                        continue;
                if (len < size)
                        len += snprintf(buf + len, size - len, "%s%04X", len ? ", " : "", start);
                if (len < size && p - 1 != start)
                        len += snprintf(buf + len, size - len, "-%04X", p - 1);
                if (len < size)
                        len += snprintf(buf + len, size - len, " %s", names[dirs]);
        }
        if (!len)
                snprintf(buf, size, "none");
        return len;
}

void mcp_portlog_clear(void) {
        ring_head = ring_count = 0;
        dropped = 0;
}

void mcp_portlog_set_size(int size) {
        if (size < 1)
                size = 1;
        if (size > MCP_PORTLOG_MAX_SIZE)
                size = MCP_PORTLOG_MAX_SIZE;
        free(ring);
        ring = NULL;
        ring_size = size;
        mcp_portlog_clear();
}

int mcp_portlog_size(void) { return ring_size; }

void mcp_portlog_record(const mcp_port_access_t *access) {
        if (!mcp_portlog_watched(access->port, access->width, access->out ? MCP_PORTLOG_OUT : MCP_PORTLOG_IN))
                return;
        if (!ring) {
                ring = (mcp_port_access_t *)malloc(sizeof(*ring) * ring_size);
                if (!ring) {
                        dropped++;
                        next_seq++;
                        return;
                }
        }
        if (ring_count == ring_size) {
                dropped++;
                next_seq++;
                return;
        }
        mcp_port_access_t *a = &ring[(ring_head + ring_count) % ring_size];
        *a = *access;
        a->seq = next_seq++;
        ring_count++;
}

int mcp_portlog_take(mcp_port_access_t *out, int max, uint64_t *dropped_out) {
        int n = 0;
        if (max > MCP_PORTLOG_MAX_TAKE)
                max = MCP_PORTLOG_MAX_TAKE;
        while (n < max && ring_count) {
                out[n++] = ring[ring_head];
                ring_head = (ring_head + 1) % ring_size;
                ring_count--;
        }
        if (dropped_out)
                *dropped_out = dropped;
        if (!ring_count)
                dropped = 0;
        return n;
}

int mcp_portlog_count(void) { return ring_count; }
