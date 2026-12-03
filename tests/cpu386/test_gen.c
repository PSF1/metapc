/*
  Random programs for the 386-and-later core tests.

  A program is a ring of chunks of random instructions, run either in the
  32-bit protected mode that programs.S sets up, with a GDT of its own, or
  in real mode (16-bit code, operands and addresses; one seed in six), or
  in virtual 8086 mode (the same code; one seed in six, see
  gen_program_v86()), or in 16-bit protected mode at CPL 0 or 3 (the same
  code again; one seed in twelve, see gen_program_pm16()).
  Every chunk starts by saying where to resume if an exception happens,
  resets the stack pointer and the data segment registers and points
  EBX, ESI, EDI and EBP into the data, so most memory operands land there;
  the rest of the registers and the flags keep whatever the program left in
  them. Every exception vector goes to a handler that notes the vector and
  resumes at the next chunk, so faults (divide errors, #UD, #GP from writing
  through CS or a read-only segment, limit checks, offsets past 64 KB in
  real mode, loads of bad selectors, ...) are tested too. Instructions use
  the other operand size (0x66) and address size (0x67) now and then, and
  load the data segment registers with selectors of limited, read-only,
  expand-down and 16-bit segments.

  Nothing in a program depends on time (no RDTSC, no interrupts), so two
  cores that behave the same leave the same state after the same number of
  instructions, whatever cycle counts they use.

  Layout in RAM, protected mode:
    0x001000  IDT (256 interrupt gates)
    0x001800  IDTR, then the GDTR and the GDT
    0x002000  handler stubs, 16 bytes per vector
    0x003000  common handler
    0x003100  RESUME (where the handler goes), LASTVEC (the last vector)
    0x010000  the program: entry code, then the chunks
    0x09e000  stack top
    0x100000  data (random, filled by the test)
  Real mode: the IVT at 0, the program, its handlers and the resume address
  in segment TEST_RM_CS (see gen_program_rm()), the data in segments 0x2000
  to 0x3fff, the stack at 9000:E000 (the same linear stack area).
*/
#include <stdint.h>
#include <string.h>

#include "test_386.h"

#define IDT_ADDR 0x1000
#define IDTR_ADDR 0x1800
#define GDTR_ADDR 0x18f0
#define GDT_ADDR 0x1900
#define STUBS_ADDR 0x2000
#define COMMON_ADDR 0x3000
#define RESUME_ADDR 0x3100
#define LASTVEC_ADDR 0x3104
#define PM_STACK_PTR 0x3220 /* the flat stack the 32-bit handler loads: STACK_TOP, 0x10 */
#define PROGRAM_ADDR TEST_PROGRAM_ENTRY
#define PROGRAM_END 0x90000
#define STACK_TOP 0x9e000
#define DATA_ADDR 0x100000
#define DATA_SIZE 0x60000

static uint32_t rng;

static uint32_t rnd(void) {
        /* xorshift32 */
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}
static uint32_t rnd_below(uint32_t n) { return rnd() % n; }

/* Leave out what the C dynarec gets wrong (test_cdiff.c) */
int test_gen_cdiff;
static int chance(int percent) { return (int)rnd_below(100) < percent; }

typedef struct buf_t {
        uint8_t *p;
        uint32_t addr; /* address of p[0] in the emulated machine */
        int len;
} buf_t;

static void b8(buf_t *b, uint32_t v) { b->p[b->len++] = v; }
static void b16(buf_t *b, uint32_t v) {
        b8(b, v);
        b8(b, v >> 8);
}
static void b32(buf_t *b, uint32_t v) {
        b16(b, v);
        b16(b, v >> 16);
}

/* ---- The mode of the program ---- */

static int gen_rm;   /* real mode: 16-bit code, operands and addresses */
static int cur_a32;  /* the instruction being generated uses 32-bit addresses */
static int gen_paging; /* protected mode with paging on */
/* 16-bit protected mode: the real mode code, with selectors that stand for
   the real mode segment values (see gen_program_pm16()); seg_bits are the
   table indicator and RPL bits of the data selectors */
static int gen_pm16, seg_bits;
/* 32-bit protected mode at CPL 3 (gen_program_pm()); any program running
   outside CPL 0 (V86, CPL 3); the table indicator of the 16-bit protected
   mode selectors; the code and stack selectors the program runs with */
static int gen_cpl3, gen_ring3, gen_tab_bits;
static uint16_t gen_code_sel, gen_ss_sel;

/* The default operand size of the code */
static int def_size(void) { return gen_rm ? 2 : 4; }

/* A value of the default operand size (immediates, jump offsets) */
static void bdef(buf_t *b, uint32_t v) {
        if (gen_rm)
                b16(b, v);
        else
                b32(b, v);
}

/* An address in the data: an offset in the data segments in real mode, a
   linear address in protected mode. */
static uint32_t data_pointer(void) {
        if (gen_rm)
                return 0x1000 + rnd_below(0xe000);
        if (gen_paging && chance(10))
                return DATA_ADDR + DATA_SIZE + 0x10000 + rnd_below(0x1000); /* DATA_ALIAS */
        return DATA_ADDR + 0x1000 + rnd_below(DATA_SIZE - 0x2000);
}

/* ---- Operands ---- */

/* A register that may be written: anything but ESP (4), so the stack stays
   where the chunk put it. */
static int dst_reg(void) {
        int r;
        do
                r = rnd_below(8);
        while (r == 4);
        return r;
}

static uint32_t rnd_imm(int size) {
        switch (rnd_below(4)) {
        case 0:
                return rnd_below(4);
        case 1:
                return size == 1 ? 0x80 : (size == 2 ? 0x8000 : 0x80000000);
        case 2:
                return (uint32_t)-1 - rnd_below(3);
        default:
                return rnd();
        }
}

static void imm(buf_t *b, int size) {
        uint32_t v = rnd_imm(size);
        if (size == 1)
                b8(b, v);
        else if (size == 2)
                b16(b, v);
        else
                b32(b, v);
}

/* ModR/M (and SIB and displacement) for a memory operand based on one of the
   pointer registers, with reg in the middle field. */
static void modrm_mem(buf_t *b, int reg) {
        static const int bases[4] = {3, 5, 6, 7}; /* EBX EBP ESI EDI */
        int mod = rnd_below(3), base = bases[rnd_below(4)];

        if (!cur_a32) {
                /* 16-bit: [BX+SI], [BX+DI], [BP+SI], [BP+DI], [SI], [DI], [BP] or
                   [disp16], [BX], with a displacement */
                int rm = rnd_below(8);
                b8(b, (mod << 6) | (reg << 3) | rm);
                if (mod == 0 && rm == 6)
                        b16(b, 0x1000 + rnd_below(0xe000));
                else if (mod == 1)
                        b8(b, rnd_below(256));
                else if (mod == 2)
                        b16(b, rnd_below(0x2000) - 0x1000);
                return;
        }

        if (chance(25)) {
                /* SIB: base + index * scale, the index any register but ESP,
                   or none */
                int index = rnd_below(8), scale = rnd_below(4);
                if (mod == 0 && base == 5)
                        mod = 1;
                b8(b, (mod << 6) | (reg << 3) | 4);
                b8(b, (scale << 6) | (index << 3) | base);
                /* the index registers hold anything: keep the address near
                   the base most of the time by using no index */
                if (index != 4 && !chance(20))
                        b->p[b->len - 1] = (scale << 6) | (4 << 3) | base;
        } else {
                if (mod == 0 && base == 5)
                        mod = 1;
                b8(b, (mod << 6) | (reg << 3) | base);
        }
        if (mod == 1)
                b8(b, rnd_below(256));
        else if (mod == 2)
                b32(b, (rnd_below(0x2000) - 0x1000));
}

/* r/m operand: a register (written to if dst) or memory. */
static void modrm_rm(buf_t *b, int reg, int dst, int byte) {
        if (chance(50)) {
                int rm = (dst && !byte) ? dst_reg() : (int)rnd_below(8);
                b8(b, 0xc0 | (reg << 3) | rm);
        } else
                modrm_mem(b, reg);
}

static void seg_prefix(buf_t *b) {
        static const uint8_t prefixes[6] = {0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65};
        if (chance(8))
                b8(b, prefixes[rnd_below(6)]); /* a write through CS raises #GP */
}

/* Operand size for an instruction with 16/32-bit forms: returns 2 or 4,
   emitting the 0x66 prefix when it is not the code's default. */
static int opsize(buf_t *b) {
        if (chance(25)) {
                b8(b, 0x66);
                return 6 - def_size();
        }
        return def_size();
}

/* ---- Instructions ---- */

/* A selector or segment value for the instructions that load or check one:
   mostly ones that are valid in the program's mode, and some that fault. */
static uint16_t rnd_selector(void) {
        static const uint16_t pm0[10] = {0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x00, 0x48, 0x08};
        static const uint16_t pm3[12] = {0x5b, 0x1b, 0x23, 0x2b, 0x33, 0x3b, 0x43, 0x00, 0x4b, 0x13, 0x53, 0x0b};
        static const uint16_t rm[5] = {0x2000, 0x2800, 0x3000, TEST_RM_CS, 0x9000};

        if (!gen_rm)
                return gen_cpl3 ? pm3[rnd_below(12)] : pm0[rnd_below(10)];
        if (!gen_pm16)
                return chance(10) ? rnd() : rm[rnd_below(5)];
        switch (rnd_below(10)) {
        case 0:
                return 0x2000 | seg_bits;
        case 1:
                return 0x2800 | seg_bits;
        case 2:
                return 0x3000 | seg_bits;
        case 3:
                return gen_code_sel;
        case 4:
                return gen_ss_sel;
        case 5:
                return chance(50) ? 0x48 : 0x50; /* the TSS, the LDT */
        case 6:
                return 0x1800 | gen_tab_bits | 3; /* the call gate */
        case 7:
                return 0x1810 | gen_tab_bits; /* the CPL 0 code segment */
        case 8:
                return 0;
        default:
                return rnd();
        }
}

/* A stack segment for MOV SS and LSS: the program's own, one of the other
   size (16-bit at CPL 0 in 32-bit code, 32-bit in 16-bit protected mode),
   and some that fault (read-only, DPL other than CPL, null) */
static uint16_t rnd_stack_selector(void) {
        static const uint16_t pm[5] = {0x10, 0x30, 0x18, 0x28, 0x20};
        static const uint16_t rm[3] = {0x9000, 0x2000, 0x3000};

        if (!gen_rm) {
                uint16_t v = pm[rnd_below(5)];
                if (gen_cpl3)
                        return v == 0x10 ? 0x5b : (v | 3);
                return v;
        }
        if (!gen_pm16)
                return rm[rnd_below(3)];
        switch (rnd_below(4)) {
        case 0:
                return gen_ss_sel;
        case 1:
                return 0x9800 | gen_tab_bits | (gen_ss_sel & 3);
        case 2:
                return 0x2000 | seg_bits;
        default:
                return 0;
        }
}

/* PUSH and POP of registers (not ESP), so they run on the new stack in the
   same block */
static void gen_stack_ops(buf_t *b) {
        int n = 1 + rnd_below(4);

        while (n-- > 0) {
                if (chance(50))
                        opsize(b);
                b8(b, (chance(50) ? 0x50 : 0x58) + dst_reg());
        }
}

/* mov ax, v */
static void mov_ax(buf_t *b, uint16_t v) {
        if (!gen_rm)
                b8(b, 0x66);
        b8(b, 0xb8);
        b16(b, v);
}

static void gen_insn(buf_t *b, int depth);
static int depth_guard_reached(void);
static int gen_depth; /* > 0 while generating the instruction a jump goes over */

static void gen_alu(buf_t *b) {
        int op = rnd_below(8), form = rnd_below(6), size;

        seg_prefix(b);
        switch (form) {
        case 0: /* r/m8, r8 */
                b8(b, op * 8);
                modrm_rm(b, rnd_below(8), 1, 1);
                break;
        case 1: /* r/m, r */
                opsize(b);
                b8(b, op * 8 + 1);
                modrm_rm(b, rnd_below(8), op != 7, 0);
                break;
        case 2: /* r8, r/m8 */
                b8(b, op * 8 + 2);
                modrm_rm(b, rnd_below(8), 0, 1);
                break;
        case 3: /* r, r/m */
                opsize(b);
                b8(b, op * 8 + 3);
                modrm_rm(b, op == 7 ? rnd_below(8) : dst_reg(), 0, 0);
                break;
        case 4: /* AL, imm8 */
                b8(b, op * 8 + 4);
                imm(b, 1);
                break;
        default: /* eAX, imm */
                size = opsize(b);
                b8(b, op * 8 + 5);
                imm(b, size);
                break;
        }
}

static void gen_group1(buf_t *b) {
        int op = rnd_below(8), size;

        seg_prefix(b);
        switch (rnd_below(3)) {
        case 0:
                b8(b, 0x80);
                modrm_rm(b, op, 1, 1);
                imm(b, 1);
                break;
        case 1:
                size = opsize(b);
                b8(b, 0x81);
                modrm_rm(b, op, op != 7, 0);
                imm(b, size);
                break;
        default:
                opsize(b);
                b8(b, 0x83);
                modrm_rm(b, op, op != 7, 0);
                imm(b, 1);
                break;
        }
}

/* One or two instructions that set the flags, for a condition right after
   them to read (a translator may work the condition out from the
   instruction that set them): ALU operations (ADC and SBB read the flags
   of the one before), CMP and TEST, INC and DEC (which keep CF). */
static void gen_flags_set(buf_t *b) {
        switch (rnd_below(5)) {
        case 0:
                gen_alu(b);
                break;
        case 1:
                gen_group1(b);
                break;
        case 2: /* INC/DEC r, maybe after an ALU operation */
                if (chance(50))
                        gen_alu(b);
                opsize(b);
                b8(b, (chance(50) ? 0x40 : 0x48) + dst_reg());
                break;
        case 3: /* TEST r/m, r */
                if (chance(50)) {
                        b8(b, 0x84);
                        modrm_rm(b, rnd_below(8), 0, 1);
                } else {
                        opsize(b);
                        b8(b, 0x85);
                        modrm_rm(b, rnd_below(8), 0, 0);
                }
                break;
        default: /* two ALU operations: ADC/SBB read what the first leaves */
                gen_alu(b);
                gen_alu(b);
                break;
        }
}

static void gen_mov(buf_t *b) {
        int size;

        seg_prefix(b);
        switch (rnd_below(8)) {
        case 0:
                b8(b, 0x88);
                modrm_rm(b, rnd_below(8), 1, 1);
                break;
        case 1:
                opsize(b);
                b8(b, 0x89);
                modrm_rm(b, rnd_below(8), 1, 0);
                break;
        case 2:
                b8(b, 0x8a);
                modrm_rm(b, rnd_below(8), 0, 1);
                break;
        case 3:
                opsize(b);
                b8(b, 0x8b);
                modrm_rm(b, dst_reg(), 0, 0);
                break;
        case 4:
                b8(b, 0xb0 + rnd_below(8));
                imm(b, 1);
                break;
        case 5:
                size = opsize(b);
                b8(b, 0xb8 + dst_reg());
                imm(b, size);
                break;
        case 6:
                b8(b, 0xc6);
                modrm_rm(b, 0, 1, 1);
                imm(b, 1);
                break;
        default:
                size = opsize(b);
                b8(b, 0xc7);
                modrm_rm(b, 0, 1, 0);
                imm(b, size);
                break;
        }
}

/* x87, MMX and 3DNow! (the K6-2+ has all three) */
static void gen_fpu(buf_t *b) {
        switch (rnd_below(4)) {
        case 0: /* x87 with a memory operand */
        {
                static const uint8_t forms[][2] = {
                        {0xd9, 0}, {0xd9, 2}, {0xd9, 3}, {0xd9, 7}, {0xdd, 0}, {0xdd, 2}, {0xdd, 3},
                        {0xdb, 0}, {0xdb, 2}, {0xdb, 3}, {0xdf, 0}, {0xd8, 0}, {0xd8, 1}, {0xd8, 2},
                        {0xd8, 3}, {0xd8, 4}, {0xd8, 5}, {0xd8, 6}, {0xd8, 7}, {0xdc, 0}, {0xdc, 1},
                        {0xdc, 4}, {0xdc, 6}, {0xda, 0}, {0xde, 1},
                };
                int f = rnd_below(sizeof(forms) / sizeof(forms[0]));
                seg_prefix(b);
                b8(b, forms[f][0]);
                modrm_mem(b, forms[f][1]);
                break;
        }
        case 1: /* x87 on registers */
        {
                static const uint8_t ops[][2] = {
                        {0xd8, 0xc0}, {0xd8, 0xc8}, {0xd8, 0xe0}, {0xd8, 0xf0}, {0xd9, 0xc0}, {0xd9, 0xc8},
                        {0xdd, 0xd8}, {0xde, 0xc0}, {0xdc, 0xc8},
                };
                static const uint8_t one[][2] = {
                        {0xd9, 0xe0}, {0xd9, 0xe1}, {0xd9, 0xe8}, {0xd9, 0xee}, {0xd9, 0xfa}, {0xdf, 0xe0},
                        {0xdb, 0xe3}, {0xd9, 0xf7}, {0xd9, 0xe4}, {0xd9, 0xeb},
                };
                if (chance(60)) {
                        int f = rnd_below(sizeof(ops) / sizeof(ops[0]));
                        b8(b, ops[f][0]);
                        b8(b, ops[f][1] + rnd_below(8));
                } else {
                        int f = rnd_below(sizeof(one) / sizeof(one[0]));
                        b8(b, one[f][0]);
                        b8(b, one[f][1]);
                }
                break;
        }
        case 2: /* MMX */
        {
                static const uint8_t ops[] = {0x6f, 0x7f, 0xfc, 0xfd, 0xfe, 0xf8, 0xf9, 0xfa, 0xdb, 0xeb,
                                              0xef, 0xd5, 0xe5, 0x74, 0x60, 0x6b, 0x6e, 0x7e};
                int o = ops[rnd_below(sizeof(ops))];
                if (chance(10)) {
                        b8(b, 0x0f); /* EMMS */
                        b8(b, 0x77);
                        break;
                }
                if (chance(10)) {
                        /* shift an MMX register by an immediate */
                        static const int subs[3] = {2, 4, 6};
                        b8(b, 0x0f);
                        b8(b, 0x71 + rnd_below(3));
                        b8(b, 0xc0 | (subs[rnd_below(3)] << 3) | rnd_below(8));
                        b8(b, rnd_below(40));
                        break;
                }
                seg_prefix(b);
                b8(b, 0x0f);
                b8(b, o);
                if (chance(50))
                        b8(b, 0xc0 | (rnd_below(8) << 3) | (o == 0x7e ? dst_reg() : (int)rnd_below(8)));
                else
                        modrm_mem(b, rnd_below(8));
                break;
        }
        default: /* 3DNow!: 0F 0F ModR/M, then the operation */
        {
                static const uint8_t ops[] = {0x9e, 0x9a, 0xb4, 0x0d, 0x1d, 0x96, 0x97, 0xa6, 0xb6, 0xbf, 0x90, 0xa0, 0xb0};
                if (chance(10)) {
                        b8(b, 0x0f); /* FEMMS */
                        b8(b, 0x0e);
                        break;
                }
                seg_prefix(b);
                b8(b, 0x0f);
                b8(b, 0x0f);
                if (chance(50))
                        b8(b, 0xc0 | (rnd_below(8) << 3) | rnd_below(8));
                else
                        modrm_mem(b, rnd_below(8));
                b8(b, ops[rnd_below(sizeof(ops))]);
                break;
        }
        }
}

static void gen_misc(buf_t *b) {
        int size;

        switch (rnd_below(27)) {
        case 21:
                gen_fpu(b);
                break;
        case 23: /* segment registers and descriptors */
                switch (rnd_below(9)) {
                case 0: /* PUSH ES/CS/SS/DS/FS/GS */
                {
                        static const uint8_t ops[6] = {0x06, 0x0e, 0x16, 0x1e, 0xa0, 0xa8};
                        int o = ops[rnd_below(6)];
                        opsize(b);
                        if (o >= 0xa0)
                                b8(b, 0x0f);
                        b8(b, o);
                        break;
                }
                case 1: /* POP ES/DS/FS/GS, mostly of a selector just pushed */
                {
                        static const uint8_t ops[4] = {0x07, 0x1f, 0xa1, 0xa9};
                        int o = ops[rnd_below(4)];
                        if (chance(70)) {
                                b8(b, 0x68);
                                bdef(b, rnd_selector());
                        }
                        if (o >= 0xa1)
                                b8(b, 0x0f);
                        b8(b, o);
                        break;
                }
                case 2: /* PUSH SS; POP SS: the next instruction runs in its shadow */
                        b8(b, 0x16);
                        b8(b, 0x17);
                        break;
                case 3: /* LES/LDS/LFS/LGS from [eBX], after writing a selector there */
                {
                        static const int ops[4] = {0xc4, 0xc5, 0xb4, 0xb5};
                        int o = ops[rnd_below(4)], a32 = cur_a32;
                        if (!gen_rm)
                                b8(b, 0x66);
                        b8(b, 0xc7); /* mov word [eBX + operand size], selector */
                        b8(b, a32 ? 0x43 : 0x47);
                        b8(b, def_size());
                        b16(b, rnd_selector());
                        if (a32 != !gen_rm)
                                b8(b, 0x67);
                        if (o >= 0xb4)
                                b8(b, 0x0f);
                        b8(b, o);
                        b8(b, (a32 ? 0x03 : 0x07) | (dst_reg() << 3));
                        break;
                }
                case 4: /* LAR, LSL of a selector in AX (#UD outside protected mode) */
                        mov_ax(b, rnd_selector());
                        opsize(b);
                        b8(b, 0x0f);
                        b8(b, 0x02 + rnd_below(2));
                        b8(b, 0xc0 | (dst_reg() << 3));
                        break;
                case 5: /* VERR, VERW */
                        mov_ax(b, rnd_selector());
                        b8(b, 0x0f);
                        b8(b, 0x00);
                        b8(b, chance(50) ? 0xe0 : 0xe8);
                        break;
                case 6: /* SLDT, STR, SMSW */
                {
                        static const uint8_t ops[3][2] = {{0x00, 0xc0}, {0x00, 0xc8}, {0x01, 0xe0}};
                        int o = rnd_below(3);
                        opsize(b);
                        b8(b, 0x0f);
                        b8(b, ops[o][0]);
                        b8(b, ops[o][1] | dst_reg());
                        break;
                }
                case 7: /* a new stack segment, maybe of the other size, and the
                           stack instructions after it in the same block */
                        if (chance(50)) {
                                mov_ax(b, rnd_stack_selector()); /* mov ss, ax */
                                b8(b, 0x8e);
                                b8(b, 0xd0);
                        } else {
                                /* mov [eBX], offset; mov word [eBX + size], selector;
                                   lss esp, [eBX] (each with the address size of the
                                   first, which the caller may have prefixed) */
                                int a32 = cur_a32, osz = def_size(), other = a32 != !gen_rm;
                                b8(b, 0xc7);
                                b8(b, a32 ? 0x43 : 0x47);
                                b8(b, 0);
                                if (osz == 2)
                                        b16(b, 0xe000);
                                else
                                        b32(b, chance(50) ? STACK_TOP : 0xe000);
                                if (other)
                                        b8(b, 0x67);
                                if (!gen_rm)
                                        b8(b, 0x66);
                                b8(b, 0xc7);
                                b8(b, a32 ? 0x43 : 0x47);
                                b8(b, osz);
                                b16(b, rnd_stack_selector());
                                if (other)
                                        b8(b, 0x67);
                                b8(b, 0x0f);
                                b8(b, 0xb2);
                                b8(b, (a32 ? 0x03 : 0x07) | (4 << 3));
                        }
                        gen_stack_ops(b);
                        break;
                default: /* ARPL */
                        b8(b, 0x63);
                        b8(b, 0xc0 | (rnd_below(8) << 3) | dst_reg());
                        break;
                }
                break;
        case 24: /* the stack: PUSHA, POPA, ENTER, LEAVE, BOUND */
                switch (rnd_below(5)) {
                case 0:
                        opsize(b);
                        b8(b, 0x60);
                        break;
                case 1:
                        opsize(b);
                        b8(b, 0x61);
                        break;
                case 2:
                        opsize(b);
                        b8(b, 0xc8);
                        b16(b, chance(90) ? rnd_below(64) : rnd());
                        b8(b, chance(50) ? 0 : (chance(90) ? rnd_below(4) : rnd_below(256)));
                        break;
                case 3:
                        opsize(b);
                        b8(b, 0xc9);
                        break;
                default:
                        seg_prefix(b);
                        opsize(b);
                        b8(b, 0x62);
                        modrm_mem(b, dst_reg());
                        break;
                }
                break;
        case 25: /* rarer instructions */
                switch (rnd_below(10)) {
                case 0: /* XLAT */
                        seg_prefix(b);
                        b8(b, 0xd7);
                        break;
                case 1: /* DAA DAS AAA AAS */
                {
                        static const uint8_t ops[4] = {0x27, 0x2f, 0x37, 0x3f};
                        b8(b, ops[rnd_below(4)]);
                        break;
                }
                case 2: /* AAM, AAD (AAM 0 is a divide error) */
                        b8(b, chance(50) ? 0xd4 : 0xd5);
                        b8(b, chance(80) ? 10 : rnd_below(256));
                        break;
                case 3: /* CMPXCHG */
                        seg_prefix(b);
                        if (chance(40)) {
                                b8(b, 0x0f);
                                b8(b, 0xb0);
                                modrm_rm(b, rnd_below(8), 1, 1);
                        } else {
                                opsize(b);
                                b8(b, 0x0f);
                                b8(b, 0xb1);
                                modrm_rm(b, rnd_below(8), 1, 0);
                        }
                        break;
                case 4: /* XADD */
                        seg_prefix(b);
                        if (chance(40)) {
                                b8(b, 0x0f);
                                b8(b, 0xc0);
                                modrm_rm(b, rnd_below(8), 1, 1);
                        } else {
                                opsize(b);
                                b8(b, 0x0f);
                                b8(b, 0xc1);
                                modrm_rm(b, dst_reg(), 1, 0);
                        }
                        break;
                case 5: /* BSWAP */
                        b8(b, 0x0f);
                        b8(b, 0xc8 + dst_reg());
                        break;
                case 6: /* CMPXCHG8B (a register operand is #UD) */
                        seg_prefix(b);
                        b8(b, 0x0f);
                        b8(b, 0xc7);
                        if (chance(10))
                                b8(b, 0xc8 | rnd_below(8));
                        else
                                modrm_mem(b, 1);
                        break;
                case 7: /* CLI, STI: they fault where IOPL is below CPL */
                        b8(b, chance(50) ? 0xfa : 0xfb);
                        break;
                case 8: /* HLT: only outside CPL 0, where it faults (at CPL 0 it
                           would wait for an interrupt) */
                        b8(b, gen_ring3 ? 0xf4 : 0x90);
                        break;
                default: /* POPF of a value with IF set */
                        b8(b, 0x68);
                        bdef(b, (rnd() & 0x0cd5) | 0x200);
                        b8(b, 0x9d);
                        break;
                }
                break;
        case 26: /* far control flow, in the code segment the program runs in */
        {
                int osz = def_size();
                uint32_t cur = b->addr + b->len; /* the offset of the next byte */

                if (depth_guard_reached())
                        break;
                switch (rnd_below(4)) {
                case 0: /* CALL FAR over a JMP to a function, which ends with RETF */
                {
                        uint8_t tmp[64];
                        buf_t fn = {tmp, 0, 0};
                        int ret_imm = chance(30);
                        gen_depth++;
                        if (chance(50))
                                gen_alu(&fn);
                        else
                                gen_mov(&fn);
                        gen_depth--;
                        b8(b, 0x9a);
                        bdef(b, cur + 1 + osz + 2 + 2);
                        b16(b, gen_code_sel);
                        b8(b, 0xeb);
                        b8(b, fn.len + (ret_imm ? 3 : 1));
                        memcpy(&b->p[b->len], tmp, fn.len);
                        b->len += fn.len;
                        if (ret_imm) {
                                b8(b, 0xca); /* RETF n */
                                b16(b, rnd_below(3) * osz);
                        } else
                                b8(b, 0xcb);
                        break;
                }
                case 1: /* JMP FAR to the next instruction */
                        b8(b, 0xea);
                        bdef(b, cur + 1 + osz + 2);
                        b16(b, gen_code_sel);
                        break;
                case 2: /* PUSHF; PUSH CS; PUSH next; IRET */
                        b8(b, 0x9c);
                        b8(b, 0x0e);
                        b8(b, 0x68);
                        bdef(b, cur + 3 + osz + 1);
                        b8(b, 0xcf);
                        break;
                default: /* 16-bit protected mode: CALL FAR through the call gate,
                            to CPL 0 code that returns with RETF */
                        if (!gen_pm16)
                                break;
                        b8(b, 0x9a);
                        bdef(b, 0);
                        b16(b, 0x1800 | gen_tab_bits | 3);
                        break;
                }
                break;
        }

        case 0: /* INC/DEC r */
                opsize(b);
                b8(b, (chance(50) ? 0x40 : 0x48) + dst_reg());
                break;
        case 1: /* INC/DEC r/m8, r/m */
                seg_prefix(b);
                if (chance(50)) {
                        b8(b, 0xfe);
                        modrm_rm(b, rnd_below(2), 1, 1);
                } else {
                        opsize(b);
                        b8(b, 0xff);
                        modrm_rm(b, rnd_below(2), 1, 0);
                }
                break;
        case 2: /* LEA */
                opsize(b);
                b8(b, 0x8d);
                modrm_mem(b, dst_reg());
                break;
        case 3: /* TEST */
                seg_prefix(b);
                if (chance(50)) {
                        b8(b, 0x84);
                        modrm_rm(b, rnd_below(8), 0, 1);
                } else {
                        opsize(b);
                        b8(b, 0x85);
                        modrm_rm(b, rnd_below(8), 0, 0);
                }
                break;
        case 4: /* TEST eAX/AL, imm */
                if (chance(50)) {
                        b8(b, 0xa8);
                        imm(b, 1);
                } else {
                        size = opsize(b);
                        b8(b, 0xa9);
                        imm(b, size);
                }
                break;
        case 5: /* XCHG */
                seg_prefix(b);
                if (chance(30)) {
                        b8(b, 0x86);
                        modrm_rm(b, rnd_below(8), 1, 1);
                } else if (chance(50)) {
                        opsize(b);
                        b8(b, 0x87);
                        modrm_rm(b, dst_reg(), 1, 0);
                } else {
                        opsize(b);
                        b8(b, 0x90 + dst_reg());
                }
                break;
        case 6: /* MOVZX/MOVSX */
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                b8(b, (chance(50) ? 0xb6 : 0xbe) + rnd_below(2));
                modrm_rm(b, dst_reg(), 0, 0);
                break;
        case 7: /* shifts and rotates */
        {
                static const uint8_t ops[6] = {0xc0, 0xc1, 0xd0, 0xd1, 0xd2, 0xd3};
                int o = ops[rnd_below(6)], sub = rnd_below(8);
                if (sub == 6)
                        sub = 4;
                seg_prefix(b);
                if (o & 1)
                        opsize(b);
                b8(b, o);
                modrm_rm(b, sub, 1, !(o & 1));
                if (o < 0xd0)
                        b8(b, chance(70) ? rnd_below(32) : rnd_below(256));
                break;
        }
        case 8: /* F6/F7: TEST NOT NEG MUL IMUL DIV IDIV */
        {
                int sub = rnd_below(8);
                if (sub == 1)
                        sub = 0;
                seg_prefix(b);
                if (chance(40)) {
                        b8(b, 0xf6);
                        modrm_rm(b, sub, sub == 2 || sub == 3, 1);
                        if (sub == 0)
                                imm(b, 1);
                } else {
                        size = opsize(b);
                        b8(b, 0xf7);
                        modrm_rm(b, sub, sub == 2 || sub == 3, 0);
                        if (sub == 0)
                                imm(b, size);
                }
                break;
        }
        case 9: /* IMUL r, r/m (, imm) */
                seg_prefix(b);
                size = opsize(b);
                switch (rnd_below(3)) {
                case 0:
                        b8(b, 0x0f);
                        b8(b, 0xaf);
                        modrm_rm(b, dst_reg(), 0, 0);
                        break;
                case 1:
                        b8(b, 0x69);
                        modrm_rm(b, dst_reg(), 0, 0);
                        imm(b, size);
                        break;
                default:
                        b8(b, 0x6b);
                        modrm_rm(b, dst_reg(), 0, 0);
                        imm(b, 1);
                        break;
                }
                break;
        case 10: /* CBW/CWDE, CWD/CDQ */
                opsize(b);
                b8(b, 0x98 + rnd_below(2));
                break;
        case 11: /* SETcc, often right after what sets the flags */
                if (chance(50))
                        gen_flags_set(b);
                seg_prefix(b);
                b8(b, 0x0f);
                b8(b, 0x90 + rnd_below(16));
                modrm_rm(b, 0, 1, 1);
                break;
        case 12: /* BT BTS BTR BTC */
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                if (chance(50)) {
                        b8(b, 0xa3 + 8 * rnd_below(4));
                        modrm_rm(b, rnd_below(8), 1, 0);
                } else {
                        b8(b, 0xba);
                        modrm_rm(b, 4 + rnd_below(4), 1, 0);
                        b8(b, rnd_below(256));
                }
                break;
        case 13: /* BSF BSR */
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                b8(b, 0xbc + rnd_below(2));
                modrm_rm(b, dst_reg(), 0, 0);
                break;
        case 14: /* SHLD SHRD */
        {
                int o = (chance(50) ? 0xa4 : 0xac) + rnd_below(2), size, at;
                seg_prefix(b);
                size = opsize(b);
                b8(b, 0x0f);
                at = b->len;
                b8(b, o);
                modrm_rm(b, rnd_below(8), 1, 0);
                if (!(o & 1)) {
                        b8(b, rnd_below(32));
                        /* The C dynarec's 16-bit SHLD/SHRD m16,imm8
                           (ropSHLD_16_imm(), ropSHRD_16_imm()) shift a 32-bit
                           register into a 16-bit one, which its x86-64 backend
                           does not emit: the result is what the host register
                           held (issue #3). For test_cdiff.c, the CL form instead, with the
                           same random numbers drawn. */
                        if (test_gen_cdiff && size == 2 && (b->p[at + 1] & 0xc0) != 0xc0) {
                                b->p[at] |= 1;
                                b->len--;
                        }
                }
                break;
        }
        case 15: /* flag instructions */
        {
                static const uint8_t ops[7] = {0xf8, 0xf9, 0xf5, 0xfc, 0xfd, 0x9e, 0x9f};
                b8(b, ops[rnd_below(7)]);
                break;
        }
        case 16: /* PUSH, POP */
                switch (rnd_below(5)) {
                case 0:
                        opsize(b);
                        b8(b, 0x50 + rnd_below(8));
                        break;
                case 1:
                        opsize(b);
                        b8(b, 0x58 + dst_reg());
                        break;
                case 2:
                        b8(b, 0x6a);
                        b8(b, rnd_below(256));
                        break;
                case 3:
                        size = opsize(b);
                        b8(b, 0x68);
                        imm(b, size);
                        break;
                default:
                        seg_prefix(b);
                        opsize(b);
                        b8(b, 0xff);
                        modrm_mem(b, 6);
                        break;
                }
                break;
        case 17: /* PUSHF; POPF of a value with TF and IF clear */
                if (chance(50)) {
                        b8(b, 0x9c);
                        b8(b, 0x9d);
                } else {
                        b8(b, 0x68);
                        bdef(b, rnd() & 0x0cd5);
                        b8(b, 0x9d);
                }
                break;
        case 18: /* string instructions, with ECX small first when repeated */
        {
                int o = 0xa4 + rnd_below(12), rep = chance(60);
                if (o == 0xa8 || o == 0xa9) /* TEST imm */
                        o = 0xaa;
                if (rep) {
                        /* a short count, and source and destination in the data,
                           so a REP never writes over the code it runs from */
                        b8(b, 0xb9);
                        bdef(b, rnd_below(24));
                        b8(b, 0xbe);
                        bdef(b, data_pointer());
                        b8(b, 0xbf);
                        bdef(b, data_pointer());
                }
                if (chance(20))
                        seg_prefix(b);
                if (rep)
                        b8(b, chance(50) ? 0xf3 : 0xf2);
                if (o & 1)
                        opsize(b);
                b8(b, o);
                break;
        }
        case 19: /* IN, OUT */
        {
                static const uint8_t ops[8] = {0xe4, 0xe5, 0xe6, 0xe7, 0xec, 0xed, 0xee, 0xef};
                int o = ops[rnd_below(8)];
                if (o & 1)
                        opsize(b);
                b8(b, o);
                if (o < 0xe8)
                        b8(b, rnd_below(256));
                break;
        }
        case 20: /* things that fault or are rare: UD2, CPUID, NOP, INT, LOCK */
                switch (rnd_below(6)) {
                case 0:
                        b8(b, 0x0f);
                        b8(b, 0x0b);
                        break;
                case 1:
                        b8(b, 0x0f);
                        b8(b, 0xa2);
                        break;
                case 2:
                        b8(b, 0x90);
                        break;
                case 3: /* INT n: in V86 mode it faults unless IOPL is 3 */
                        b8(b, 0xcd);
                        b8(b, rnd_below(256));
                        break;
                case 4: /* INT3, INTO */
                        b8(b, chance(50) ? 0xcc : 0xce);
                        break;
                default:
                        b8(b, 0xf0);
                        gen_alu(b);
                        break;
                }
                break;
        default: /* control flow over the next instruction */
        {
                uint8_t tmp[64];
                buf_t next = {tmp, 0, 0};
                int kind = rnd_below(5);

                if (depth_guard_reached())
                        break;
                if (kind == 4) {
                        /* the function must leave the stack alone, or RET goes
                           somewhere random: ALU and moves only */
                        gen_depth++;
                        if (chance(50))
                                gen_alu(&next);
                        else
                                gen_mov(&next);
                        gen_depth--;
                } else
                        gen_insn(&next, 1);
                /* a condition often right after what sets the flags */
                if ((kind == 0 || kind == 1 || kind == 3) && chance(60))
                        gen_flags_set(b);
                if (kind == 0) { /* Jcc rel8 */
                        b8(b, 0x70 + rnd_below(16));
                        b8(b, next.len);
                } else if (kind == 1) { /* Jcc rel32 */
                        b8(b, 0x0f);
                        b8(b, 0x80 + rnd_below(16));
                        bdef(b, next.len);
                } else if (kind == 2) { /* JMP rel8 */
                        b8(b, 0xeb);
                        b8(b, next.len);
                } else if (kind == 3) { /* LOOP/LOOPE/LOOPNE/JECXZ */
                        b8(b, 0xe0 + rnd_below(4));
                        b8(b, next.len);
                } else { /* CALL over a JMP to a function that is the next instruction, then RET */
                        b8(b, 0xe8);
                        bdef(b, 2);
                        b8(b, 0xeb);
                        b8(b, next.len + 1);
                        memcpy(&b->p[b->len], tmp, next.len);
                        b->len += next.len;
                        b8(b, 0xc3);
                        break;
                }
                memcpy(&b->p[b->len], tmp, next.len);
                b->len += next.len;
                break;
        }
        }
}


static int depth_guard_reached(void) { return gen_depth > 0; }

/* A segment register load: MOV ES/DS/FS/GS, AX with a value from a set
   (in protected mode some of the selectors fault on purpose: null, an
   execute-only code segment, one past the end of the GDT). */
static void gen_seg_load(buf_t *b) {
        static const int sregs[4] = {0, 3, 4, 5};
        static const uint16_t pm[9] = {0x10, 0x18, 0x20, 0x28, 0x30, 0x38, 0x40, 0x00, 0x48};
        static const uint16_t rm[3] = {0x2000, 0x2800, 0x3000};
        uint16_t v = gen_rm ? (rm[rnd_below(3)] | seg_bits) : pm[rnd_below(9)];

        if (gen_cpl3 && v)
                v |= 3; /* the same descriptors, DPL 3 at CPL 3 (0x10 is DPL 0: #GP) */

        if (!gen_rm)
                b8(b, 0x66);
        b8(b, 0xb8); /* mov ax, v */
        b16(b, v);
        b8(b, 0x8e);
        b8(b, 0xc0 | (sregs[rnd_below(4)] << 3));
}

static void gen_insn(buf_t *b, int depth) {
        int a32 = cur_a32;

        gen_depth += depth;
        cur_a32 = !gen_rm;
        if (chance(5)) {
                /* the other address size; in real mode an offset past 64 KB
                   then faults */
                b8(b, 0x67);
                cur_a32 = !cur_a32;
        }
        switch (rnd_below(10)) {
        case 0:
        case 1:
        case 2:
                gen_alu(b);
                break;
        case 3:
                if (chance(10))
                        gen_seg_load(b);
                else
                        gen_group1(b);
                break;
        case 4:
        case 5:
                gen_mov(b);
                break;
        default:
                gen_misc(b);
                break;
        }
        gen_depth -= depth;
        cur_a32 = a32;
}

/* ---- The program ---- */

static void put16(uint8_t *p, uint32_t v) {
        p[0] = v;
        p[1] = v >> 8;
}
static void put32(uint8_t *p, uint32_t v) {
        put16(p, v);
        put16(p + 2, v >> 16);
}

/* Protected mode: the start of a chunk, with the resume address at offset
   13 (PM_RESUME_AT). The stack segment first: the program may have changed
   it (to a 16-bit one, say), and the resume address is written through it. */
#define PM_RESUME_AT 13
static void gen_chunk_start_pm(buf_t *b) {
        static const int ptrs[4] = {3, 5, 6, 7};
        static const uint8_t sregs[4] = {0xd8, 0xc0, 0xe0, 0xe8};
        int c;

        b8(b, 0x66); /* mov ax, 0x10 (0x5b at CPL 3); mov ss, ax */
        b8(b, 0xb8);
        b16(b, gen_cpl3 ? 0x5b : 0x10);
        b8(b, 0x8e);
        b8(b, 0xd0);
        b8(b, 0x36); /* mov dword [ss:RESUME], next chunk */
        b8(b, 0xc7);
        b8(b, 0x05);
        b32(b, RESUME_ADDR);
        b32(b, 0);
        b8(b, 0xbc); /* mov esp, STACK_TOP */
        b32(b, STACK_TOP);
        b8(b, 0x66); /* mov ax, 0x10 (0x5b at CPL 3); mov ds/es/fs/gs, ax */
        b8(b, 0xb8);
        b16(b, gen_cpl3 ? 0x5b : 0x10);
        for (c = 0; c < 4; c++) {
                b8(b, 0x8e);
                b8(b, sregs[c]);
        }
        for (c = 0; c < 4; c++) {
                b8(b, 0xb8 + ptrs[c]);
                b32(b, data_pointer());
        }
        if (!gen_ring3 && chance(50))
                b8(b, 0xfb); /* sti: interrupts on (the handlers turn them off) */
}

/* The GDT the protected mode programs load: the flat code and data
   segments the boot code uses, and data segments that are limited,
   read-only, expand-down and 16-bit, a readable code segment and an
   execute-only one, for segment loads and the checks on accesses. */
static const uint8_t gdt[9][8] = {
        {0, 0, 0, 0, 0, 0, 0, 0},
        {0xff, 0xff, 0, 0, 0, 0x9a, 0xcf, 0},    /* 0x08 code, flat, 32-bit */
        {0xff, 0xff, 0, 0, 0, 0x92, 0xcf, 0},    /* 0x10 data, flat */
        {0xff, 0xff, 0, 0, 0x10, 0x92, 0x40, 0}, /* 0x18 data at 1 MB, 64 KB */
        {0xff, 0xff, 0, 0, 0, 0x90, 0xcf, 0},    /* 0x20 data, flat, read-only */
        {0xff, 0x0f, 0, 0, 0x10, 0x96, 0x40, 0}, /* 0x28 data at 1 MB, expand-down above 4 KB */
        {0xff, 0xff, 0, 0, 0x10, 0x92, 0x00, 0}, /* 0x30 data at 1 MB, 64 KB, 16-bit */
        {0xff, 0xff, 0, 0, 0, 0x9a, 0xcf, 0},    /* 0x38 code, flat, readable */
        {0xff, 0xff, 0, 0, 0, 0x98, 0xcf, 0},    /* 0x40 code, flat, execute-only */
};

/* Paging: 4 KB pages mapping the first 16 MB onto themselves, except for a
   few data pages that are not present or read-only (with CR0.WP set, a
   write to them faults even at CPL 0), and one data page mapped at a second
   address too (DATA_ALIAS), so code and data can be reached through either. */
#define PD_ADDR 0x700000
#define PT_ADDR 0x701000 /* 4 page tables */
#define DATA_ALIAS (DATA_ADDR + DATA_SIZE + 0x10000)

/* The TSS (its I/O permission bitmap after it) and the CPL 0 stack of the
   programs that run outside CPL 0, and the helpers that set them up (with
   the V86 mode programs, below) */
#define V86_TSS 0x4000
#define V86_STACK0 0x6f000
#define PM3_STACK0 0xf000 /* 32-bit protected mode at CPL 3: below the program */
static void put_desc(uint8_t *d, uint32_t base, uint32_t limit, int access, int flags);
static void gen_monitor(uint8_t *ram, uint32_t esp0);

static void gen_page_tables(uint8_t *ram);

/* The page tables, and code that turns paging on (clobbers EAX) */
static void gen_paging_on(uint8_t *ram, buf_t *b) {
        gen_page_tables(ram);
        b8(b, 0xb8); /* mov eax, PD; mov cr3, eax */
        b32(b, PD_ADDR);
        b8(b, 0x0f);
        b8(b, 0x22);
        b8(b, 0xd8);
        b8(b, 0x0f); /* mov eax, cr0; or eax, PG | WP; mov cr0, eax */
        b8(b, 0x20);
        b8(b, 0xc0);
        b8(b, 0x0d);
        b32(b, 0x80010000);
        b8(b, 0x0f);
        b8(b, 0x22);
        b8(b, 0xc0);
        b8(b, 0xeb); /* jmp $+2 */
        b8(b, 0x00);
}

static void gen_page_tables(uint8_t *ram) {
        /* user pages for programs outside CPL 0; the pages made not present,
           read-only or supervisor-only are in the data the program uses (in
           V86 and 16-bit protected mode, the real mode data segments) */
        uint32_t c, page, user = gen_ring3 ? 4 : 0;
        uint32_t data = gen_rm ? 0x20000 : DATA_ADDR, size = gen_rm ? 0x30000 : DATA_SIZE;
        uint32_t bad = gen_rm ? 1 : 4; /* of each kind: the real mode data is smaller */

        for (c = 0; c < 1024; c++)
                put32(&ram[PD_ADDR + c * 4], (c < 4) ? (PT_ADDR + c * 0x1000) | 3 | user : 0);
        for (page = 0; page < 4096; page++)
                put32(&ram[PT_ADDR + page * 4], (page << 12) | 3 | user);
        for (c = 0; user && c < bad; c++) {
                page = (data >> 12) + 1 + rnd_below((size >> 12) - 2);
                put32(&ram[PT_ADDR + page * 4], (page << 12) | 3); /* supervisor only */
        }
        for (c = 0; c < bad; c++) {
                page = (data >> 12) + 1 + rnd_below((size >> 12) - 2);
                put32(&ram[PT_ADDR + page * 4], 0); /* not present */
                page = (data >> 12) + 1 + rnd_below((size >> 12) - 2);
                put32(&ram[PT_ADDR + page * 4], (page << 12) | 1 | user); /* read-only */
        }
        page = DATA_ADDR >> 12;
        put32(&ram[PT_ADDR + (DATA_ALIAS >> 12) * 4], (page << 12) | 3 | user);
}



static uint32_t gen_program_pm(uint8_t *ram, int chunks) {
        int paging = gen_paging;
        uint32_t chunk_addr[1024];
        buf_t b;
        int c, v, insns;

        memcpy(&ram[GDT_ADDR], gdt, sizeof(gdt));
        put16(&ram[GDTR_ADDR], sizeof(gdt) - 1);
        put32(&ram[GDTR_ADDR + 2], GDT_ADDR);
        if (gen_cpl3) {
                /* the data and the second code segment DPL 3, a TSS, a code
                   and a flat data segment for CPL 3 */
                for (c = 3; c < 9; c++)
                        ram[GDT_ADDR + c * 8 + 5] |= 0x60;
                put_desc(&ram[GDT_ADDR + 0x48], V86_TSS, 0x68 + 8192, 0x89, 0);
                put_desc(&ram[GDT_ADDR + 0x50], 0, 0xfffff, 0xfa, 0xc);
                put_desc(&ram[GDT_ADDR + 0x58], 0, 0xfffff, 0xf2, 0xc);
                put16(&ram[GDTR_ADDR], 0x5f);
        }

        /* IDT: 32-bit interrupt gates to the stubs */
        for (v = 0; v < 256; v++) {
                uint32_t h = STUBS_ADDR + v * 16;
                uint8_t *g = &ram[IDT_ADDR + v * 8];
                put16(g, h);
                put16(g + 2, 0x08);
                g[4] = 0;
                g[5] = 0x8e;
                put16(g + 6, h >> 16);

                /* stub: mov dword [ss:LASTVEC], v; jmp common (through SS, which
                   the programs never change: DS may hold a bad selector) */
                b.p = &ram[h];
                b.addr = h;
                b.len = 0;
                b8(&b, 0x36);
                b8(&b, 0xc7);
                b8(&b, 0x05);
                b32(&b, LASTVEC_ADDR);
                b32(&b, v);
                b8(&b, 0xe9);
                b32(&b, COMMON_ADDR - (h + b.len + 4));
        }
        put16(&ram[IDTR_ADDR], 0x7ff);
        put32(&ram[IDTR_ADDR + 2], IDT_ADDR);

        /* common handler: lss esp, [cs:PM_STACK_PTR] (the program may have
           left another stack segment); jmp [cs:RESUME] */
        put32(&ram[PM_STACK_PTR], STACK_TOP);
        put16(&ram[PM_STACK_PTR + 4], 0x10);
        b.p = &ram[COMMON_ADDR];
        b.addr = COMMON_ADDR;
        b.len = 0;
        b8(&b, 0x2e);
        b8(&b, 0x0f);
        b8(&b, 0xb2);
        b8(&b, 0x25);
        b32(&b, PM_STACK_PTR);
        b8(&b, 0x2e);
        b8(&b, 0xff);
        b8(&b, 0x25);
        b32(&b, RESUME_ADDR);
        if (gen_cpl3) {
                /* at CPL 3: the TSS, IDT gates of DPL 3 or 0, and a handler that
                   goes back to CPL 3 with IRETD and the flags the program left */
                gen_monitor(ram, PM3_STACK0);
                b.p = &ram[COMMON_ADDR];
                b.len = 0;
                b8(&b, 0xbc); /* mov esp, PM3_STACK0 */
                b32(&b, PM3_STACK0);
                b8(&b, 0x68); /* push 0x5b; push STACK_TOP; pushfd; push 0x53 */
                b32(&b, 0x5b);
                b8(&b, 0x68);
                b32(&b, STACK_TOP);
                b8(&b, 0x9c);
                b8(&b, 0x81); /* or dword [esp], IF: the program goes on with interrupts on */
                b8(&b, 0x0c);
                b8(&b, 0x24);
                b32(&b, 0x200);
                b8(&b, 0x68);
                b32(&b, 0x53);
                b8(&b, 0x36); /* push dword [ss:RESUME]; iretd */
                b8(&b, 0xff);
                b8(&b, 0x35);
                b32(&b, RESUME_ADDR);
                b8(&b, 0xcf);
        }

        /* entry: lgdt, lidt, random registers and flags, then the first chunk */
        b.p = &ram[PROGRAM_ADDR];
        b.addr = PROGRAM_ADDR;
        b.len = 0;
        b8(&b, 0x0f); /* lgdt [GDTR] */
        b8(&b, 0x01);
        b8(&b, 0x15);
        b32(&b, GDTR_ADDR);
        b8(&b, 0x0f); /* lidt [IDTR] */
        b8(&b, 0x01);
        b8(&b, 0x1d);
        b32(&b, IDTR_ADDR);
        if (paging)
                gen_paging_on(ram, &b);
        for (c = 0; c < 8; c++) {
                if (c == 4)
                        continue;
                b8(&b, 0xb8 + c);
                b32(&b, rnd());
        }
        if (gen_cpl3) {
                /* ltr; IRETD to CPL 3 with a random IOPL, at the first chunk */
                b8(&b, 0x66);
                b8(&b, 0xc7);
                b8(&b, 0xc0); /* mov ax, 0x48: through C7, so EAX keeps its upper half random */
                b16(&b, 0x48);
                b8(&b, 0x0f);
                b8(&b, 0x00);
                b8(&b, 0xd8);
                b8(&b, 0x68);
                b32(&b, 0x5b);
                b8(&b, 0x68);
                b32(&b, STACK_TOP);
                b8(&b, 0x68);
                b32(&b, (rnd() & 0x0cd5) | 2 | (rnd_below(4) << 12));
                b8(&b, 0x68);
                b32(&b, 0x53);
                b8(&b, 0x68);
                b32(&b, b.addr + b.len + 5); /* the address after IRETD */
                b8(&b, 0xcf);
        } else {
                b8(&b, 0x68); /* push flags; popf */
                b32(&b, rnd() & 0x0cd5);
                b8(&b, 0x9d);
        }

        /* The chunks, in two passes so each one knows where the next is. */
        for (c = 0; c < chunks; c++) {
                chunk_addr[c] = b.addr + b.len;
                gen_chunk_start_pm(&b);
                insns = 20 + rnd_below(21);
                while (insns-- > 0 && b.addr + b.len < PROGRAM_END - 0x200)
                        gen_insn(&b, 0);
                b8(&b, 0xe9); /* jmp next chunk, patched below */
                b32(&b, 0);
        }
        for (c = 0; c < chunks; c++) {
                uint32_t next = chunk_addr[(c + 1) % chunks];
                uint32_t jmp_end = (c + 1 < chunks) ? chunk_addr[c + 1] : b.addr + b.len;
                put32(&ram[chunk_addr[c] + PM_RESUME_AT], next);
                put32(&ram[jmp_end - 4], next - jmp_end);
        }
        return PROGRAM_ADDR;
}

/* Real mode: the program in segment TEST_RM_CS, the data in segments
   0x2000 to 0x3fff, the stack at 9000:E000. Offsets in TEST_RM_CS: */
#define RM_ENTRY 0x0100
#define RM_END 0xe000
#define RM_COMMON 0xef00
#define RM_RESUME 0xeff0
#define RM_LASTVEC 0xeff4
#define RM_STUBS 0xf000

/* The start of a chunk, with the resume address at offset 5 (10 in 16-bit
   protected mode, which sets SS first) */
static void gen_chunk_start_rm(buf_t *b) {
        static const int ptrs[4] = {3, 5, 6, 7};
        int c;

        /* in 16-bit protected mode the resume address is in the stack
           segment (CS cannot be written): set it first */
        if (gen_pm16) {
                b8(b, 0xb8); /* mov ax, the stack selector; mov ss, ax */
                b16(b, gen_ss_sel);
                b8(b, 0x8e);
                b8(b, 0xd0);
        }
        /* mov word [cs:RESUME], next chunk (in 16-bit protected mode
           [ss:RESUME]) */
        b8(b, gen_pm16 ? 0x36 : 0x2e);
        b8(b, 0xc7);
        b8(b, 0x06);
        b16(b, RM_RESUME);
        b16(b, 0);
        b8(b, 0xbc); /* mov sp, 0xe000 */
        b16(b, 0xe000);
        b8(b, 0xb8); /* mov ax, 0x2000; mov ds, ax; mov es, ax */
        b16(b, 0x2000 | seg_bits);
        b8(b, 0x8e);
        b8(b, 0xd8);
        b8(b, 0x8e);
        b8(b, 0xc0);
        b8(b, 0xb8); /* mov ax, 0x3000; mov fs, ax; mov gs, ax */
        b16(b, 0x3000 | seg_bits);
        b8(b, 0x8e);
        b8(b, 0xe0);
        b8(b, 0x8e);
        b8(b, 0xe8);
        for (c = 0; c < 4; c++) {
                b8(b, 0x66); /* the whole register, so 32-bit addresses work too */
                b8(b, 0xb8 + ptrs[c]);
                b32(b, data_pointer());
        }
        if (!gen_pm16) {
                b8(b, 0xb8); /* mov ax, 0x9000; mov ss, ax */
                b16(b, 0x9000);
                b8(b, 0x8e);
                b8(b, 0xd0);
        }
        if (!gen_ring3 && chance(50))
                b8(b, 0xfb); /* sti: interrupts on (the handlers turn them off) */
}

static uint32_t gen_program_rm(uint8_t *ram, int chunks) {
        uint32_t base = TEST_RM_CS << 4;
        uint16_t chunk_off[1024];
        buf_t b;
        int c, v, insns;

        /* IVT: every vector to its stub */
        for (v = 0; v < 256; v++) {
                uint16_t h = RM_STUBS + v * 16;
                put16(&ram[v * 4], h);
                put16(&ram[v * 4 + 2], TEST_RM_CS);

                /* stub: mov word [cs:LASTVEC], v; jmp common */
                b.p = &ram[base + h];
                b.addr = h;
                b.len = 0;
                b8(&b, 0x2e);
                b8(&b, 0xc7);
                b8(&b, 0x06);
                b16(&b, RM_LASTVEC);
                b16(&b, v);
                b8(&b, 0xe9);
                b16(&b, RM_COMMON - (h + b.len + 2));
        }

        /* common handler: mov sp, 0xe000; jmp [cs:RESUME] */
        b.p = &ram[base + RM_COMMON];
        b.addr = RM_COMMON;
        b.len = 0;
        b8(&b, 0xbc);
        b16(&b, 0xe000);
        b8(&b, 0x2e);
        b8(&b, 0xff);
        b8(&b, 0x26);
        b16(&b, RM_RESUME);

        /* entry: random registers and flags, then the first chunk */
        b.p = &ram[base + RM_ENTRY];
        b.addr = RM_ENTRY;
        b.len = 0;
        for (c = 0; c < 8; c++) {
                if (c == 4)
                        continue;
                b8(&b, 0x66);
                b8(&b, 0xb8 + c);
                b32(&b, rnd());
        }
        b8(&b, 0x68); /* push flags; popf */
        b16(&b, rnd() & 0x0cd5);
        b8(&b, 0x9d);

        for (c = 0; c < chunks; c++) {
                chunk_off[c] = b.addr + b.len;
                gen_chunk_start_rm(&b);
                insns = 20 + rnd_below(21);
                while (insns-- > 0 && b.addr + b.len < RM_END - 0x200)
                        gen_insn(&b, 0);
                b8(&b, 0xe9); /* jmp next chunk, patched below */
                b16(&b, 0);
                if (b.addr + b.len >= RM_END - 0x200) {
                        chunks = c + 1;
                        break;
                }
        }
        for (c = 0; c < chunks; c++) {
                uint16_t next = chunk_off[(c + 1) % chunks];
                uint16_t jmp_end = (c + 1 < chunks) ? chunk_off[c + 1] : b.addr + b.len;
                put16(&ram[base + chunk_off[c] + (gen_pm16 ? 10 : 5)], next);
                put16(&ram[base + jmp_end - 2], next - jmp_end);
        }
        /* where a fault before the first chunk resumes (POPF in V86 mode) */
        put16(&ram[(gen_pm16 ? 0x90000 : base) + RM_RESUME], chunk_off[0]);
        return base + RM_ENTRY;
}

/* Virtual 8086 mode: the real mode program, run at CPL 3 with VM set, and
   a 32-bit monitor at CPL 0 that every exception and INT n goes to. The
   monitor notes the vector and goes back to the program at its resume
   address with a fresh V86 frame (the stack and the segment registers as a
   chunk sets them, the flags as the program left them). IOPL is 3 or less
   (then PUSHF, POPF, INT n and the like fault), the TSS has an I/O
   permission bitmap with random bits, or none, and some IDT gates have
   DPL 0, so INT n through them faults too.
     0x001000  IDT, GDTR, GDT (with a TSS at selector 0x48), as in
               protected mode
     0x002000  handler stubs, 0x3000 the common handler, as in protected mode
     0x004000  TSS, then the I/O permission bitmap
     0x060000  the entry (TEST_V86_ENTRY), CPL 0 stack top at 0x6f000 */

/* Push the V86 frame of a chunk start, all but EFLAGS, CS and EIP */
static void v86_push_segs(buf_t *b) {
        static const uint32_t v[6] = {0x3000, 0x3000, 0x2000, 0x2000, 0x9000, 0xe000}; /* GS FS DS ES SS ESP */
        int c;

        b8(b, 0xbc); /* mov esp, V86_STACK0 */
        b32(b, V86_STACK0);
        for (c = 0; c < 6; c++) {
                b8(b, 0x68);
                b32(b, v[c]);
        }
}

static void put_desc(uint8_t *d, uint32_t base, uint32_t limit, int access, int flags) {
        put16(d, limit);
        put16(d + 2, base);
        d[4] = base >> 16;
        d[5] = access;
        d[6] = (flags << 4) | ((limit >> 16) & 0x0f);
        d[7] = base >> 24;
}

/* The TSS with its I/O permission bitmap, the IDT and the handler stubs of
   the V86 and 16-bit protected mode programs, at the protected mode
   addresses. The common handler is the caller's. */
static void gen_monitor(uint8_t *ram, uint32_t esp0) {
        buf_t b;
        int c, v;

        memset(&ram[V86_TSS], 0, 0x68);
        put32(&ram[V86_TSS + 4], esp0);
        put32(&ram[V86_TSS + 8], 0x10);
        /* the bitmap: a quarter of the ports denied; or no bitmap at all */
        put16(&ram[V86_TSS + 0x66], chance(15) ? 0x3000 : 0x68);
        for (c = 0; c < 8192; c++)
                ram[V86_TSS + 0x68 + c] = rnd() & rnd();
        ram[V86_TSS + 0x68 + 8192] = 0xff;

        for (v = 0; v < 256; v++) {
                uint32_t h = STUBS_ADDR + v * 16;
                uint8_t *g = &ram[IDT_ADDR + v * 8];
                put16(g, h);
                put16(g + 2, 0x08);
                g[4] = 0;
                g[5] = chance(20) ? 0x8e : 0xee;
                put16(g + 6, h >> 16);

                b.p = &ram[h];
                b.addr = h;
                b.len = 0;
                b8(&b, 0x36); /* mov dword [ss:LASTVEC], v; jmp common */
                b8(&b, 0xc7);
                b8(&b, 0x05);
                b32(&b, LASTVEC_ADDR);
                b32(&b, v);
                b8(&b, 0xe9);
                b32(&b, COMMON_ADDR - (h + b.len + 4));
        }
        put16(&ram[IDTR_ADDR], 0x7ff);
        put32(&ram[IDTR_ADDR + 2], IDT_ADDR);
}

static uint32_t gen_program_v86(uint8_t *ram, int chunks) {
        uint32_t base = TEST_RM_CS << 4;
        int iopl = chance(50) ? 3 : rnd_below(3);
        buf_t b;

        gen_program_rm(ram, chunks);

        memcpy(&ram[GDT_ADDR], gdt, sizeof(gdt));
        put_desc(&ram[GDT_ADDR + sizeof(gdt)], V86_TSS, 0x68 + 8192, 0x89, 0); /* 0x48: 32-bit TSS */
        put16(&ram[GDTR_ADDR], sizeof(gdt) + 8 - 1);
        put32(&ram[GDTR_ADDR + 2], GDT_ADDR);
        gen_monitor(ram, V86_STACK0);

        /* common handler: a fresh frame with the flags the program left
           (an interrupt gate keeps them, but clears VM), then IRETD */
        b.p = &ram[COMMON_ADDR];
        b.addr = COMMON_ADDR;
        b.len = 0;
        v86_push_segs(&b);
        b8(&b, 0x9c); /* pushfd; or dword [esp], VM | IF (interrupts on) */
        b8(&b, 0x81);
        b8(&b, 0x0c);
        b8(&b, 0x24);
        b32(&b, 0x20200);
        b8(&b, 0x68); /* push TEST_RM_CS */
        b32(&b, TEST_RM_CS);
        b8(&b, 0x66); /* push word 0; push word [ss:RESUME] */
        b8(&b, 0x6a);
        b8(&b, 0x00);
        b8(&b, 0x66);
        b8(&b, 0x36);
        b8(&b, 0xff);
        b8(&b, 0x35);
        b32(&b, base + RM_RESUME);
        b8(&b, 0xcf); /* iretd */

        /* entry: lgdt, lidt, ltr, then IRETD to the program */
        b.p = &ram[TEST_V86_ENTRY];
        b.addr = TEST_V86_ENTRY;
        b.len = 0;
        b8(&b, 0x0f); /* lgdt [GDTR] */
        b8(&b, 0x01);
        b8(&b, 0x15);
        b32(&b, GDTR_ADDR);
        b8(&b, 0x0f); /* lidt [IDTR] */
        b8(&b, 0x01);
        b8(&b, 0x1d);
        b32(&b, IDTR_ADDR);
        b8(&b, 0x66); /* mov ax, 0x48; ltr ax */
        b8(&b, 0xb8);
        b16(&b, 0x48);
        b8(&b, 0x0f);
        b8(&b, 0x00);
        b8(&b, 0xd8);
        if (gen_paging)
                gen_paging_on(ram, &b);
        v86_push_segs(&b);
        b8(&b, 0x68); /* push flags */
        b32(&b, (rnd() & 0x0cd5) | 0x20002 | (iopl << 12));
        b8(&b, 0x68);
        b32(&b, TEST_RM_CS);
        b8(&b, 0x68);
        b32(&b, RM_ENTRY);
        b8(&b, 0xcf);
        return TEST_V86_ENTRY;
}

int test_gen_real_mode(uint32_t seed) { return seed % 6 == 2; }
int test_gen_v86(uint32_t seed) { return seed % 6 == 5; }

/* 16-bit protected mode: the real mode program again, at CPL 0 or 3, in a
   16-bit code segment, with selectors in place of the real mode segment
   values: 0x1000 (code), 0x2000, 0x2800, 0x3000 (data) and 0x9000 (stack)
   select descriptors with base 0x10000, 0x20000... as in real mode, in the
   GDT, or in the LDT when seg_bits has the table indicator; at CPL 3 the
   selectors have RPL 3, or (data only) 0. The 0x2800 segment is limited,
   read-only or expand-down now and then. Exceptions and INT n go to a
   32-bit handler at CPL 0, as in V86 mode, which goes back to the program
   at the resume address in its stack segment (SS:RM_RESUME). IOPL is
   random at CPL 3: CLI and STI fault below 3, IN and OUT check the bitmap.
     0x001000  IDT, IDTR, GDTR, as in protected mode
     0x002000  handler stubs, 0x3000 the common handler
     0x003200  far pointers the handler loads: the CPL 0 stack, the
               program's stack, its code
     0x004000  TSS, then the I/O permission bitmap
     0x050000  GDT (0x08 flat code, 0x10 flat data, 0x48 TSS, 0x50 LDT, and
               the selectors above when they are in the GDT)
     0x060000  the entry (TEST_V86_ENTRY), CPL 0 stack top at 0x6f000
     0x070000  LDT */
#define PM16_GDT 0x50000
#define PM16_LDT 0x70000
#define PM16_FLATSTK 0x3200
#define PM16_PROGSTK 0x3208
#define PM16_PROGCS 0x3210
#define PM16_GATE_FN 0xe800 /* in the code segment */

int test_gen_pm16(uint32_t seed) { return seed % 12 == 9; }

static uint32_t gen_program_pm16(uint8_t *ram, int chunks) {
        uint32_t base = TEST_RM_CS << 4;
        int cpl = chance(50) ? 3 : 0;
        int ldt = chance(50);
        int iopl = cpl ? (chance(50) ? 3 : rnd_below(3)) : 0;
        int dpl = cpl << 5;
        int csel = 0x1000 | (ldt ? 4 : 0) | cpl, ssel = 0x9000 | (ldt ? 4 : 0) | cpl;
        uint32_t tab = ldt ? PM16_LDT : PM16_GDT;
        uint32_t resume = 0x90000 + RM_RESUME;
        buf_t b;

        seg_bits = (ldt ? 4 : 0) | (cpl && chance(50) ? 3 : 0);
        gen_tab_bits = ldt ? 4 : 0;
        gen_code_sel = csel;
        gen_ss_sel = ssel;
        gen_ring3 = cpl == 3;
        gen_program_rm(ram, chunks);
        /* what the call gate goes to: mov ax, ss; retf */
        ram[base + PM16_GATE_FN] = 0x8c;
        ram[base + PM16_GATE_FN + 1] = 0xd0;
        ram[base + PM16_GATE_FN + 2] = 0xcb;

        memset(&ram[PM16_GDT], 0, 0x9008);
        memcpy(&ram[PM16_GDT], gdt, sizeof(gdt));
        put_desc(&ram[PM16_GDT + 0x48], V86_TSS, 0x68 + 8192, 0x89, 0);
        put_desc(&ram[PM16_GDT + 0x50], PM16_LDT, 0x9007, 0x82, 0);
        if (ldt)
                memset(&ram[PM16_LDT], 0, 0x9008);
        put_desc(&ram[tab + 0x1000], 0x10000, 0xffff, 0x9a | dpl, 0);
        put_desc(&ram[tab + 0x2000], 0x20000, 0xffff, 0xf2, 0);
        put_desc(&ram[tab + 0x3000], 0x30000, 0xffff, 0xf2, 0);
        put_desc(&ram[tab + 0x9000], 0x90000, 0xffff, 0x92 | dpl, 0);
        put_desc(&ram[tab + 0x9800], 0x90000, 0xffff, 0x92 | dpl, 4); /* the same, 32-bit (B set) */
        put_desc(&ram[tab + 0x1810], 0x10000, 0xffff, 0x9a, 0); /* CPL 0 code */
        {
                uint8_t *g = &ram[tab + 0x1800]; /* 16-bit call gate, DPL 3 */
                put16(g, PM16_GATE_FN);
                put16(g + 2, 0x1810 | (ldt ? 4 : 0));
                g[4] = 0;
                g[5] = 0xe4;
                put16(g + 6, 0);
        }
        switch (rnd_below(5)) {
        case 0:
                put_desc(&ram[tab + 0x2800], 0x28000, 0x0fff, 0xf2, 0); /* 4 KB */
                break;
        case 1:
                put_desc(&ram[tab + 0x2800], 0x28000, 0xffff, 0xf0, 0); /* read-only */
                break;
        case 2:
                put_desc(&ram[tab + 0x2800], 0x28000, 0x0fff, 0xf6, 0); /* expand-down above 4 KB */
                break;
        default:
                put_desc(&ram[tab + 0x2800], 0x28000, 0xffff, 0xf2, 0);
                break;
        }
        put16(&ram[GDTR_ADDR], 0x9007);
        put32(&ram[GDTR_ADDR + 2], PM16_GDT);
        gen_monitor(ram, V86_STACK0);

        put32(&ram[PM16_FLATSTK], V86_STACK0);
        put16(&ram[PM16_FLATSTK + 4], 0x10);
        put32(&ram[PM16_PROGSTK], 0xe000);
        put16(&ram[PM16_PROGSTK + 4], ssel);
        put16(&ram[PM16_PROGCS + 4], csel);

        /* common handler. At CPL 3, a stack switch put the frame on the CPL 0
           stack: lss esp, [cs:FLATSTK]; a frame for the program's stack and
           code. At CPL 0: lss esp, [cs:PROGSTK]; a frame for its code. Then
           IRETD, with the flags the program left. */
        b.p = &ram[COMMON_ADDR];
        b.addr = COMMON_ADDR;
        b.len = 0;
        b8(&b, 0x2e);
        b8(&b, 0x0f);
        b8(&b, 0xb2);
        b8(&b, 0x25);
        b32(&b, cpl ? PM16_FLATSTK : PM16_PROGSTK);
        if (cpl) {
                b8(&b, 0x68);
                b32(&b, ssel);
                b8(&b, 0x68);
                b32(&b, 0xe000);
        }
        b8(&b, 0x9c); /* pushfd */
        b8(&b, 0x81); /* or dword [esp], IF: the program goes on with interrupts on */
        b8(&b, 0x0c);
        b8(&b, 0x24);
        b32(&b, 0x200);
        b8(&b, 0x68);
        b32(&b, csel);
        b8(&b, 0x66); /* push word 0; push word [cs:RESUME] */
        b8(&b, 0x6a);
        b8(&b, 0x00);
        b8(&b, 0x66);
        b8(&b, 0x2e);
        b8(&b, 0xff);
        b8(&b, 0x35);
        b32(&b, resume);
        b8(&b, 0xcf); /* iretd */

        /* entry: lgdt, lidt, ltr, lldt, then IRETD to the program */
        b.p = &ram[TEST_V86_ENTRY];
        b.addr = TEST_V86_ENTRY;
        b.len = 0;
        b8(&b, 0x0f); /* lgdt [GDTR] */
        b8(&b, 0x01);
        b8(&b, 0x15);
        b32(&b, GDTR_ADDR);
        b8(&b, 0x0f); /* lidt [IDTR] */
        b8(&b, 0x01);
        b8(&b, 0x1d);
        b32(&b, IDTR_ADDR);
        b8(&b, 0x66); /* mov ax, 0x48; ltr ax */
        b8(&b, 0xb8);
        b16(&b, 0x48);
        b8(&b, 0x0f);
        b8(&b, 0x00);
        b8(&b, 0xd8);
        b8(&b, 0x66); /* mov ax, 0x50; lldt ax */
        b8(&b, 0xb8);
        b16(&b, 0x50);
        b8(&b, 0x0f);
        b8(&b, 0x00);
        b8(&b, 0xd0);
        if (gen_paging)
                gen_paging_on(ram, &b);
        b8(&b, 0x2e); /* lss esp, [cs:FLATSTK or PROGSTK] */
        b8(&b, 0x0f);
        b8(&b, 0xb2);
        b8(&b, 0x25);
        b32(&b, cpl ? PM16_FLATSTK : PM16_PROGSTK);
        if (cpl) {
                b8(&b, 0x68);
                b32(&b, ssel);
                b8(&b, 0x68);
                b32(&b, 0xe000);
        }
        b8(&b, 0x68); /* push flags */
        b32(&b, (rnd() & 0x0cd5) | 2 | (iopl << 12));
        b8(&b, 0x68);
        b32(&b, csel);
        b8(&b, 0x68);
        b32(&b, RM_ENTRY);
        b8(&b, 0xcf);
        return TEST_V86_ENTRY;
}

/* Write a program generated from seed, with its exception handlers, into
   ram: in real mode for one seed in three (test_gen_real_mode()), in 32-bit
   protected mode for the rest. Returns the linear address of its entry. */
uint32_t test_gen_program(uint8_t *ram, uint32_t seed, int chunks) {
        rng = seed * 2654435761u + 1;
        if (!rng)
                rng = 1;
        if (chunks > 1024)
                chunks = 1024;
        gen_pm16 = test_gen_pm16(seed);
        gen_cpl3 = !gen_pm16 && (seed % 12 == 3 || seed % 6 == 4);
        gen_ring3 = gen_cpl3 || test_gen_v86(seed);
        gen_code_sel = gen_cpl3 ? 0x53 : 0x08;
        gen_ss_sel = gen_cpl3 ? 0x5b : 0x10;
        gen_tab_bits = 0;
        seg_bits = 0;
        gen_rm = test_gen_real_mode(seed) || test_gen_v86(seed) || gen_pm16;
        /* paging: one in three of the 32-bit protected mode seeds, half the
           V86 and 16-bit protected mode ones */
        gen_paging = (seed % 3 == 1) || (test_gen_v86(seed) && (seed / 6) % 2) || (gen_pm16 && (seed / 12) % 2);
        cur_a32 = !gen_rm;
        if (gen_rm) {
                gen_code_sel = TEST_RM_CS;
                gen_ss_sel = 0x9000;
        }
        if (gen_pm16)
                return gen_program_pm16(ram, chunks);
        if (test_gen_v86(seed))
                return gen_program_v86(ram, chunks);
        if (gen_rm)
                return gen_program_rm(ram, chunks);
        return gen_program_pm(ram, chunks);
}
