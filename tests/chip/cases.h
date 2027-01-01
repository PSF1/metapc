#ifndef _CHIP_CASES_H_
#define _CHIP_CASES_H_
/*
  The instructions tests/chip runs on a real CPU, each with the registers,
  flags and memory it starts from. They are made here, always the same and in
  the same order, by the floppy's program on the PC and by test-386
  (../cpu386/test_chip.c), so the floppy only keeps what the chip did.
  A change here makes the results already captured worthless: CASES_VERSION.

  No C library: it also runs without one.

  Copyright (C) 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdint.h>

#define CASES_VERSION 1

#define CHIP_CODE 0x50000
#define CHIP_MEM 0x60000
#define CHIP_MEM_SIZE 64
#define CHIP_STACK 0x67f00

/* The floppy: a track (18 sectors) is what is written at a time */
#define CHIP_TRACK_BYTES 9216
#define CHIP_STATUS_TRACK 7
#define CHIP_FIRST_TRACK 8
#define CHIP_TRACKS 160
#define CHIP_MAGIC 0x50494843 /* "CHIP" */
enum { GROUP_INFO, GROUP_INT, GROUP_MMX, GROUP_X87, GROUP_TIME, GROUP_OPCODES, GROUPS };
enum { NOT_RUN, STARTED, DONE, NOT_THERE, HUNG };
typedef struct {
        uint32_t magic, version, next_track;
        struct {
                uint32_t state, track, bytes, cases;
        } group[GROUPS];
} chip_status_t;

/* A result of GROUP_INT, GROUP_MMX and GROUP_OPCODES: a word that says what
   follows. The registers that changed, 4 bytes each, if bits 0 to 7; then: */
#define R_FLAGS 0x100  /* EFLAGS, 4 bytes, if they changed */
#define R_MEM 0x200    /* 8 bytes, a bit for each byte of CHIP_MEM that changed, and those bytes */
#define R_VECTOR 0x400 /* the exception, its error code (2 bytes) and how far EIP is from the start */
#define R_MM 0x800     /* MM0, if it changed */

typedef struct {
        const char *name;
        uint8_t code[16];
        int len;
        uint32_t regs[8];
        uint32_t flags;
        uint64_t mm[2];
        int mmx; /* mm is what MM0 and MM1 hold: 1 yes, 2 if the CPU has them */
        uint8_t mem[CHIP_MEM_SIZE];
} chip_case_t;

static chip_case_t chip_case;
static uint32_t chip_seed;
static void (*chip_give)(const chip_case_t *t);

static uint32_t chip_rnd(void) {
        chip_seed ^= chip_seed << 13;
        chip_seed ^= chip_seed >> 17;
        chip_seed ^= chip_seed << 5;
        return chip_seed;
}
static uint32_t chip_number(void) {
        static const uint32_t v[16] = {0,      1,      2,      0x7f,       0x80,       0xff,       0x7fff,     0x8000,
                                       0xffff, 0x8080, 0x99,   0x7fffffff, 0x80000000, 0xffffffff, 0x80008000, 0x12345678};
        uint32_t r = chip_rnd();

        return r & 0x10000 ? chip_rnd() : v[r & 15];
}
/* new numbers for the same code */
static void chip_operands(void) {
        int c;

        for (c = 0; c < 8; c++)
                chip_case.regs[c] = chip_number();
        chip_case.regs[4] = CHIP_STACK;
        chip_case.flags = 2 | (chip_rnd() & 0x8d5);
        for (c = 0; c < CHIP_MEM_SIZE; c += 4) {
                uint32_t n = chip_number();

                chip_case.mem[c] = n;
                chip_case.mem[c + 1] = n >> 8;
                chip_case.mem[c + 2] = n >> 16;
                chip_case.mem[c + 3] = n >> 24;
        }
}
static void chip_code(const char *name, int n, const uint8_t *code) {
        int c;

        chip_case.name = name;
        chip_case.len = n;
        for (c = 0; c < n; c++)
                chip_case.code[c] = code[c];
}
#define CODE_IS(name, ...)                                 \
        do {                                               \
                const uint8_t code_[] = {__VA_ARGS__};     \
                chip_code(name, sizeof(code_), code_);     \
        } while (0)
static void chip_times(int n) {
        while (n--) {
                chip_operands();
                chip_give(&chip_case);
        }
}
#define CHIP_MEM_BYTES (CHIP_MEM & 0xff), (CHIP_MEM >> 8 & 0xff), (CHIP_MEM >> 16 & 0xff), (CHIP_MEM >> 24)

/* op with a modrm of that reg: of bytes (size 0), words (1) and doublewords (2), on a register and in memory;
   imm: bytes of an immediate, -1: as wide as the operand */
static void chip_sizes(const char *name, int prefix, int op, int reg, int imm, int only_wide, int times) {
        int size, mem, n, c, t;

        for (size = only_wide; size < 3; size++)
                for (mem = 0; mem < 2; mem++)
                        for (t = 0; t < times; t++) {
                                uint8_t *b = chip_case.code;
                                int bytes = imm >= 0 ? imm : 1 << size;
                                uint32_t v;

                                n = 0;
                                chip_case.name = name;
                                if (size == 1)
                                        b[n++] = 0x66;
                                if (prefix)
                                        b[n++] = prefix;
                                b[n++] = only_wide ? op : op | (size != 0);
                                b[n++] = mem ? 0x05 | reg << 3 : 0xc3 | reg << 3; /* BL, BX or EBX */
                                for (c = 0; c < 4 && mem; c++)
                                        b[n++] = CHIP_MEM >> (8 * c);
                                v = chip_number();
                                for (c = 0; c < bytes; c++)
                                        b[n++] = v >> (8 * c);
                                chip_case.len = n;
                                chip_operands();
                                chip_give(&chip_case);
                        }
}

static void chip_int_cases(void (*give)(const chip_case_t *t)) {
        static const char *const alu[8] = {"ADD", "OR", "ADC", "SBB", "AND", "SUB", "XOR", "CMP"};
        static const char *const shift[8] = {"ROL", "ROR", "RCL", "RCR", "SHL", "SHR", "SAL", "SAR"};
        static const char *const unary[8] = {"TEST", "TEST_1", "NOT", "NEG", "MUL", "IMUL", "DIV", "IDIV"};
        static const char *const bits[8] = {0, 0, 0, 0, "BT", "BTS", "BTR", "BTC"};
        static const struct {
                const char *name;
                uint8_t len, code[3];
        } plain[] = {{"DAA", 1, {0x27}},          {"DAS", 1, {0x2f}},         {"AAA", 1, {0x37}},
                     {"AAS", 1, {0x3f}},          {"CWDE", 1, {0x98}},        {"CBW", 2, {0x66, 0x98}},
                     {"CDQ", 1, {0x99}},          {"CWD", 2, {0x66, 0x99}},   {"LAHF", 1, {0x9f}},
                     {"SAHF", 1, {0x9e}},         {"SALC", 1, {0xd6}},        {"CMC", 1, {0xf5}},
                     {"CLC", 1, {0xf8}},          {"STC", 1, {0xf9}},         {"CLD", 1, {0xfc}},
                     {"STD", 1, {0xfd}},          {"INTO", 1, {0xce}},        {"INT3", 1, {0xcc}},
                     {"ICEBP", 1, {0xf1}},        {"BSWAP", 2, {0x0f, 0xcb}}, {"BSWAP16", 3, {0x66, 0x0f, 0xcb}},
                     {"XCHG_EAX", 1, {0x93}},     {"INC", 1, {0x43}},         {"DEC", 1, {0x4b}}};
        static const struct {
                const char *name;
                uint8_t len, code[6];
        } stack[] = {{"PUSH", 1, {0x53}},          {"PUSH16", 2, {0x66, 0x53}},    {"PUSH_ESP", 1, {0x54}},
                     {"POP", 1, {0x5b}},           {"POP_ESP", 1, {0x5c}},         {"POP16", 2, {0x66, 0x5b}},
                     {"PUSHA", 1, {0x60}},         {"PUSHA16", 2, {0x66, 0x60}},   {"POPA16", 2, {0x66, 0x61}},
                     {"PUSH_imm8", 2, {0x6a, 0x85}}, {"PUSH_DS", 1, {0x1e}},       {"PUSH_FS16", 3, {0x66, 0x0f, 0xa0}},
                     {"ENTER", 4, {0xc8, 8, 0, 0}}, {"ENTER_1", 4, {0xc8, 4, 0, 1}}, {"PUSHF", 1, {0x9c}}};
        static const struct {
                const char *name;
                int op;
        } strings[] = {{"MOVS", 0xa4}, {"CMPS", 0xa6}, {"STOS", 0xaa}, {"LODS", 0xac}, {"SCAS", 0xae}};
        int c, i;

        chip_give = give;
        chip_seed = 2463534242u;
        chip_case.mmx = 0;
        for (c = 0; c < 8; c++) {
                chip_sizes(alu[c], 0, c << 3, 1, 0, 0, 16);     /* with CL, CX or ECX */
                chip_sizes(alu[c], 0, c << 3 | 2, 1, 0, 0, 8); /* the other way */
                chip_sizes(alu[c], 0, 0x80, c, -1, 0, 8);
        }
        for (c = 0; c < 8; c++) {
                chip_sizes(unary[c], 0, 0xf6, c, c < 2 ? -1 : 0, 0, c < 6 ? 16 : 48);
                chip_sizes(shift[c], 0, 0xd0, c, 0, 0, 12);
                chip_sizes(shift[c], 0, 0xd2, c, 0, 0, 40);
                chip_sizes(shift[c], 0, 0xc0, c, 1, 0, 24);
        }
        /* quotients that fit */
        for (c = 0; c < 200; c++) {
                CODE_IS(c & 1 ? "IDIV" : "DIV", 0xf7, c & 1 ? 0xfb : 0xf3);
                chip_operands();
                chip_case.regs[2] = c & 2 && c & 1 ? 0xffffffff : 0;
                chip_case.regs[3] = chip_rnd() >> (c >> 3);
                chip_give(&chip_case);
        }
        chip_sizes("INC", 0, 0xfe, 0, 0, 0, 16);
        chip_sizes("DEC", 0, 0xfe, 1, 0, 0, 16);
        chip_sizes("TEST", 0, 0x84, 1, 0, 0, 16);
        chip_sizes("XCHG", 0, 0x86, 1, 0, 0, 4);
        chip_sizes("XADD", 0x0f, 0xc0, 1, 0, 0, 16);
        chip_sizes("CMPXCHG", 0x0f, 0xb0, 1, 0, 0, 16);
        chip_sizes("MOVZX8", 0x0f, 0xb6, 1, 0, 1, 4);
        chip_sizes("MOVSX8", 0x0f, 0xbe, 1, 0, 1, 4);
        chip_sizes("MOVZX16", 0x0f, 0xb7, 1, 0, 1, 4);
        chip_sizes("MOVSX16", 0x0f, 0xbf, 1, 0, 1, 4);
        chip_sizes("IMUL2", 0x0f, 0xaf, 1, 0, 1, 48);
        chip_sizes("IMUL_imm8", 0, 0x6b, 1, 1, 1, 24);
        chip_sizes("SHLD", 0x0f, 0xa4, 1, 1, 1, 48);
        chip_sizes("SHLD_CL", 0x0f, 0xa5, 1, 0, 1, 48);
        chip_sizes("SHRD", 0x0f, 0xac, 1, 1, 1, 48);
        chip_sizes("SHRD_CL", 0x0f, 0xad, 1, 0, 1, 48);
        chip_sizes("BSF", 0x0f, 0xbc, 1, 0, 1, 32);
        chip_sizes("BSR", 0x0f, 0xbd, 1, 0, 1, 32);
        for (c = 4; c < 8; c++) {
                chip_sizes(bits[c], 0x0f, 0xba, c, 1, 1, 24);
                for (i = 0; i < 2; i++) { /* the register form, not in memory: it reaches far */
                        CODE_IS(bits[c], 0x66, 0x0f, 0x83 | c << 3, 0xcb);
                        chip_times(16);
                        CODE_IS(bits[c], 0x0f, 0x83 | c << 3, 0xcb);
                        chip_times(16);
                }
        }
        for (i = 0; i < (int)(sizeof(plain) / sizeof(plain[0])); i++) {
                chip_code(plain[i].name, plain[i].len, plain[i].code);
                chip_times(i < 4 ? 64 : 12);
        }
        for (c = 0; c < 32; c++) {
                CODE_IS("AAM", 0xd4, c < 16 ? 10 : c - 16);
                chip_times(4);
                CODE_IS("AAD", 0xd5, c < 16 ? 10 : c * 9);
                chip_times(4);
        }
        for (c = 0; c < 16; c++) {
                CODE_IS("SETcc", 0x0f, 0x90 | c, 0xc3);
                chip_times(6);
                CODE_IS("CMOVcc", 0x0f, 0x40 | c, 0xd9);
                chip_times(6);
        }
        CODE_IS("CMPXCHG8B", 0x0f, 0xc7, 0x0d, CHIP_MEM_BYTES);
        for (c = 0; c < 24; c++) {
                chip_operands();
                if (c & 1) { /* equal */
                        chip_case.regs[0] = chip_case.mem[0] | chip_case.mem[1] << 8 | chip_case.mem[2] << 16 |
                                            (uint32_t)chip_case.mem[3] << 24;
                        chip_case.regs[2] = chip_case.mem[4] | chip_case.mem[5] << 8 | chip_case.mem[6] << 16 |
                                            (uint32_t)chip_case.mem[7] << 24;
                }
                chip_give(&chip_case);
        }
        CODE_IS("BOUND", 0x62, 0x1d, CHIP_MEM_BYTES);
        chip_times(24);
        for (c = 0; c < 24; c++) {
                CODE_IS("ARPL", 0x63, 0xcb);
                chip_times(1);
                CODE_IS("LAR", 0x0f, 0x02, 0xcb);
                chip_operands();
                chip_case.regs[3] = c < 8 ? c * 8 + (c & 3) : chip_case.regs[3];
                chip_give(&chip_case);
                chip_case.code[1] = 3;
                chip_case.name = "LSL";
                chip_give(&chip_case);
        }
        /* the stack in CHIP_MEM */
        for (i = 0; i < (int)(sizeof(stack) / sizeof(stack[0])); i++)
                for (c = 0; c < 6; c++) {
                        chip_code(stack[i].name, stack[i].len, stack[i].code);
                        chip_operands();
                        chip_case.regs[4] = CHIP_MEM + 40;
                        chip_case.regs[5] = CHIP_MEM + 48;
                        chip_give(&chip_case);
                }
        for (c = 0; c < 64; c++) { /* not TF, NT or VM */
                uint32_t f = chip_rnd() & 0x00243ed5;

                CODE_IS(c & 1 ? "POPF16" : "POPF", 0x66, 0x9d);
                if (!(c & 1)) {
                        chip_case.code[0] = 0x9d;
                        chip_case.len = 1;
                }
                chip_operands();
                chip_case.regs[4] = CHIP_MEM + 40;
                for (i = 0; i < 4; i++)
                        chip_case.mem[40 + i] = f >> (8 * i);
                chip_give(&chip_case);
        }
        for (i = 0; i < 5; i++)
                for (c = 0; c < 36; c++) {
                        int n = 0;

                        chip_case.name = strings[i].name;
                        if (c % 3 == 1)
                                chip_case.code[n++] = 0x66;
                        if (c % 4)
                                chip_case.code[n++] = c % 4 == 1 ? 0xf2 : 0xf3;
                        chip_case.code[n++] = strings[i].op | (c % 3 != 0);
                        chip_case.len = n;
                        chip_operands();
                        chip_case.flags |= c & 16 ? 0x400 : 0;
                        chip_case.regs[1] = c % 5;
                        chip_case.regs[6] = CHIP_MEM + 24 + (c & 3);
                        chip_case.regs[7] = CHIP_MEM + 28 + (c >> 1 & 3);
                        chip_give(&chip_case);
                }
}

static uint32_t chip_float(void) {
        static const uint32_t v[12] = {0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x40000000, 0x7f7fffff,
                                       0x00800000, 0x3f7fffff, 0x4b000000, 0xcf000000, 0x46fffe00, 0x40490fdb};
        uint32_t r = chip_rnd();

        if ((r & 7) == 0)
                return v[(r >> 8) % 12];
        /* a normal number, most of them not far from 1 */
        return (r & 0x807fffff) | ((r >> 26 & 3) ? 117 + chip_rnd() % 21 : 1 + chip_rnd() % 254) << 23;
}

static void chip_mmx_cases(void (*give)(const chip_case_t *t)) {
        static const uint8_t ops[] = {0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x74, 0x75, 0x76,
                                      0xd1, 0xd2, 0xd3, 0xd5, 0xd8, 0xd9, 0xdb, 0xdc, 0xdd, 0xdf, 0xe1, 0xe2, 0xe5, 0xe8, 0xe9,
                                      0xeb, 0xec, 0xed, 0xef, 0xf1, 0xf2, 0xf3, 0xf5, 0xf8, 0xf9, 0xfa, 0xfc, 0xfd, 0xfe};
        /* 3DNow!, by its last byte */
        static const struct {
                const char *name;
                int op;
        } now[] = {{"PI2FD", 0x0d},   {"PF2ID", 0x1d},    {"PFCMPGE", 0x90}, {"PFMIN", 0x94},    {"PFRCP", 0x96},
                   {"PFRSQRT", 0x97}, {"PFSUB", 0x9a},    {"PFADD", 0x9e},   {"PFCMPGT", 0xa0},  {"PFMAX", 0xa4},
                   {"PFRCPIT1", 0xa6}, {"PFRSQIT1", 0xa7}, {"PFSUBR", 0xaa},  {"PFACC", 0xae},    {"PFCMPEQ", 0xb0},
                   {"PFMUL", 0xb4},   {"PFRCPIT2", 0xb6}, {"PMULHRW", 0xb7}, {"PAVGUSB", 0xbf}};
        int c, i;

        chip_give = give;
        chip_seed = 88172645u;
        chip_case.mmx = 1;
        for (i = 0; i < (int)sizeof(ops); i++)
                for (c = 0; c < 24; c++) {
                        CODE_IS("MMX", 0x0f, ops[i], 0xc1);
                        chip_operands();
                        chip_case.mm[0] = chip_number() | (uint64_t)chip_number() << 32;
                        chip_case.mm[1] = chip_number() | (uint64_t)chip_number() << 32;
                        if (((ops[i] & 0xf0) == 0xd0 || (ops[i] & 0xf0) == 0xe0 || (ops[i] & 0xf0) == 0xf0) && (ops[i] & 15) && (ops[i] & 15) < 4)
                                chip_case.mm[1] = c < 20 ? (uint64_t)c * 3 : chip_case.mm[1]; /* a count */
                        chip_give(&chip_case);
                }
        for (i = 0; i < (int)(sizeof(now) / sizeof(now[0])); i++)
                for (c = 0; c < (now[i].op >= 0x96 && now[i].op <= 0x97 ? 1500 : 150); c++) {
                        CODE_IS(now[i].name, 0x0f, 0x0f, 0xc1, now[i].op);
                        chip_operands();
                        chip_case.mm[0] = chip_float() | (uint64_t)chip_float() << 32;
                        chip_case.mm[1] = chip_float() | (uint64_t)chip_float() << 32;
                        if (now[i].op == 0x0d || now[i].op >= 0xb7)
                                chip_case.mm[1] = chip_number() | (uint64_t)chip_number() << 32;
                        chip_give(&chip_case);
                }
        chip_case.mmx = 0;
}

/* Every opcode of 0F, for whether the CPU has it: with a register and in
   memory. Not those that jump, change the system's registers, load a segment,
   or stop the CPU. */
static void chip_opcode_cases(void (*give)(const chip_case_t *t)) {
        static const uint8_t no[][2] = {{0x00, 0x01}, {0x05, 0x09}, {0x20, 0x27}, {0x30, 0x37}, {0x80, 0x8f},
                                        {0xa0, 0xa2}, {0xa8, 0xaa}, {0xae, 0xae}, {0xb2, 0xb2}, {0xb4, 0xb5},
                                        {0xc8, 0xcf}}; /* BSWAP, which has its own */
        static const uint8_t immediate[] = {0x0f, 0x70, 0x71, 0x72, 0x73, 0xa4, 0xac, 0xba, 0xc2, 0xc4, 0xc5, 0xc6};
        static const uint8_t sixty[] = {0x82, 0xf1, 0xd6};
        int c, i, mem;

        chip_give = give;
        chip_seed = 521288629u;
        chip_case.mmx = 2;
        chip_case.mm[0] = 0x0123456789abcdefull;
        chip_case.mm[1] = 0x0002000300050007ull;
        for (c = 0; c < 256; c++) {
                for (i = 0; i < (int)(sizeof(no) / sizeof(no[0])); i++)
                        if (c >= no[i][0] && c <= no[i][1])
                                break;
                if (i < (int)(sizeof(no) / sizeof(no[0])))
                        continue;
                for (mem = 0; mem < 2; mem++) {
                        if (mem)
                                CODE_IS("0F", 0x0f, c, 0x05, CHIP_MEM_BYTES, 0);
                        else
                                CODE_IS("0F", 0x0f, c, 0xc1, 0);
                        for (i = 0; i < (int)sizeof(immediate) && immediate[i] != c; i++)
                                ;
                        if (i == (int)sizeof(immediate))
                                chip_case.len--;
                        if (c == 0x0e || c == 0x77) /* FEMMS and EMMS: nothing follows */
                                chip_case.len = 2;
                        chip_operands();
                        chip_case.regs[0] = 5; /* a bit's number, for BTS and the like: near */
                        chip_give(&chip_case);
                }
        }
        for (i = 0; i < (int)sizeof(sixty); i++) {
                CODE_IS("one byte", sixty[i], 0xc1, 1);
                if (i)
                        chip_case.len = 1;
                chip_times(2);
        }
}

/* ---- How long they take ---- */

typedef struct {
        const char *name;
        uint8_t len, code[14];
        uint8_t fpu; /* 1: it needs an x87, 2: MMX, 3: 3DNow! */
} chip_timed_t;
#define CHIP_UNROLL 16

#define M CHIP_MEM_BYTES
static const chip_timed_t chip_timed[] = {
        {"(the loop)", 0, {0}, 0},
        {"nop", 1, {0x90}, 0},
        {"mov ebx,edx", 2, {0x89, 0xd3}, 0},
        {"mov ebx,1", 5, {0xbb, 1, 0, 0, 0}, 0},
        {"mov ebx,[m]", 6, {0x8b, 0x1d, M}, 0},
        {"mov [m],ebx", 6, {0x89, 0x1d, M}, 0},
        {"mov [m],imm", 10, {0xc7, 0x05, M, 1, 0, 0, 0}, 0},
        {"mov bx,[m]", 7, {0x66, 0x8b, 0x1d, M}, 0},
        {"mov ebx,[m+2] across 4", 6, {0x8b, 0x1d, 2, CHIP_MEM >> 8 & 0xff, CHIP_MEM >> 16, 0}, 0},
        {"mov ebx,[esi]", 2, {0x8b, 0x1e}, 0},
        {"mov ebx,[esi+edi]", 3, {0x8b, 0x1c, 0x3e}, 0},
        {"lea ebx,[esi+edi*4+8]", 4, {0x8d, 0x5c, 0xbe, 8}, 0},
        {"movzx ebx,dl", 3, {0x0f, 0xb6, 0xda}, 0},
        {"movsx ebx,dl", 3, {0x0f, 0xbe, 0xda}, 0},
        {"add ebx,edx", 2, {0x01, 0xd3}, 0},
        {"add ebx,[m]", 6, {0x03, 0x1d, M}, 0},
        {"add [m],ebx", 6, {0x01, 0x1d, M}, 0},
        {"adc ebx,edx", 2, {0x11, 0xd3}, 0},
        {"cmp ebx,edx", 2, {0x39, 0xd3}, 0},
        {"inc ebx", 1, {0x43}, 0},
        {"neg ebx", 2, {0xf7, 0xdb}, 0},
        {"shl ebx,1", 2, {0xd1, 0xe3}, 0},
        {"shl ebx,5", 3, {0xc1, 0xe3, 5}, 0},
        {"shl ebx,cl", 2, {0xd3, 0xe3}, 0},
        {"rol ebx,5", 3, {0xc1, 0xc3, 5}, 0},
        {"rcl ebx,1", 2, {0xd1, 0xd3}, 0},
        {"rcl ebx,5", 3, {0xc1, 0xd3, 5}, 0},
        {"shld ebx,edx,5", 4, {0x0f, 0xa4, 0xd3, 5}, 0},
        {"bsf ebx,edx", 3, {0x0f, 0xbc, 0xda}, 0},
        {"bsr ebx,edx", 3, {0x0f, 0xbd, 0xda}, 0},
        {"bt ebx,5", 4, {0x0f, 0xba, 0xe3, 5}, 0},
        {"bts ebx,5", 4, {0x0f, 0xba, 0xeb, 5}, 0},
        {"bswap ebx", 2, {0x0f, 0xcb}, 0},
        {"xadd ebx,ebp", 3, {0x0f, 0xc1, 0xeb}, 0},
        {"xchg ebx,ebp", 2, {0x87, 0xeb}, 0},
        {"xchg [m],ebx", 6, {0x87, 0x1d, M}, 0},
        {"setz bl", 3, {0x0f, 0x94, 0xc3}, 0},
        {"cdq", 1, {0x99}, 0},
        {"cwde", 1, {0x98}, 0},
        {"imul ebx,ebp", 3, {0x0f, 0xaf, 0xdd}, 0},
        {"imul ebx,ebp,3", 3, {0x6b, 0xdd, 3}, 0},
        {"mul ebp", 2, {0xf7, 0xe5}, 0},
        {"xor edx,edx; div ebp", 4, {0x31, 0xd2, 0xf7, 0xf5}, 0},
        {"xor edx,edx; idiv ebp", 4, {0x31, 0xd2, 0xf7, 0xfd}, 0},
        {"xor edx,edx", 2, {0x31, 0xd2}, 0},
        {"xor ax,ax; div bl", 5, {0x66, 0x31, 0xc0, 0xf6, 0xf3}, 0},
        {"aam", 2, {0xd4, 10}, 0},
        {"aad", 2, {0xd5, 10}, 0},
        {"daa", 1, {0x27}, 0},
        {"push ebx; pop ebx", 2, {0x53, 0x5b}, 0},
        {"push [m]; pop [m]", 12, {0xff, 0x35, M, 0x8f, 0x05, M}, 0},
        {"pusha; popa", 2, {0x60, 0x61}, 0},
        {"pushf; popf", 2, {0x9c, 0x9d}, 0},
        {"enter 8,0; leave", 5, {0xc8, 8, 0, 0, 0xc9}, 0},
        {"jmp short +0", 2, {0xeb, 0}, 0},
        {"stc; jc +0", 3, {0xf9, 0x72, 0}, 0},
        {"stc; jnc +0", 3, {0xf9, 0x73, 0}, 0},
        {"stc", 1, {0xf9}, 0},
        {"call +0; pop ebx", 6, {0xe8, 0, 0, 0, 0, 0x5b}, 0},
        {"lodsd; mov esi,[m+8]", 7, {0xad, 0x8b, 0x35, 8, CHIP_MEM >> 8 & 0xff, CHIP_MEM >> 16, 0}, 0},
        {"mov eax,cr0", 3, {0x0f, 0x20, 0xc0}, 0},
        {"mov ax,ds; mov ds,ax", 4, {0x8c, 0xd8, 0x8e, 0xd8}, 0},
        {"cli", 1, {0xfa}, 0},
        {"in al,61h", 2, {0xe4, 0x61}, 0},
        {"fld1; fstp st(0)", 4, {0xd9, 0xe8, 0xdd, 0xd8}, 1},
        {"fld m64; fstp st(0)", 8, {0xdd, 0x05, M, 0xdd, 0xd8}, 1},
        {"fld st(0); fstp st(0)", 4, {0xd9, 0xc0, 0xdd, 0xd8}, 1},
        {"fxch", 2, {0xd9, 0xc9}, 1},
        {"fadd st(1)", 2, {0xd8, 0xc1}, 1},
        {"fmul st(1)", 2, {0xd8, 0xc9}, 1},
        {"fdiv st(1)", 2, {0xd8, 0xf1}, 1},
        {"fcom st(1)", 2, {0xd8, 0xd1}, 1},
        {"fchs", 2, {0xd9, 0xe0}, 1},
        {"fst m64", 6, {0xdd, 0x15, 16, CHIP_MEM >> 8 & 0xff, CHIP_MEM >> 16, 0}, 1},
        {"fild m32; fistp m32", 12,
         {0xdb, 0x05, 8, CHIP_MEM >> 8 & 0xff, CHIP_MEM >> 16, 0, 0xdb, 0x1d, 16, CHIP_MEM >> 8 & 0xff, CHIP_MEM >> 16, 0}, 1},
        {"fld st(0); fsqrt; fstp st(0)", 6, {0xd9, 0xc0, 0xd9, 0xfa, 0xdd, 0xd8}, 1},
        {"fld st(0); fsin; fstp st(0)", 6, {0xd9, 0xc0, 0xd9, 0xfe, 0xdd, 0xd8}, 1},
        {"fld st(0); frndint; fstp st(0)", 6, {0xd9, 0xc0, 0xd9, 0xfc, 0xdd, 0xd8}, 1},
        {"fnstsw ax", 2, {0xdf, 0xe0}, 1},
        {"fnstcw [m]", 6, {0xd9, 0x3d, 16, CHIP_MEM >> 8 & 0xff, CHIP_MEM >> 16, 0}, 1},
        {"paddd mm0,mm1", 3, {0x0f, 0xfe, 0xc1}, 2},
        {"pmullw mm0,mm1", 3, {0x0f, 0xd5, 0xc1}, 2},
        {"pmaddwd mm0,mm1", 3, {0x0f, 0xf5, 0xc1}, 2},
        {"psllq mm0,1", 4, {0x0f, 0x73, 0xf0, 1}, 2},
        {"movq mm0,[m]", 7, {0x0f, 0x6f, 0x05, M}, 2},
        {"movd mm0,ebx", 3, {0x0f, 0x6e, 0xc3}, 2},
        {"emms", 2, {0x0f, 0x77}, 2},
        {"pfadd mm0,mm1", 4, {0x0f, 0x0f, 0xc1, 0x9e}, 3},
        {"pfmul mm0,mm1", 4, {0x0f, 0x0f, 0xc1, 0xb4}, 3},
        {"pfrcp mm0,mm1", 4, {0x0f, 0x0f, 0xc1, 0x96}, 3},
        {"femms", 2, {0x0f, 0x0e}, 3},
};
#undef M
#define CHIP_TIMED ((int)(sizeof(chip_timed) / sizeof(chip_timed[0])))

#endif
