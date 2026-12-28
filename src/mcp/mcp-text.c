/*
  MCP server: the text screen, read from the video memory for
  read_text_screen and wait_for_text. Runs on the emulation thread, between
  two slices (see mcp-emu.c). Tested by tests/mcp/test_mcp_text.c.
*/
#include <string.h>

#include "ibm.h"
#include "mem.h"
#include "video.h"
#include "mcp-emu.h"

static uint16_t bda_word(uint32_t addr) { return ram[addr] | (ram[addr + 1] << 8); }

void mcp_emu_read_text(void *p) {
        mcp_text_screen_t *s = (mcp_text_screen_t *)p;
        int x, y, page;
        uint32_t vbase, offset;
        const uint8_t *crtc = video_get_crtc();

        memset(s, 0, sizeof(*s));
        s->mode = ram[0x449] & 0x7f;
        s->cols = bda_word(0x44a);
        s->rows = ram[0x484] ? ram[0x484] + 1 : 25;
        /* Before the BIOS sets the video mode up, the data area is empty: assume 80x25 colour text. */
        if (s->cols == 0) {
                s->mode = 3;
                s->cols = 80;
        }
        s->text = s->mode <= 3 || s->mode == 7;
        if (s->cols > MCP_TEXT_MAX_COLS)
                s->cols = MCP_TEXT_MAX_COLS;
        if (s->rows < 1 || s->rows > MCP_TEXT_MAX_ROWS)
                s->rows = 25;
        page = ram[0x462] & 7;
        s->cursor_x = ram[0x450 + page * 2];
        s->cursor_y = ram[0x451 + page * 2];
        vbase = (s->mode == 7) ? 0xb0000 : 0xb8000;
        offset = bda_word(0x44e);
        /* What the card shows, where it can be known: a program can scroll by moving the CRTC start
           address without a word to the BIOS data area, as Linux's console does. The registers count
           characters; the CPU sees 32 KB of them. */
        if (crtc) {
                int start = ((crtc[12] << 8) | crtc[13]) & 0x3fff;
                int cursor = (((crtc[14] << 8) | crtc[15]) - start) & 0x3fff;

                offset = start * 2;
                if (cursor < s->rows * s->cols) { /* else it is off the screen, hidden */
                        s->cursor_x = cursor % s->cols;
                        s->cursor_y = cursor / s->cols;
                }
        }
        s->base = vbase + offset;
        if (!s->text)
                return;
        for (y = 0; y < s->rows; y++) {
                for (x = 0; x < s->cols; x++) {
                        uint32_t a = vbase + ((offset + (y * s->cols + x) * 2) & 0x7fff);
                        s->chars[y][x] = mem_readb_phys(a);
                        s->attrs[y][x] = mem_readb_phys(a + 1);
                }
        }
}
