/*
  RAM windows for chipset plugins (see lua-memwin.h).

  A window is cut into pieces in which the RAM does not wrap; each piece is
  one memory mapping, so reads, writes and code fetches all go straight to
  the RAM, with no Lua on the way. Writes go through mem_write_ram*() with
  the address of the RAM itself, so the dynamic recompiler sees code being
  changed as it does for the RAM's own mapping.
*/
#include <stdint.h>
#include <string.h>

#include "ibm.h"
#include "mem.h"
#include "lua-memwin.h"

#include <pcem/logging.h>

#define MAX_PIECES 256
#define LOW_LIMIT 0x100000 /*no windows below 1 MB*/

typedef struct piece_t {
        mem_mapping_t mapping;
        int window; /*-1: free*/
        uint32_t base;
        uint32_t ram_offset;
        int open; /*no RAM: reads all ones, writes lost*/
} piece_t;

static piece_t pieces[MAX_PIECES];
static int pieces_ready;

static void init_pieces(void) {
        int c;

        if (pieces_ready)
                return;
        memset(pieces, 0, sizeof(pieces));
        for (c = 0; c < MAX_PIECES; c++)
                pieces[c].window = -1;
        pieces_ready = 1;
}

static uint8_t piece_readb(uint32_t addr, void *p) {
        piece_t *pc = p;

        return pc->open ? 0xff : ram[pc->ram_offset + (addr - pc->base)];
}
static uint16_t piece_readw(uint32_t addr, void *p) {
        piece_t *pc = p;

        return pc->open ? 0xffff : *(uint16_t *)&ram[pc->ram_offset + (addr - pc->base)];
}
static uint32_t piece_readl(uint32_t addr, void *p) {
        piece_t *pc = p;

        return pc->open ? 0xffffffff : *(uint32_t *)&ram[pc->ram_offset + (addr - pc->base)];
}
static void piece_writeb(uint32_t addr, uint8_t val, void *p) {
        piece_t *pc = p;

        if (!pc->open)
                mem_write_ram(pc->ram_offset + (addr - pc->base), val, NULL);
}
static void piece_writew(uint32_t addr, uint16_t val, void *p) {
        piece_t *pc = p;

        if (!pc->open)
                mem_write_ramw(pc->ram_offset + (addr - pc->base), val, NULL);
}
static void piece_writel(uint32_t addr, uint32_t val, void *p) {
        piece_t *pc = p;

        if (!pc->open)
                mem_write_raml(pc->ram_offset + (addr - pc->base), val, NULL);
}

static void remove_window(int index) {
        int c;

        for (c = 0; c < MAX_PIECES; c++) {
                if (pieces[c].window == index) {
                        mem_mapping_remove(&pieces[c].mapping);
                        pieces[c].window = -1;
                }
        }
}

static int add_piece(int index, uint32_t base, uint32_t size, uint32_t ram_offset, int open) {
        uint32_t ram_bytes = (uint32_t)mem_size * 1024;
        int c;

        /*RAM the machine does not have reads as nothing*/
        if (!open && (ram_offset >= ram_bytes || ram_bytes - ram_offset < size)) {
                if (ram_offset < ram_bytes) {
                        uint32_t have = ram_bytes - ram_offset;

                        if (add_piece(index, base, have, ram_offset, 0))
                                return -1;
                        base += have;
                        size -= have;
                }
                open = 1;
        }
        for (c = 0; c < MAX_PIECES; c++) {
                if (pieces[c].window == -1)
                        break;
        }
        if (c == MAX_PIECES)
                return -1;
        pieces[c].window = index;
        pieces[c].base = base;
        pieces[c].ram_offset = ram_offset;
        pieces[c].open = open;
        mem_mapping_add(&pieces[c].mapping, base, size, piece_readb, piece_readw, piece_readl, piece_writeb, piece_writew,
                        piece_writel, open ? NULL : ram + ram_offset, MEM_MAPPING_INTERNAL, &pieces[c]);
        return 0;
}

int lua_mem_window(int index, uint32_t base, uint32_t size, uint32_t ram_offset, uint32_t ram_size) {
        uint64_t end = (uint64_t)base + size;
        uint64_t start;

        init_pieces();
        if (index < 0 || index >= LUA_MEM_WINDOWS)
                return -1;
        remove_window(index);
        if (!size)
                return 0;
        if ((base & 0x3fff) || (size & 0x3fff) || (ram_offset & 0x3fff) || (ram_size & 0x3fff) || end > 0x100000000ull)
                return -1;

        if (!ram_size) {
                start = (base < LOW_LIMIT) ? LOW_LIMIT : base;
                if (start < end && add_piece(index, (uint32_t)start, (uint32_t)(end - start), 0, 1))
                        goto fail;
                return 0;
        }
        /*One piece per repeat of the RAM*/
        for (start = base; start < end; start += ram_size) {
                uint64_t piece_start = (start < LOW_LIMIT) ? LOW_LIMIT : start;
                uint64_t piece_end = (start + ram_size < end) ? start + ram_size : end;

                if (piece_start >= piece_end)
                        continue;
                if (add_piece(index, (uint32_t)piece_start, (uint32_t)(piece_end - piece_start),
                              ram_offset + (uint32_t)(piece_start - start), 0))
                        goto fail;
        }
        return 0;
fail:
        pclog("Lua RAM window %d: too many pieces, left out\n", index);
        remove_window(index);
        return -1;
}

void lua_mem_windows_clear(void) {
        int c;

        init_pieces();
        for (c = 0; c < LUA_MEM_WINDOWS; c++)
                remove_window(c);
}
