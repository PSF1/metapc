#ifndef _CODEGEN_BACKEND_X86_64_H_
#define _CODEGEN_BACKEND_X86_64_H_

#include "codegen_backend_x86-64_defs.h"

#define BLOCK_SIZE 0x4000
#define BLOCK_MASK 0x3fff
#define BLOCK_START 0

#define HASH_SIZE 0x20000
#define HASH_MASK 0x1ffff

#define HASH(l) ((l)&0x1ffff)

#define BLOCK_MAX 0x3c0

#define CODEGEN_BACKEND_HAS_MOV_IMM

/*(MetaPC) codegen_enter() runs the blocks (codegen_backend_x86-64_routines.c)*/
#define CODEGEN_BACKEND_HAS_DISPATCHER
/*and codegen_flags_rout[] gives the guest's flags*/
#define CODEGEN_BACKEND_HAS_FLAGS_ROUTINES
void codegen_backend_build_routines(codeblock_t *block);
void codegen_backend_save_regs(codeblock_t *block);
void codegen_backend_restore_regs(codeblock_t *block);

#endif /* _CODEGEN_BACKEND_X86_64_H_ */
