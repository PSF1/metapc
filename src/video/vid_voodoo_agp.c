/*
  MetaPC (Copyright 2026 Pedro A. Pelaez, GPL v2): the Banshee/Voodoo3 command FIFO's jumps into
  AGP memory and its moves out of it (see vid_voodoo_agp.h).
*/

#include "vid_voodoo_agp.h"

uint32_t voodoo_cmdfifo_jmp_agp(uint32_t header, uint32_t word1) {
        return (((header >> 6) & 0x7fffff) << 2) | ((word1 & 0x7f) << 25);
}

void voodoo_agp_move_from_regs(uint32_t req_size, uint32_t host_low, uint32_t host_high, uint32_t graphics_addr,
                               uint32_t graphics_stride, uint32_t move_cmd, voodoo_agp_move_t *move) {
        move->bytes = req_size & 0xfffff;
        move->space = (move_cmd >> 3) & 3;
        move->agp_addr = host_low;
        move->agp_high = host_high >> 28;
        move->agp_stride = (host_high >> 14) & 0x3fff;
        move->width = host_high & 0x3fff;
        move->fb_offset = graphics_addr & 0x3ffffff;
        move->fb_stride = graphics_stride & 0x7fff;
}

void voodoo_agp_move_decode(uint32_t header, const uint32_t words[4], voodoo_agp_move_t *move) {
        voodoo_agp_move_from_regs(0, words[0], words[1], words[2], words[3], header, move);
        move->bytes = (header >> 5) & 0x1fffff;
}

void voodoo_agp_move_rows(const voodoo_agp_move_t *move, void (*copy)(void *ctx, uint32_t src, uint32_t dst, uint32_t len),
                          void *ctx) {
        uint32_t left = move->bytes, width = move->width ? move->width * 8 : move->bytes;
        uint32_t src = move->agp_addr, dst = move->fb_offset;

        while (left) {
                uint32_t len = left < width ? left : width;
                copy(ctx, src, dst, len);
                left -= len;
                src += move->agp_stride * 8;
                dst += move->fb_stride;
        }
}
