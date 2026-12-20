#ifndef _CODEGEN_BACKEND_X86_DEFS_H_
#define _CODEGEN_BACKEND_X86_DEFS_H_

#define REG_EAX 0
#define REG_ECX 1
#define REG_EDX 2
#define REG_EBX 3
#define REG_ESP 4
#define REG_EBP 5
#define REG_ESI 6
#define REG_EDI 7

#define REG_XMM0 0
#define REG_XMM1 1
#define REG_XMM2 2
#define REG_XMM3 3
#define REG_XMM4 4
#define REG_XMM5 5
#define REG_XMM6 6
#define REG_XMM7 7

#define REG_XMM_TEMP REG_XMM7
#define REG_XMM_TEMP2 REG_XMM6

#define CODEGEN_HOST_REGS 3
#define CODEGEN_HOST_FP_REGS 6

/*codegen_mem_load_*, codegen_mem_store_*, codegen_gpf_rout, codegen_exit_rout: per CPU (cpu_ctx.h)*/

#define STACK_ARG0 (0)
#define STACK_ARG1 (4)
#define STACK_ARG2 (8)
#define STACK_ARG3 (12)

#endif /* _CODEGEN_BACKEND_X86_DEFS_H_ */
