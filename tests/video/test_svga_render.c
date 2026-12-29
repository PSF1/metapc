/* The line renderers of the SVGA cards (src/video/vid_svga_render.c): lines of
   known VRAM in text modes and at 2, 4, 8, 15, 16, 24 and 32 bits per pixel,
   normal and "lowres" (each pixel twice), in every CRTC addressing mode and
   with every pixel panning. Each line is compared with the image worked out
   here from what the VGA documents say of the memory layout, pixel by pixel,
   and nothing may be drawn far outside it. */

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "mem.h"
#include "video.h"
#include "vid_svga.h"
#include "vid_svga_render.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

/* The rest of the emulator. */
#define WIDTH 4096
#define LEFT 32 /* where the first pixel of a line goes in the buffer */
#define UNDRAWN 0xdeadbeef
#define VRAM (4 << 20)
#define PAGES (0x1000000 >> 12)
VIDEO_BITMAP *buffer32;
uint8_t edatlookup[4][4];
uint8_t fontdatksc5601[16384][32];
uint8_t fontdatksc5601_user[192][32];
uint32_t *video_15to32, *video_16to32;
static uint32_t to32_15[65536], to32_16[65536];

static svga_t svga;
static uint8_t vram[VRAM + 64];
static uint8_t changed[PAGES + 1];
static uint32_t line[WIDTH];
static uint32_t rnd = 1;

static uint32_t next(void) {
        rnd = rnd * 1103515245u + 12345u;
        return (rnd >> 16) & 0xffff;
}

/* ---- the image that is right */

enum { BYTE, WORD15, WORD13, DWORD }; /* how the CRTC counts memory */
static int addressing;

/* Where the CRTC finds its count'th character or group of pixels: the address
   in each of the four planes. */
static uint32_t crtc_address(uint32_t count) {
        uint32_t a = count & 0xffff;
        switch (addressing) {
        case BYTE:
                break;
        case WORD15:
                a = (a << 1 & 0xffff) | (count >> 15 & 1);
                break;
        case WORD13:
                a = (a << 1 & 0xffff) | (count >> 13 & 1);
                break;
        case DWORD:
                a = (a << 2 & 0xffff) | (count >> 14 & 3);
                break;
        }
        if (!(svga.crtc[0x17] & 1)) /* row scan bit 0 instead of MA13 */
                a = (a & ~0x2000u) | (svga.sc & 1) << 13;
        if (!(svga.crtc[0x17] & 2))
                a = (a & ~0x4000u) | (svga.sc & 2) << 13;
        return a;
}
static uint8_t plane(int p, uint32_t address) { return vram[address * 4 + p]; }

static uint32_t start; /* the CRTC's count at the start of the line */

static uint32_t text_pixel(int x) {
        int width = (svga.seqregs[1] & 1) ? 8 : 9, column, dot, on;
        uint32_t a;
        uint8_t chr, attr, bits;
        int fg, bg;
        if (svga.seqregs[1] & 8)
                x >>= 1;
        column = x / width;
        dot = x % width;
        a = crtc_address(start + column);
        chr = plane(0, a);
        attr = plane(1, a);
        bits = vram[((attr & 8) ? svga.charsetb : svga.charseta) + chr * 128 + svga.sc * 4];
        on = (dot < 8) ? (bits >> (7 - dot) & 1) : ((svga.attrregs[0x10] & 4) && chr >= 0xc0 && chr <= 0xdf) ? (bits & 1) : 0;
        fg = attr & 15;
        bg = attr >> 4;
        if (svga.con && svga.cursoron && (start + column) * 4 == svga.ca) {
                int t = fg;
                fg = bg;
                bg = t;
        } else if ((svga.attrregs[0x10] & 8) && (attr & 0x80)) {
                bg &= 7;
                if (svga.blink & 16)
                        on = 0;
        }
        return svga.pallook[svga.egapal[on ? fg : bg]];
}
static uint32_t planar_pixel(int x) {
        int bit, p, colour = 0;
        uint32_t a;
        if (svga.seqregs[1] & 8)
                x >>= 1;
        a = crtc_address(start + x / 8);
        bit = 7 - x % 8;
        for (p = 0; p < 4; p++)
                colour |= (plane(p, a) >> bit & 1) << p;
        return svga.pallook[svga.egapal[colour & svga.plane_mask]];
}
/* CGA's 4 colours: two bits each from plane 0, then plane 1. */
static uint32_t cga_pixel(int x) {
        if (svga.seqregs[1] & 8)
                x >>= 1;
        return svga.pallook[svga.egapal[plane(x / 4 % 2, crtc_address(start + x / 8)) >> (6 - x % 4 * 2) & 3]];
}
/* Pixels in a row in memory; each count is 4 bytes. */
static uint8_t packed(uint32_t byte) {
        if (svga.fb_only)
                return vram[(start * 4 + byte) & svga.vram_display_mask];
        return plane(byte % 4, crtc_address(start + byte / 4));
}
static int bits_per_pixel, doubled;
static uint32_t packed_pixel(int x) {
        uint32_t b0, b1, b2;
        int bytes = (bits_per_pixel + 7) / 8;
        if (doubled)
                x >>= 1;
        b0 = packed(x * bytes);
        if (bytes == 1)
                return svga.pallook[b0];
        b1 = packed(x * bytes + 1);
        if (bits_per_pixel == 15) /* 5 bits each of blue, green and red, from bit 0 */
                return (b0 & 31) << 3 | ((b0 >> 5 | b1 << 3) & 31) << 11 | (b1 >> 2 & 31) << 19;
        if (bits_per_pixel == 16)
                return (b0 & 31) << 3 | ((b0 >> 5 | b1 << 3) & 63) << 10 | (b1 >> 3 & 31) << 19;
        b2 = packed(x * bytes + 2);
        return b0 | b1 << 8 | b2 << 16;
}
static uint32_t abgr_pixel(int x) { return packed(x * 4) << 16 | packed(x * 4 + 1) << 8 | packed(x * 4 + 2); }
static uint32_t rgba_pixel(int x) { return packed(x * 4 + 1) | packed(x * 4 + 2) << 8 | packed(x * 4 + 3) << 16; }

/* ---- */

static void draw(void (*render)(svga_t *)) {
        int i;
        for (i = 0; i < WIDTH; i++)
                line[i] = UNDRAWN;
        svga.ma = start * 4;
        svga.firstline_draw = 2000;
        svga.lastline_draw = 0;
        render(&svga);
}

static void compare(const char *what, uint32_t (*pixel)(int), int shift) {
        int x;
        for (x = 0; x < svga.hdisp; x++)
                if (line[LEFT + x] != pixel(x + shift)) {
                        CHECK(0, "%s, addressing %i, panning %i, row %i, count %05x: pixel %i of %i is %06x, wanted %06x", what,
                              addressing, svga.scrollcache, svga.sc, start, x, svga.hdisp, line[LEFT + x], pixel(x + shift));
                        return;
                }
        for (x = LEFT + svga.hdisp + 64; x < WIDTH; x++)
                if (line[x] != UNDRAWN) {
                        CHECK(0, "%s: draws up to pixel %i or more of a line of %i", what, x - LEFT, svga.hdisp);
                        return;
                }
        CHECK(svga.firstline_draw == 7 && svga.lastline_draw == 7, "%s: lines drawn %i to %i", what, svga.firstline_draw,
              svga.lastline_draw);
}

static void set_addressing(int mode) {
        addressing = mode;
        svga.crtc[0x14] = (mode == DWORD) ? 0x40 : 0;
        svga.crtc[0x17] = (svga.crtc[0x17] & 3) | (mode == BYTE ? 0x40 : mode == WORD15 ? 0x20 : 0);
        svga_recalc_remap_func(&svga);
}

/* Below 16K: over that, where the bits shifted out in the word and doubleword
   modes go is not checked. */
static const uint32_t starts[] = {0, 0x50, 0x1234, 0x1ff0, 0x2abc, 0x3e00};
#define STARTS ((int)(sizeof(starts) / sizeof(starts[0])))

static void text_modes(void) {
        int mode, dots, forty, i;
        svga.fb_only = 0;
        for (mode = BYTE; mode <= DWORD; mode++)
                for (dots = 0; dots < 2; dots++)
                        for (forty = 0; forty < 2; forty++)
                                for (i = 0; i < 64; i++) {
                                        svga.crtc[0x17] = 3;
                                        set_addressing(mode);
                                        svga.seqregs[1] = dots | forty << 3;
                                        svga.hdisp = 80 * (dots ? 8 : 9);
                                        svga.attrregs[0x10] = i & 0x0c;
                                        svga.blink = (i & 1) << 4;
                                        svga.scrollcache = i >> 2 & 7;
                                        svga.sc = next() & 15;
                                        start = starts[next() % STARTS];
                                        svga.con = 1;
                                        svga.cursoron = i >> 1 & 1;
                                        svga.ca = (start + 5) * 4;
                                        draw(forty ? svga_render_text_40 : svga_render_text_80);
                                        compare(forty ? "text, 40 columns" : "text, 80 columns", text_pixel,
                                                svga.scrollcache << forty);
                                }
        svga.con = svga.cursoron = 0;
}

static void ega_modes(void) {
        int mode, low, rows, i;
        svga.fb_only = 0;
        for (mode = BYTE; mode <= DWORD; mode++)
                for (low = 0; low < 2; low++)
                        for (rows = 0; rows < 4; rows++)
                                for (i = 0; i < 16; i++) {
                                        svga.crtc[0x17] = rows;
                                        set_addressing(mode);
                                        svga.seqregs[1] = 1 | low << 3;
                                        svga.hdisp = 640;
                                        svga.scrollcache = i & 7;
                                        svga.sc = i >> 1 & 3;
                                        svga.plane_mask = (i & 8) ? next() & 15 : 15;
                                        start = starts[next() % STARTS];
                                        draw(low ? svga_render_4bpp_lowres : svga_render_4bpp_highres);
                                        compare(low ? "4 bpp lowres" : "4 bpp", planar_pixel, svga.scrollcache << low);
                                        draw(low ? svga_render_2bpp_lowres : svga_render_2bpp_highres);
                                        compare(low ? "2 bpp lowres" : "2 bpp", cga_pixel, svga.scrollcache << low);
                                }
        svga.crtc[0x17] = 3;
}

static const struct {
        const char *name;
        int bpp, doubled;
        void (*render)(svga_t *);
        uint32_t (*pixel)(int);
} packed_modes[] = {
        {"8 bpp lowres", 8, 1, svga_render_8bpp_lowres, packed_pixel},
        {"8 bpp", 8, 0, svga_render_8bpp_highres, packed_pixel},
        /* A 15 or 16 bpp pixel takes two clocks: a card halves its width, and lowres does not double it */
        {"15 bpp lowres", 15, 0, svga_render_15bpp_lowres, packed_pixel},
        {"15 bpp", 15, 0, svga_render_15bpp_highres, packed_pixel},
        {"16 bpp lowres", 16, 0, svga_render_16bpp_lowres, packed_pixel},
        {"16 bpp", 16, 0, svga_render_16bpp_highres, packed_pixel},
        {"24 bpp lowres", 24, 1, svga_render_24bpp_lowres, packed_pixel},
        {"24 bpp", 24, 0, svga_render_24bpp_highres, packed_pixel},
        {"32 bpp lowres", 32, 1, svga_render_32bpp_lowres, packed_pixel},
        {"32 bpp", 32, 0, svga_render_32bpp_highres, packed_pixel},
        {"32 bpp ABGR", 32, 0, svga_render_ABGR8888_highres, abgr_pixel},
        {"32 bpp RGBA", 32, 0, svga_render_RGBA8888_highres, rgba_pixel},
};
#define PACKED ((int)(sizeof(packed_modes) / sizeof(packed_modes[0])))

static void packed_pixels(void) {
        static const int widths[] = {320, 640, 800, 1024, 1280, 1600};
        int m, i, w, mode;
        svga.seqregs[1] = 1;
        svga.sc = 0;
        for (m = 0; m < PACKED; m++) {
                bits_per_pixel = packed_modes[m].bpp;
                doubled = packed_modes[m].doubled;
                /* A linear frame buffer, up to its end, where it starts again. */
                svga.fb_only = 1;
                set_addressing(BYTE);
                for (w = 0; w < 6; w++)
                        for (i = 0; i < 9; i++) {
                                svga.hdisp = widths[w];
                                svga.scrollcache = i & 7;
                                start = (i == 8) ? VRAM / 4 - 60 : next() * 7 % (VRAM / 4 - 4096);
                                draw(packed_modes[m].render);
                                /* the panning counts half pixels of 8 bits */
                                compare(packed_modes[m].name, packed_modes[m].pixel,
                                        strstr(packed_modes[m].name, "lowres") ? (svga.scrollcache & 6) : (svga.scrollcache & 6) >> 1);
                        }
                /* Through the VGA's counters, as mode 13h. */
                svga.fb_only = 0;
                for (mode = BYTE; mode <= DWORD; mode++)
                        for (i = 0; i < STARTS; i++) {
                                svga.hdisp = 320;
                                svga.scrollcache = 0;
                                set_addressing(mode);
                                start = starts[i];
                                draw(packed_modes[m].render);
                                compare(packed_modes[m].name, packed_modes[m].pixel, 0);
                        }
        }
}

/* A line is drawn again when something in it has changed, and only then. */
static void changes(void) {
        int m, page;
        svga.fb_only = 1;
        set_addressing(BYTE);
        svga.scrollcache = 0;
        svga.fullchange = 0;
        svga.hdisp = 1600;
        for (m = 0; m < PACKED; m++) {
                int bytes = 1600 * ((packed_modes[m].bpp + 7) / 8) / (packed_modes[m].doubled ? 2 : 1);
                start = (5 * 4096 + 3840) / 4;
                memset(changed, 0, sizeof(changed));
                draw(packed_modes[m].render);
                CHECK(line[LEFT] == UNDRAWN && svga.firstline_draw == 2000, "%s: a line with no changes is drawn",
                      packed_modes[m].name);
                for (page = 5; page <= (5 * 4096 + 3840 + bytes - 1) / 4096; page++) {
                        memset(changed, 0, sizeof(changed));
                        changed[page] = 1;
                        draw(packed_modes[m].render);
                        CHECK(line[LEFT] != UNDRAWN, "%s: a change in page %i of a line of %i bytes is not drawn",
                              packed_modes[m].name, page - 5, bytes);
                }
                /* The last line of the memory goes on at its start. */
                if (bytes > 4096) {
                        start = (VRAM - 4096) / 4;
                        memset(changed, 0, sizeof(changed));
                        changed[0] = 1;
                        draw(packed_modes[m].render);
                        CHECK(line[LEFT] != UNDRAWN, "%s: a change after the end of the memory is not drawn", packed_modes[m].name);
                }
        }
        svga.fullchange = 1;
}

static void blank(void) {
        int regs, x;
        for (regs = 0; regs < 4; regs++) {
                int width = ((regs & 1) ? 8 : 9) << (regs >> 1);
                svga.seqregs[1] = (regs & 1) | (regs & 2) << 2;
                svga.hdisp = 40; /* characters */
                draw(svga_render_blank);
                for (x = 0; x < 40 * width; x++)
                        if (line[LEFT + x])
                                break;
                CHECK(x == 40 * width && line[LEFT + x] == UNDRAWN, "blank: %i pixels, wanted %i", x, 40 * width);
        }
}

int main(void) {
        int i, c, d;

        buffer32 = calloc(1, sizeof(*buffer32) + 16 * sizeof(uint8_t *));
        for (i = 0; i < 8; i++)
                buffer32->line[i] = (uint8_t *)line;
        for (i = 0; i < VRAM; i++)
                vram[i] = next();
        /* The renderers read whole words at the end of the memory. */
        memcpy(&vram[VRAM], vram, 64);
        for (i = 0; i < 65536; i++) {
                to32_15[i] = (i & 31) << 3 | (i >> 5 & 31) << 11 | (i >> 10 & 31) << 19;
                to32_16[i] = (i & 31) << 3 | (i >> 5 & 63) << 10 | (i >> 11 & 31) << 19;
        }
        video_15to32 = to32_15;
        video_16to32 = to32_16;
        for (c = 0; c < 4; c++)
                for (d = 0; d < 4; d++)
                        edatlookup[c][d] = (c & 1) | (d & 1) << 1 | (c & 2) << 3 | (d & 2) << 4;

        svga.vram = vram;
        svga.changedvram = changed;
        svga.vram_display_mask = VRAM - 1;
        svga.displine = 7;
        svga.plane_mask = 15;
        svga.fullchange = 1;
        svga.charseta = 0x40002; /* plane 2, away from the text */
        svga.charsetb = 0x60002;
        for (i = 0; i < 512; i++)
                svga.pallook[i] = i * 0x010305 & 0xffffff;
        for (i = 0; i < 16; i++)
                svga.egapal[i] = i * 11 + 3;

        blank();
        text_modes();
        ega_modes();
        packed_pixels();
        changes();

        fprintf(stdout, "%d failures\n", failures);
        return failures != 0;
}
