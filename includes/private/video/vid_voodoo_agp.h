#ifndef _VID_VOODOO_AGP_H_
#define _VID_VOODOO_AGP_H_

#include <stdint.h>

/* The parts of the Banshee/Voodoo3 command FIFO (CMDFIFO) that reach AGP memory, as the 3dfx
   Avenger (Voodoo3) specification, revision 1.0, section 12.1, defines them. */

/* JMP AGP (packet type 0, function 4): word 0 holds address bits 24:2 in its bits 28:6, the word
   after it address bits 35:25 in its bits 10:0. MetaPC's addresses have 32 bits. */
uint32_t voodoo_cmdfifo_jmp_agp(uint32_t header, uint32_t word1);

/* A move of data from AGP memory into the frame buffer: CMDFIFO packet type 6 (section 12.1.9), or
   the AGP transfer registers and agpMoveCMD (section 13). The source's width and stride are in
   quadwords (as section 13.3 says of agpHostAddressHigh, whose layout word 2 of the packet has);
   the size in bytes (as section 12.1.9 says; section 13.1 gives no unit for agpReqSize). */
typedef struct voodoo_agp_move_t {
        uint32_t bytes;      /*packet word 0 bits 25:5; agpReqSize bits 19:0*/
        int space;           /*bits 4:3 of packet word 0 or agpMoveCMD: 0 linear frame buffer, 1 planar YUV,
                               2 3D LFB, 3 texture port*/
        uint32_t agp_addr;   /*packet word 1; agpHostAddressLow: AGP address bits 31:0*/
        int agp_high;        /*bits 31:28 of packet word 2 or agpHostAddressHigh: AGP address bits 35:32*/
        uint32_t agp_stride; /*bits 27:14 of the same, in quadwords*/
        uint32_t width;      /*bits 13:0 of the same, in quadwords per row of the source*/
        uint32_t fb_offset;  /*packet word 3; agpGraphicsAddress: bits 25:0*/
        uint32_t fb_stride;  /*packet word 4; agpGraphicsStride: bits 14:0, in bytes*/
} voodoo_agp_move_t;

void voodoo_agp_move_decode(uint32_t header, const uint32_t words[4], voodoo_agp_move_t *move);
/* The same move from the registers, agpMoveCMD's value giving the space. */
void voodoo_agp_move_from_regs(uint32_t req_size, uint32_t host_low, uint32_t host_high, uint32_t graphics_addr,
                               uint32_t graphics_stride, uint32_t move_cmd, voodoo_agp_move_t *move);
/* The move row by row: copy() gets the AGP address, the frame buffer offset and the length in bytes
   of each row, until the move's bytes are done. A width of 0 moves everything as one row. */
void voodoo_agp_move_rows(const voodoo_agp_move_t *move, void (*copy)(void *ctx, uint32_t src, uint32_t dst, uint32_t len),
                          void *ctx);

#endif /* _VID_VOODOO_AGP_H_ */
