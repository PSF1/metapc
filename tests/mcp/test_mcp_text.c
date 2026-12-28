/*
  Unit tests for the text screen the MCP server reads (src/mcp/mcp-text.c):
  the page and the cursor are those the video card shows (CRTC registers),
  and those of the BIOS data area when the card's are not known. The same on
  a whole machine: boot_test.py.
*/
#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "mem.h"
#include "video.h"
#include "mcp-emu.h"

#undef printf

/* Stand-ins for the rest of MetaPC. */
static uint8_t memory[0x100000];
uint8_t *ram = memory;
static uint8_t crtc[32];
static const uint8_t *card_crtc;

uint8_t mem_readb_phys(uint32_t addr) { return memory[addr & 0xfffff]; }
const uint8_t *video_get_crtc() { return card_crtc; }

static mcp_text_screen_t s;
static int failures = 0;

#define CHECK_INT(got, want)                                                                                                     \
        do {                                                                                                                     \
                int g = (int)(got), w = (int)(want);                                                                             \
                if (g != w) {                                                                                                    \
                        fprintf(stderr, "%s:%d: %s is %Xh, not %Xh\n", __FILE__, __LINE__, #got, g, w);                          \
                        failures++;                                                                                              \
                }                                                                                                                \
        } while (0)

static void word(uint32_t addr, int val) {
        memory[addr] = val & 0xff;
        memory[addr + 1] = val >> 8;
}

/* A text mode as the BIOS sets it: page 0, the cursor at row 2, column 1. */
static void set_mode(int mode, int cols) {
        memset(memory, 0, sizeof(memory));
        memset(crtc, 0, sizeof(crtc));
        card_crtc = crtc;
        memory[0x449] = mode;
        word(0x44a, cols);
        memory[0x484] = 24;
        memory[0x450] = 1;
        memory[0x451] = 2;
        crtc[14] = (2 * cols + 1) >> 8;
        crtc[15] = (2 * cols + 1) & 0xff;
}

static void set_crtc(int start, int cursor) {
        crtc[12] = start >> 8;
        crtc[13] = start & 0xff;
        crtc[14] = cursor >> 8;
        crtc[15] = cursor & 0xff;
}

static void test_bios_page(void) {
        set_mode(3, 80);
        memory[0xb8000] = 'A';
        memory[0xb8001] = 0x1f;
        mcp_emu_read_text(&s);
        CHECK_INT(s.text, 1);
        CHECK_INT(s.base, 0xb8000);
        CHECK_INT(s.chars[0][0], 'A');
        CHECK_INT(s.attrs[0][0], 0x1f);
        CHECK_INT(s.cursor_x, 1);
        CHECK_INT(s.cursor_y, 2);
}

/* The program moves the start address and tells the BIOS data area nothing. */
static void test_scrolled(void) {
        set_mode(3, 80);
        memory[0xb8000] = 'A';
        memory[0xb8000 + 30 * 160] = 'B';
        memory[0xb8000 + 54 * 160 + 158] = 'Z';
        set_crtc(30 * 80, 30 * 80 + 24 * 80 + 7);
        mcp_emu_read_text(&s);
        CHECK_INT(s.base, 0xb8000 + 30 * 160);
        CHECK_INT(s.chars[0][0], 'B');
        CHECK_INT(s.chars[24][79], 'Z');
        CHECK_INT(s.cursor_x, 7);
        CHECK_INT(s.cursor_y, 24);
}

/* The page shown runs past the end of the 32 KB window: it goes on at its start. */
static void test_wraps(void) {
        set_mode(3, 80);
        memory[0xb8000] = 'W';
        memory[0xc0000] = 'x'; /* the video BIOS */
        set_crtc(0x4000 - 80, 5);
        mcp_emu_read_text(&s);
        CHECK_INT(s.chars[1][0], 'W');
        CHECK_INT(s.cursor_x, 5);
        CHECK_INT(s.cursor_y, 1);
}

static void test_mono(void) {
        set_mode(7, 80);
        memory[0xb0000 + 160] = 'M';
        set_crtc(80, 80 + 3);
        mcp_emu_read_text(&s);
        CHECK_INT(s.base, 0xb0000 + 160);
        CHECK_INT(s.chars[0][0], 'M');
        CHECK_INT(s.cursor_x, 3);
        CHECK_INT(s.cursor_y, 0);
}

/* A cursor moved off the screen to hide it: the BIOS's position stays. */
static void test_hidden_cursor(void) {
        set_mode(3, 80);
        set_crtc(0, 25 * 80);
        mcp_emu_read_text(&s);
        CHECK_INT(s.cursor_x, 1);
        CHECK_INT(s.cursor_y, 2);
}

/* A card whose registers are not known: the BIOS data area, as its page 1. */
static void test_no_crtc(void) {
        set_mode(3, 80);
        card_crtc = NULL;
        word(0x44e, 0x1000);
        memory[0x462] = 1;
        memory[0x452] = 9;
        memory[0x453] = 4;
        memory[0xb9000] = 'P';
        mcp_emu_read_text(&s);
        CHECK_INT(s.base, 0xb9000);
        CHECK_INT(s.chars[0][0], 'P');
        CHECK_INT(s.cursor_x, 9);
        CHECK_INT(s.cursor_y, 4);
}

int main(void) {
        test_bios_page();
        test_scrolled();
        test_wraps();
        test_mono();
        test_hidden_cursor();
        test_no_crtc();
        if (failures) {
                fprintf(stderr, "%d check(s) failed\n", failures);
                return 1;
        }
        fprintf(stdout, "MCP text screen tests passed\n");
        return 0;
}
