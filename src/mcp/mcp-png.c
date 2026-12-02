/*
  MCP server: the screen as a PNG image (8-bit RGB, deflated with zlib), and
  the frame it is made from.
*/
#include <stdlib.h>
#include <string.h>
#include <zlib.h>

#include "mcp-emu.h"

static void put_be32(unsigned char *p, uint32_t v) {
        p[0] = v >> 24;
        p[1] = v >> 16;
        p[2] = v >> 8;
        p[3] = v;
}

/* Appends a chunk (length, type, data, CRC) at out + *pos. */
static void put_chunk(unsigned char *out, size_t *pos, const char *type, const unsigned char *data, uint32_t len) {
        unsigned char *p = out + *pos;
        uint32_t crc;
        put_be32(p, len);
        memcpy(p + 4, type, 4);
        if (len)
                memcpy(p + 8, data, len);
        crc = crc32(0, p + 4, len + 4);
        put_be32(p + 8 + len, crc);
        *pos += 12 + len;
}

unsigned char *mcp_png_encode(const uint32_t *pixels, int width, int height, size_t *size) {
        static const unsigned char signature[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
        size_t raw_len = (size_t)height * (width * 3 + 1);
        unsigned char *raw = malloc(raw_len);
        uLongf z_len = compressBound(raw_len);
        unsigned char *z = malloc(z_len);
        unsigned char *out = NULL;
        unsigned char ihdr[13];
        size_t pos = 0;
        int x, y;

        if (!raw || !z)
                goto done;
        for (y = 0; y < height; y++) {
                unsigned char *row = raw + (size_t)y * (width * 3 + 1);
                *row++ = 0; /* filter: none */
                for (x = 0; x < width; x++) {
                        uint32_t c = pixels[(size_t)y * width + x];
                        *row++ = c >> 16;
                        *row++ = c >> 8;
                        *row++ = c;
                }
        }
        if (compress2(z, &z_len, raw, raw_len, 6) != Z_OK)
                goto done;

        out = malloc(8 + 25 + 12 + z_len + 12);
        if (!out)
                goto done;
        memcpy(out, signature, 8);
        pos = 8;
        put_be32(ihdr, width);
        put_be32(ihdr + 4, height);
        ihdr[8] = 8;  /* bit depth */
        ihdr[9] = 2;  /* colour type: RGB */
        ihdr[10] = 0; /* compression */
        ihdr[11] = 0; /* filter */
        ihdr[12] = 0; /* interlace */
        put_chunk(out, &pos, "IHDR", ihdr, 13);
        put_chunk(out, &pos, "IDAT", z, z_len);
        put_chunk(out, &pos, "IEND", NULL, 0);
        *size = pos;
done:
        free(raw);
        free(z);
        return out;
}
