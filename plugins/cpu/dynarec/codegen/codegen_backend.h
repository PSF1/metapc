/*
  Dynarec C plugin for MetaPC: a copy of includes/private/codegen/codegen_backend.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _CODEGEN_BACKEND_H_
#define _CODEGEN_BACKEND_H_

//#ifdef __amd64__
//#include "codegen_x86-64.h"
#if defined __amd64__
#include "codegen_backend_x86-64.h"
#elif defined i386 || defined __i386 || defined __i386__ || defined _X86_
#include "codegen_backend_x86.h"
#elif defined __ARM_EABI__
#include "codegen_backend_arm.h"
#elif defined __aarch64__
#include "codegen_backend_arm64.h"
#else
#error Dynamic recompiler not implemented on your platform
#endif

/*(MetaPC) Runs the block at `code` (NULL: the one at CS:EIP), then those that follow. 1: something
  waits to be done before the next one; 0: the next one is not found ready to run.*/
#ifdef CODEGEN_BACKEND_HAS_DISPATCHER
#define codegen_enter(code) (((int (*)(void *))codegen_enter_rout)(code))
#endif

/*(MetaPC) The functions of x86_flags.h that recompiled code calls, FLAGS_FUNC(CF_SET): the ones the
  backend emits, if it does. Those that ask for a flag give 0 or 1.*/
enum {
        FLAGS_ROUT_flags_rebuild,
        FLAGS_ROUT_flags_rebuild_c,
        FLAGS_ROUT_CF_SET,
        FLAGS_ROUT_PF_SET,
        FLAGS_ROUT_ZF_SET,
        FLAGS_ROUT_NF_SET,
        FLAGS_ROUT_VF_SET,
        FLAGS_ROUT_NR
};
#ifdef CODEGEN_BACKEND_HAS_FLAGS_ROUTINES
#define FLAGS_FUNC(f) codegen_flags_rout[FLAGS_ROUT_##f]
#else
#define FLAGS_FUNC(f) ((void *)(f))
#endif

void codegen_backend_init();
void codegen_backend_prologue(codeblock_t *block);
void codegen_backend_epilogue(codeblock_t *block);

struct ir_data_t;
struct uop_t;

struct ir_data_t *codegen_get_ir_data();

typedef int (*uOpFn)(codeblock_t *codeblock, struct uop_t *uop);

extern const uOpFn uop_handlers[];

/*Register will not be preserved across function calls*/
#define HOST_REG_FLAG_VOLATILE (1 << 0)

typedef struct host_reg_def_t {
        int reg;
        int flags;
} host_reg_def_t;

extern host_reg_def_t codegen_host_reg_list[CODEGEN_HOST_REGS];
extern host_reg_def_t codegen_host_fp_reg_list[CODEGEN_HOST_FP_REGS];

#endif /* _CODEGEN_BACKEND_H_ */
