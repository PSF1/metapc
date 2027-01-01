/*
  Dynarec C plugin for MetaPC: a copy of src/codegen/x86-64/codegen_backend_x86-64_routines.c of MetaPC,
  compiled by MetaPC when the machine starts (see README.md here).

  MetaPC:
    Copyright (C) 2026, 2027 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifdef __amd64__

/*MetaPC (Copyright 2026, 2027 Pedro A. Pelaez, GPL v2): what runs between translated blocks, and the
  guest's flags for them, emitted as host code too, for the CPU that codegen_init() sets up.

  A block is a few guest instructions, so a CPU goes from one to the next millions of times a second:
  in C that took as long as the blocks themselves, and far longer in the C plugin, whose compiler does
  not optimize. codegen_enter_rout(code) is a function that runs the block at `code` (or, if NULL, the
  one at CS:EIP), then the next ones, for as long as nothing needs the C code. It returns

    1  if the C code has something to do before the next block: the period's cycles are over, an
       exception, an SMI, an NMI or an interrupt waits, the CPU's cache is off or it single-steps
       (exec386_dynarec_run());
    0  if there is nothing of that, but the next block is not one it can run at once (exec_recompiler()
       looks closer: not translated yet, spread over two pages, written to...).

  It keeps the host's registers for the blocks, which have no prologue or epilogue of their own: they
  end with a jump to codegen_exit_rout, in here. RBP is cpu_state + 128 as in them, R13 the
  codeblock[] array, R14 codeblock_hash[] and R15 readlookup2[]; blocks use none of the last three.*/

#include <stddef.h>
#include "ibm.h"
#include "codegen.h"
#include "codegen_allocator.h"
#include "codegen_backend.h"
#include "codegen_backend_x86-64_defs.h"
#include "codegen_backend_x86-64_ops.h"
#include "codegen_backend_x86-64_ops_sse.h"
#include "codegen_backend_x86-64_ops_helpers.h"
#include "codegen_reg.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "mem.h"
#include "timer.h"
#include "386_common.h"
#include "cpu_irq.h"

/*What op_var() and op_block() emit: opcode, or 0F opcode; operand size*/
#define OP_0F 0x100
#define OP_16 0x200
#define OP_64 0x400

#define OP_ADD_RM_REG 0x01
#define OP_ADD_REG_RM 0x03
#define OP_OR_REG_RM 0x0b
#define OP_AND_REG_RM 0x23
#define OP_SUB_REG_RM 0x2b
#define OP_XOR_REG_RM 0x33
#define OP_CMP8_RM_REG 0x38
#define OP_CMP_RM_REG 0x39
#define OP_GROUP1_IMM8 0x83 /*reg: 0 ADD, 7 CMP*/
#define OP_TEST_RM_REG 0x85
#define OP_MOV_RM_REG 0x89
#define OP_MOV_REG_RM 0x8b
#define OP_TEST8_IMM8 0xf6 /*reg: 0*/
#define OP_JMP_RM 0xff     /*reg: 4*/
#define OP_MOVZX_REG_RM16 (OP_0F | 0xb7)

/*How jump_to() jumps*/
#define JUMP 0xe9
#define JCC_Z 0x84
#define JCC_NZ 0x85
#define JCC_A 0x87
#define JCC_LE 0x8e

static void add_opcode(codeblock_t *block, int op, int rex) {
        if (op & OP_16)
                codegen_addbyte(block, 0x66);
        if (op & OP_64)
                rex |= 0x48;
        if (rex)
                codegen_addbyte(block, rex);
        if (op & OP_0F)
                codegen_addbyte(block, 0x0f);
        codegen_addbyte(block, op & 0xff);
}

/*op reg, [p] (or op [p], reg): p is a variable of MetaPC's. One byte of immediate may follow.*/
static void op_var(codeblock_t *block, int op, int reg, void *p) {
        int64_t offset = (int64_t)((uintptr_t)p - ((uintptr_t)&cpu_state + 128));

        codegen_alloc_bytes(block, 24);
        if (offset >= -0x80000000ll && offset <= 0x7fffffffll) {
                add_opcode(block, op, 0);
                if (offset >= -128 && offset < 128)
                        codegen_addbyte2(block, 0x45 | (reg << 3), offset); /*offset[RBP]*/
                else {
                        codegen_addbyte(block, 0x85 | (reg << 3)); /*offset[RBP]*/
                        codegen_addlong(block, (uint32_t)offset);
                }
        } else {
                codegen_addbyte2(block, 0x49, 0xbb); /*MOV R11, p*/
                codegen_addquad(block, (uintptr_t)p);
                add_opcode(block, op, 0x41);
                codegen_addbyte(block, 0x03 | (reg << 3)); /*[R11]*/
        }
}

/*op reg, [RAX + offset] (or op [RAX + offset], reg): a field of the codeblock_t*/
static void op_block(codeblock_t *block, int op, int reg, int offset) {
        codegen_alloc_bytes(block, 8);
        add_opcode(block, op, 0);
        codegen_addbyte2(block, 0x40 | (reg << 3), offset);
}

/*A jump to a place that comes later: jump_here() sets it*/
static uint8_t *jump_to(codeblock_t *block, int kind) {
        codegen_alloc_bytes(block, 6);
        if (kind != JUMP)
                codegen_addbyte(block, 0x0f);
        codegen_addbyte(block, kind);
        codegen_addlong(block, 0);
        return &block_write_data[block_pos];
}

static void jump_here(uint8_t **jumps, int count) {
        int c;

        for (c = 0; c < count; c++)
                *(uint32_t *)(jumps[c] - 4) = (uint32_t)((uintptr_t)&block_write_data[block_pos] - (uintptr_t)jumps[c]);
}

/*A board with local APICs: whether the running CPU's has something for it*/
static int apic_event_pending(void) {
        return ((cpu_state.flags & I_FLAG) && cpu_apic_irq_pending()) || (nmi_enable && cpu_apic_nmi_pending());
}

static void build_dispatcher(codeblock_t *block) {
        uint8_t *to_c[16], *not_found[16];
        uint8_t *enter_lookup, *nmi_raised, *apic, *apic_asked[2], *no_irq, *other_page, *any_top, *not_paging, *paged;
        uint8_t *nmi_checked, *lookup, *have_phys;
        int to_c_nr = 0, not_found_nr = 0;

        if (sizeof(codeblock_t) != 1 << CODEBLOCK_SHIFT)
                fatal("codeblock_t has %i bytes\n", (int)sizeof(codeblock_t));

        /*Memory of its own: it starts on a line of the host's cache*/
        block_write_data = codeblock_allocator_get_ptr(codegen_allocator_allocate(block->head_mem_block, get_block_nr(block)));
        block_pos = 0;

        codegen_enter_rout = &block_write_data[block_pos];
        codegen_backend_save_regs(block);
        host_x86_MOV64_REG_IMM(block, REG_RBP, ((uintptr_t)&cpu_state) + 128);
        codegen_alloc_bytes(block, 64);
        codegen_addbyte2(block, 0x49, 0xbd); /*MOV R13, codeblock*/
        codegen_addquad(block, (uintptr_t)codeblock);
        codegen_addbyte2(block, 0x49, 0xbe); /*MOV R14, codeblock_hash*/
        codegen_addquad(block, (uintptr_t)codeblock_hash);
        codegen_addbyte2(block, 0x49, 0xbf); /*MOV R15, readlookup2*/
        codegen_addquad(block, (uintptr_t)readlookup2);
#if WIN64
        codegen_addbyte3(block, 0x48, 0x85, 0xc9); /*TEST RCX, RCX*/
        enter_lookup = jump_to(block, JCC_Z);
        codegen_addbyte2(block, 0xff, 0xe1); /*JMP RCX*/
#else
        codegen_addbyte3(block, 0x48, 0x85, 0xff); /*TEST RDI, RDI*/
        enter_lookup = jump_to(block, JCC_Z);
        codegen_addbyte2(block, 0xff, 0xe7); /*JMP RDI*/
#endif

        /*A block has run. The machine's time goes forward, as timer_sync_tsc() does it.*/
        while (block_pos & 15)
                host_x86_NOP(block);
        codegen_exit_rout = &block_write_data[block_pos];
        op_var(block, OP_MOV_REG_RM, REG_EAX, &cycles);
        op_var(block, OP_MOV_REG_RM, REG_ECX, &tsc_sync_cycles);
        op_var(block, OP_MOV_RM_REG, REG_EAX, &tsc_sync_cycles);
        host_x86_SUB32_REG_REG(block, REG_ECX, REG_EAX);
        codegen_alloc_bytes(block, 3);
        codegen_addbyte3(block, 0x48, 0x63, 0xc9); /*MOVSXD RCX, ECX*/
        op_var(block, OP_64 | OP_ADD_RM_REG, REG_ECX, &tsc);
        op_var(block, OP_GROUP1_IMM8, 0, &cpu_recomp_blocks); /*ADD [cpu_recomp_blocks], 1*/
        codegen_addbyte(block, 1);

        /*Is there something to do before the next one? The checks are those of exec386_dynarec_run(),
          CACHE_ON() with them.*/
        host_x86_TEST32_REG(block, REG_EAX, REG_EAX);
        to_c[to_c_nr++] = jump_to(block, JCC_LE);
        op_var(block, OP_MOVZX_REG_RM16, REG_EDX, &cpu_state.flags);
        op_var(block, OP_TEST8_IMM8, 0, &cpu_state.abrt);
        codegen_addbyte(block, 0xff);
        to_c[to_c_nr++] = jump_to(block, JCC_NZ);
        op_var(block, OP_TEST8_IMM8, 0, &cpu_state.smi_pending);
        codegen_addbyte(block, 0xff);
        to_c[to_c_nr++] = jump_to(block, JCC_NZ);
        op_var(block, OP_TEST8_IMM8, 0, (uint8_t *)&cr0 + 3);
        codegen_addbyte(block, 0x40); /*CR0.CD*/
        to_c[to_c_nr++] = jump_to(block, JCC_NZ);
        host_x86_TEST32_REG_IMM(block, REG_EDX, T_FLAG);
        to_c[to_c_nr++] = jump_to(block, JCC_NZ);
        op_var(block, OP_GROUP1_IMM8, 7, &cpu_apic_active); /*CMP [cpu_apic_active], 0*/
        codegen_addbyte(block, 0);
        apic = jump_to(block, JCC_NZ);
        op_var(block, OP_GROUP1_IMM8, 7, &nmi); /*CMP [nmi], 0*/
        codegen_addbyte(block, 0);
        nmi_raised = jump_to(block, JCC_NZ);
        nmi_checked = &block_write_data[block_pos];
        host_x86_TEST32_REG_IMM(block, REG_EDX, I_FLAG);
        no_irq = jump_to(block, JCC_Z);
        op_var(block, OP_GROUP1_IMM8, 7, &pic_intpending); /*CMP [pic_intpending], 0*/
        codegen_addbyte(block, 0);
        to_c[to_c_nr++] = jump_to(block, JCC_NZ);

        /*The next block: ESI is its linear address, ECX CS's base*/
        jump_here(&no_irq, 1);
        jump_here(&enter_lookup, 1);
        lookup = &block_write_data[block_pos];
        op_var(block, OP_MOV_REG_RM, REG_ECX, &cs);
        op_var(block, OP_MOV_REG_RM, REG_ESI, &cpu_state.pc);
        host_x86_ADD32_REG_REG(block, REG_ESI, REG_ECX);

        /*EDI = its physical address, as get_phys() gives it*/
        host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
        op_var(block, OP_XOR_REG_RM, REG_EDI, &get_phys_virt);
        host_x86_CMP32_REG_IMM(block, REG_EDI, 0xfff);
        other_page = jump_to(block, JCC_A);
        host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
        host_x86_AND32_REG_IMM(block, REG_EDI, 0xfff);
        op_var(block, OP_OR_REG_RM, REG_EDI, &get_phys_phys);

        /*RAX = the block codeblock_hash[] has for it. It runs if it is the one wanted (code past the
          end of RAM has none), it is translated and within one page, and nothing wrote to its code:
          the checks of exec_recompiler().*/
        have_phys = &block_write_data[block_pos];
        host_x86_MOV32_REG_REG(block, REG_EAX, REG_EDI);
        host_x86_AND32_REG_IMM(block, REG_EAX, HASH_MASK);
        codegen_alloc_bytes(block, 5);
        codegen_addbyte4(block, 0x41, 0x0f, 0xb7, 0x04); /*MOVZX EAX, W[R14 + RAX*2]*/
        codegen_addbyte(block, 0x46);
        host_x86_SHL32_IMM(block, REG_EAX, CODEBLOCK_SHIFT);
        codegen_alloc_bytes(block, 3);
        codegen_addbyte3(block, 0x4c, 0x01, 0xe8); /*ADD RAX, R13*/
        op_block(block, OP_CMP_RM_REG, REG_ESI, offsetof(codeblock_t, pc));
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);
        op_block(block, OP_CMP_RM_REG, REG_EDI, offsetof(codeblock_t, phys));
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);
        op_block(block, OP_CMP_RM_REG, REG_ECX, offsetof(codeblock_t, _cs));
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);

        op_block(block, OP_MOVZX_REG_RM16, REG_EDX, offsetof(codeblock_t, flags));
        host_x86_MOV32_REG_REG(block, REG_ECX, REG_EDX);
        host_x86_AND32_REG_IMM(block, REG_ECX, CODEBLOCK_WAS_RECOMPILED | CODEBLOCK_IN_DIRTY_LIST | CODEBLOCK_HAS_PAGE2);
        host_x86_CMP32_REG_IMM(block, REG_ECX, CODEBLOCK_WAS_RECOMPILED);
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);

        /*The same mode (CPU_STATUS_FLAGS), and nothing it took for granted has changed: the bits of
          CPU_STATUS_MASK set now were set when it was translated*/
        op_var(block, OP_MOVZX_REG_RM16, REG_ECX, &cpu_cur_status);
        op_block(block, OP_MOVZX_REG_RM16, REG_ESI, offsetof(codeblock_t, status));
        host_x86_XOR32_REG_REG(block, REG_ESI, REG_ECX);
        host_x86_OR32_REG_IMM(block, REG_ECX, CPU_STATUS_FLAGS);
        host_x86_TEST32_REG(block, REG_ESI, REG_ECX);
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);

        host_x86_TEST32_REG_IMM(block, REG_EDX, CODEBLOCK_STATIC_TOP);
        any_top = jump_to(block, JCC_Z);
        op_var(block, OP_MOV_REG_RM, REG_ECX, &cpu_state.TOP);
        host_x86_AND32_REG_IMM(block, REG_ECX, 7);
        op_block(block, OP_CMP8_RM_REG, REG_ECX, offsetof(codeblock_t, TOP));
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);
        jump_here(&any_top, 1);

        op_block(block, OP_64 | OP_MOV_REG_RM, REG_ECX, offsetof(codeblock_t, dirty_mask));
        codegen_alloc_bytes(block, 3);
        codegen_addbyte3(block, 0x48, 0x8b, 0x09); /*MOV RCX, [RCX]*/
        op_block(block, OP_64 | OP_TEST_RM_REG, REG_ECX, offsetof(codeblock_t, page_mask));
        not_found[not_found_nr++] = jump_to(block, JCC_NZ);
        op_block(block, OP_JMP_RM, 4, offsetof(codeblock_t, data));

        /*Not in the page of the last one: from the TLB of reads, or with no paging*/
        jump_here(&other_page, 1);
        op_var(block, OP_TEST8_IMM8, 0, (uint8_t *)&cr0 + 3);
        codegen_addbyte(block, 0x80); /*CR0.PG*/
        not_paging = jump_to(block, JCC_Z);
        host_x86_MOV32_REG_REG(block, REG_EAX, REG_ESI);
        host_x86_SHR32_IMM(block, REG_EAX, 12);
        codegen_alloc_bytes(block, 8);
        codegen_addbyte4(block, 0x49, 0x8b, 0x3c, 0xc7); /*MOV RDI, [R15 + RAX*8]*/
        codegen_addbyte4(block, 0x48, 0x83, 0xff, 0xff); /*CMP RDI, -1*/
        not_found[not_found_nr++] = jump_to(block, JCC_Z);
        codegen_alloc_bytes(block, 3);
        codegen_addbyte3(block, 0x48, 0x01, 0xf7); /*ADD RDI, RSI*/
        op_var(block, OP_64 | OP_SUB_REG_RM, REG_EDI, &ram);
        paged = jump_to(block, JUMP);
        jump_here(&not_paging, 1);
        host_x86_MOV32_REG_REG(block, REG_EDI, REG_ESI);
        op_var(block, OP_AND_REG_RM, REG_EDI, &rammask);
        jump_here(&paged, 1);
        op_var(block, OP_MOV_RM_REG, REG_ESI, &get_phys_virt);
        host_x86_MOV32_REG_REG(block, REG_EAX, REG_EDI);
        host_x86_AND32_REG_IMM(block, REG_EAX, ~0xfff);
        op_var(block, OP_MOV_RM_REG, REG_EAX, &get_phys_phys);
        host_x86_JMP(block, have_phys);

        /*The NMI pin is up: not blocked by the board or by the CPU?*/
        jump_here(&nmi_raised, 1);
        op_var(block, OP_GROUP1_IMM8, 7, &nmi_mask);
        codegen_addbyte(block, 0);
        host_x86_JZ(block, nmi_checked);
        op_var(block, OP_GROUP1_IMM8, 7, &nmi_enable);
        codegen_addbyte(block, 0);
        host_x86_JZ(block, nmi_checked);
        jump_here(to_c, to_c_nr);
        to_c_nr = 0;
        host_x86_MOV32_REG_IMM(block, REG_EAX, 1);
        codegen_backend_restore_regs(block);
        host_x86_RET(block);

        /*It is asked only if it has something, or a pin of the board is up (cpu_irq.h)*/
        jump_here(&apic, 1);
        op_var(block, OP_GROUP1_IMM8, 7, &cpu_apic_waiting[smp_cpu]);
        codegen_addbyte(block, 0);
        apic_asked[0] = jump_to(block, JCC_NZ);
        op_var(block, OP_GROUP1_IMM8, 7, &pic_intpending);
        codegen_addbyte(block, 0);
        apic_asked[1] = jump_to(block, JCC_NZ);
        op_var(block, OP_GROUP1_IMM8, 7, &nmi);
        codegen_addbyte(block, 0);
        host_x86_JZ(block, lookup);
        jump_here(apic_asked, 2);
        host_x86_CALL(block, (void *)apic_event_pending);
        host_x86_TEST32_REG(block, REG_EAX, REG_EAX);
        host_x86_JZ(block, lookup);
        host_x86_MOV32_REG_IMM(block, REG_EAX, 1);
        codegen_backend_restore_regs(block);
        host_x86_RET(block);

        jump_here(not_found, not_found_nr);
        host_x86_XOR32_REG_REG(block, REG_EAX, REG_EAX);
        codegen_backend_restore_regs(block);
        host_x86_RET(block);

        codegen_gpf_rout = &block_write_data[block_pos];
#if WIN64
        host_x86_XOR32_REG_REG(block, REG_ECX, REG_ECX);
        host_x86_XOR32_REG_REG(block, REG_EDX, REG_EDX);
#else
        host_x86_XOR32_REG_REG(block, REG_EDI, REG_EDI);
        host_x86_XOR32_REG_REG(block, REG_ESI, REG_ESI);
#endif
        host_x86_CALL(block, (void *)x86gpf);
        host_x86_JMP(block, codegen_exit_rout);
}

/*The guest's flags. The last operation that set them is kept (cpu_state.flags_op, flags_op1, flags_op2
  and flags_res) and the flags are worked out when something needs them, which recompiled code does
  often. x86_flags.h has them in C; here the host does the operation again and gives its own flags,
  which are the guest's. test-386 check flags compares the two.*/

/*Instructions on EAX, ECX and EDX; size 0 8 bits, 1 16 bits, 2 32 bits*/
#define RR_ADD 0x01
#define RR_ADC 0x11
#define RR_SBB 0x19
#define RR_AND 0x21
#define RR_SUB 0x29
#define RR_CMP 0x39
#define RR_TEST 0x85
#define SHIFT_ROR 1
#define SHIFT_SHL 4
#define SHIFT_SHR 5
#define SHIFT_SAR 7

static void op_reg_reg(codeblock_t *block, int op, int size, int dst_reg, int src_reg) {
        codegen_alloc_bytes(block, 3);
        if (size == 1)
                codegen_addbyte(block, 0x66);
        codegen_addbyte2(block, size ? op : op - 1, 0xc0 | dst_reg | (src_reg << 3));
}

/*A shift of dst_reg by 1, or 32 bits of it by CL*/
static void op_shift_1(codeblock_t *block, int op, int size, int dst_reg) {
        codegen_alloc_bytes(block, 3);
        if (size == 1)
                codegen_addbyte(block, 0x66);
        codegen_addbyte2(block, size ? 0xd1 : 0xd0, 0xc0 | (op << 3) | dst_reg);
}
static void op_shift_cl(codeblock_t *block, int op, int dst_reg) {
        codegen_alloc_bytes(block, 2);
        codegen_addbyte2(block, 0xd3, 0xc0 | (op << 3) | dst_reg);
}

/*dst_reg = the host's flags, those of mask*/
static void host_flags(codeblock_t *block, int dst_reg, int mask) {
        codegen_alloc_bytes(block, 2);
        codegen_addbyte2(block, 0x9c, 0x58 | dst_reg); /*PUSHFQ; POP dst_reg*/
        host_x86_AND32_REG_IMM(block, dst_reg, mask);
}

#define ALL_FLAGS (C_FLAG | P_FLAG | A_FLAG | Z_FLAG | N_FLAG | V_FLAG)

/*A routine that gives EAX = the guest's flags after operation op, and changes ECX and EDX only*/
static void build_flags_of(codeblock_t *block, int op) {
        int size = (op - 1) % 3, kept = ~ALL_FLAGS;
        int sign_bit = (8 << size) - 1;

        if (op == FLAGS_UNKNOWN) {
                op_var(block, OP_MOVZX_REG_RM16, REG_EAX, &cpu_state.flags);
                host_x86_RET(block);
                return;
        }

        switch (op - size) {
        case FLAGS_ZN8:
        case FLAGS_ROL8:
        case FLAGS_ROR8:
                op_var(block, OP_MOV_REG_RM, REG_EAX, &cpu_state.flags_res);
                break;
        default:
                op_var(block, OP_MOV_REG_RM, REG_EAX, &cpu_state.flags_op1);
                op_var(block, OP_MOV_REG_RM, REG_ECX, &cpu_state.flags_op2);
                break;
        }

        switch (op - size) {
        case FLAGS_ZN8:
                op_reg_reg(block, RR_TEST, size, REG_EAX, REG_EAX);
                host_flags(block, REG_EAX, P_FLAG | Z_FLAG | N_FLAG);
                break;
        case FLAGS_ADD8:
                op_reg_reg(block, RR_ADD, size, REG_EAX, REG_ECX);
                host_flags(block, REG_EAX, ALL_FLAGS);
                break;
        case FLAGS_SUB8:
                op_reg_reg(block, RR_CMP, size, REG_EAX, REG_ECX);
                host_flags(block, REG_EAX, ALL_FLAGS);
                break;
        case FLAGS_INC8:
                op_reg_reg(block, RR_ADD, size, REG_EAX, REG_ECX);
                host_flags(block, REG_EAX, ALL_FLAGS & ~C_FLAG);
                kept |= C_FLAG;
                break;
        case FLAGS_DEC8:
                op_reg_reg(block, RR_CMP, size, REG_EAX, REG_ECX);
                host_flags(block, REG_EAX, ALL_FLAGS & ~C_FLAG);
                kept |= C_FLAG;
                break;

        /*The carry it was done with is what makes the result differ from op1 + op2 or op1 - op2*/
        case FLAGS_ADC8:
                op_var(block, OP_MOV_REG_RM, REG_EDX, &cpu_state.flags_res);
                op_reg_reg(block, RR_SUB, 2, REG_EDX, REG_EAX);
                op_reg_reg(block, RR_SUB, 2, REG_EDX, REG_ECX);
                op_shift_1(block, SHIFT_SHR, 2, REG_EDX);
                op_reg_reg(block, RR_ADC, size, REG_EAX, REG_ECX);
                host_flags(block, REG_EAX, ALL_FLAGS);
                break;
        case FLAGS_SBC8:
                host_x86_MOV32_REG_REG(block, REG_EDX, REG_EAX);
                op_reg_reg(block, RR_SUB, 2, REG_EDX, REG_ECX);
                op_var(block, OP_SUB_REG_RM, REG_EDX, &cpu_state.flags_res);
                op_shift_1(block, SHIFT_SHR, 2, REG_EDX);
                op_reg_reg(block, RR_SBB, size, REG_EAX, REG_ECX);
                host_flags(block, REG_EAX, ALL_FLAGS);
                break;

        /*Of the shifts, C and V from the operands, the last bit shifted on its own; the others from the
          result, which SHLD and SHRD fill with bits of another register*/
        case FLAGS_SHL8:
                host_x86_SUB32_REG_IMM(block, REG_ECX, 1);
                op_shift_cl(block, SHIFT_SHL, REG_EAX);
                op_reg_reg(block, RR_ADD, size, REG_EAX, REG_EAX);
                host_flags(block, REG_EDX, C_FLAG | V_FLAG);
                break;
        case FLAGS_SHR8:
                host_x86_SUB32_REG_IMM(block, REG_ECX, 1);
                host_x86_MOV32_REG_REG(block, REG_EDX, REG_EAX);
                host_x86_SHR32_IMM(block, REG_EDX, sign_bit);
                op_shift_cl(block, SHIFT_SHR, REG_EAX);
                host_x86_AND32_REG_IMM(block, REG_EAX, C_FLAG);
                codegen_alloc_bytes(block, 6);
                codegen_addbyte2(block, 0xf7, 0xd9); /*NEG ECX: carry unless it was a shift by 1*/
                codegen_addbyte2(block, 0x19, 0xc9); /*SBB ECX, ECX*/
                codegen_addbyte2(block, 0xf7, 0xd1); /*NOT ECX*/
                host_x86_AND32_REG_REG(block, REG_EDX, REG_ECX);
                host_x86_AND32_REG_IMM(block, REG_EDX, 1);
                host_x86_SHL32_IMM(block, REG_EDX, 11); /*V_FLAG*/
                host_x86_OR32_REG_REG(block, REG_EDX, REG_EAX);
                break;
        case FLAGS_SAR8:
                if (size == 0)
                        host_x86_MOVSX_REG_32_8(block, REG_EAX, REG_EAX);
                else if (size == 1)
                        host_x86_MOVSX_REG_32_16(block, REG_EAX, REG_EAX);
                host_x86_SUB32_REG_IMM(block, REG_ECX, 1);
                op_shift_cl(block, SHIFT_SAR, REG_EAX);
                host_x86_AND32_REG_IMM(block, REG_EAX, C_FLAG);
                host_x86_MOV32_REG_REG(block, REG_EDX, REG_EAX);
                break;

        /*The rotates, C and V only: another by 1 gives them*/
        case FLAGS_ROL8:
                op_shift_1(block, SHIFT_ROR, size, REG_EAX);
                host_flags(block, REG_EAX, C_FLAG | V_FLAG);
                kept = ~(C_FLAG | V_FLAG);
                break;
        case FLAGS_ROR8:
                op_reg_reg(block, RR_ADD, size, REG_EAX, REG_EAX);
                host_flags(block, REG_EAX, C_FLAG | V_FLAG);
                kept = ~(C_FLAG | V_FLAG);
                break;
        }

        if (op >= FLAGS_SHL8 && op <= FLAGS_SAR32) {
                op_var(block, OP_MOV_REG_RM, REG_EAX, &cpu_state.flags_res);
                op_reg_reg(block, RR_TEST, size, REG_EAX, REG_EAX);
                host_flags(block, REG_EAX, P_FLAG | Z_FLAG | N_FLAG);
                host_x86_OR32_REG_REG(block, REG_EAX, REG_EDX);
        }

        op_var(block, OP_MOVZX_REG_RM16, REG_ECX, &cpu_state.flags);
        host_x86_AND32_REG_IMM(block, REG_ECX, kept);
        host_x86_OR32_REG_REG(block, REG_EAX, REG_ECX);
        host_x86_RET(block);
}

static void build_flags_routines(codeblock_t *block) {
        static const uint8_t flag_shift[FLAGS_ROUT_NR] = {
                [FLAGS_ROUT_CF_SET] = 0, [FLAGS_ROUT_PF_SET] = 2, [FLAGS_ROUT_ZF_SET] = 6, [FLAGS_ROUT_NF_SET] = 7, [FLAGS_ROUT_VF_SET] = 11};
        void *of[FLAGS_SBC32 + 1], *table;
        int c;

        for (c = FLAGS_UNKNOWN; c <= FLAGS_SBC32; c++) {
                codegen_alloc_bytes(block, 200); /*in one piece*/
                of[c] = &block_write_data[block_pos];
                build_flags_of(block, c);
        }

        codegen_alloc_bytes(block, sizeof(of) + 8);
        while (block_pos & 7)
                host_x86_NOP(block);
        table = &block_write_data[block_pos];
        for (c = FLAGS_UNKNOWN; c <= FLAGS_SBC32; c++)
                codegen_addquad(block, (uintptr_t)of[c]);

        for (c = 0; c < FLAGS_ROUT_NR; c++) {
                codegen_alloc_bytes(block, 100);
                codegen_flags_rout[c] = &block_write_data[block_pos];
                op_var(block, OP_MOV_REG_RM, REG_EAX, &cpu_state.flags_op);
                host_x86_MOV64_REG_IMM(block, REG_RCX, (uintptr_t)table);
                codegen_addbyte3(block, 0xff, 0x14, 0xc1); /*CALL [RCX + RAX*8]*/
                switch (c) {
                case FLAGS_ROUT_flags_rebuild:
                        op_var(block, OP_16 | OP_MOV_RM_REG, REG_EAX, &cpu_state.flags);
                        host_x86_XOR32_REG_REG(block, REG_EAX, REG_EAX); /*FLAGS_UNKNOWN*/
                        op_var(block, OP_MOV_RM_REG, REG_EAX, &cpu_state.flags_op);
                        break;
                case FLAGS_ROUT_flags_rebuild_c:
                        op_var(block, OP_MOVZX_REG_RM16, REG_ECX, &cpu_state.flags);
                        host_x86_AND32_REG_IMM(block, REG_EAX, C_FLAG);
                        host_x86_AND32_REG_IMM(block, REG_ECX, ~C_FLAG);
                        host_x86_OR32_REG_REG(block, REG_EAX, REG_ECX);
                        op_var(block, OP_16 | OP_MOV_RM_REG, REG_EAX, &cpu_state.flags);
                        break;
                default: /*1 or 0*/
                        if (flag_shift[c])
                                host_x86_SHR32_IMM(block, REG_EAX, flag_shift[c]);
                        host_x86_AND32_REG_IMM(block, REG_EAX, 1);
                        break;
                }
                host_x86_RET(block);
        }
}

void codegen_backend_build_routines(codeblock_t *block) {
        build_dispatcher(block);
        build_flags_routines(block);
}

#endif
