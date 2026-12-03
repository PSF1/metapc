/*
  AMD K6-2 C plugin for MetaPC: a copy of includes/private/codegen/codegen_ir.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _CODEGEN_IR_H_
#define _CODEGEN_IR_H_

#include "codegen_ir_defs.h"

ir_data_t *codegen_ir_init();

void codegen_ir_set_unroll(int count, int start, int first_instruction);
void codegen_ir_compile(ir_data_t *ir, codeblock_t *block);

#endif /* _CODEGEN_IR_H_ */
