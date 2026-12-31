/*
  Dynarec C plugin for MetaPC: a copy of src/codegen/codegen_ops_mmx_pack.c of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include "ibm.h"

#include "x86.h"
#include "x86_flags.h"
#include "386_common.h"
#include "codegen.h"
#include "codegen_accumulate.h"
#include "codegen_ir.h"
#include "codegen_ops.h"
#include "codegen_ops_mmx_pack.h"
#include "codegen_ops_helpers.h"

/*The memory operand, into IREG_temp0_Q: 64 bits, or 32 for the instructions that
  unpack the low half*/
static void load_q(ir_data_t *ir, x86seg *seg) { uop_MEM_LOAD_REG(ir, IREG_temp0_Q, ireg_seg_base(seg), IREG_eaaddr); }
static void load_l(ir_data_t *ir, x86seg *seg) {
        uop_MEM_LOAD_REG(ir, IREG_temp0, ireg_seg_base(seg), IREG_eaaddr);
        uop_MOVZX(ir, IREG_temp0_Q, IREG_temp0);
}

#define ropPpack(func, load)                                                                                                     \
        uint32_t rop##func(codeblock_t *block, ir_data_t *ir, uint8_t opcode, uint32_t fetchdat, uint32_t op_32,                 \
                           uint32_t op_pc) {                                                                                     \
                int dest_reg = (fetchdat >> 3) & 7;                                                                              \
                                                                                                                                 \
                uop_MMX_ENTER(ir);                                                                                               \
                codegen_mark_code_present(block, cs + op_pc, 1);                                                                 \
                if ((fetchdat & 0xc0) == 0xc0) {                                                                                 \
                        int src_reg = fetchdat & 7;                                                                              \
                        uop_##func(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), IREG_MM(src_reg));                                  \
                } else {                                                                                                         \
                        x86seg *target_seg;                                                                                      \
                                                                                                                                 \
                        uop_MOV_IMM(ir, IREG_oldpc, cpu_state.oldpc);                                                            \
                        target_seg = codegen_generate_ea(ir, op_ea_seg, fetchdat, op_ssegs, &op_pc, op_32, 0);                   \
                        codegen_check_seg_read(block, ir, target_seg);                                                           \
                        load(ir, target_seg);                                                                                    \
                        uop_##func(ir, IREG_MM(dest_reg), IREG_MM(dest_reg), IREG_temp0_Q);                                      \
                }                                                                                                                \
                                                                                                                                 \
                return op_pc + 1;                                                                                                \
        }

ropPpack(PACKSSWB, load_q) ropPpack(PACKSSDW, load_q) ropPpack(PACKUSWB, load_q)
        ropPpack(PUNPCKLBW, load_l) ropPpack(PUNPCKLWD, load_l) ropPpack(PUNPCKLDQ, load_l)
        ropPpack(PUNPCKHBW, load_q) ropPpack(PUNPCKHWD, load_q) ropPpack(PUNPCKHDQ, load_q)
