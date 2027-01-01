/*
  The x87 against a real one: each test of data/x87.txt.gz is an instruction,
  the registers, control word and memory operand it starts from, and what the
  host's CPU left (see data/README.md, which says which CPU). "x87-capture"
  makes the file, on --core hardware; "x87" runs it on any core.

  MetaPC keeps the x87 registers as doubles, so the numbers the tests start
  from are doubles too, and the chip worked with the control word's precision
  at 53 bits. What is compared is what a program sees of that: each register
  (rounded to a double), which ones are empty, the top of the stack, the
  condition codes the instruction defines, the control word and the memory it
  writes. Results of the transcendental instructions may be a few units in the
  last place apart. Not compared: the exception flags of the status word,
  which MetaPC does not keep, and the instruction and operand pointers.

  On the dynarec each test runs three times, as in test_singlestep.c, and the
  third is the one compared.

  Copyright (C) 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "x87.h"
#include "mem.h"
#include "timer.h"

#include "moo.h"
#include "test_386.h"
#include "test_hardware.h"

#define CODE 0x10000
#define OPERAND 0x101000
#define OPERAND_MAX 108
#define CC (C0 | C1 | C2 | C3)
#define CC_COMPARE (C0 | C2 | C3)

typedef struct {
        char name[32];
        uint8_t code[8];
        int code_len;
        uint16_t cw;
        int regs; /* how many registers are not empty when it starts */
        double st[8];
        uint8_t mem[OPERAND_MAX];
        int mem_len; /* of the operand, read or written */
        uint16_t sw_mask; /* the condition codes it defines */
        int ulps; /* how far a result may be, 0 for exact */
} x87_test_t;

typedef struct {
        x87_reg_t st[8]; /* in the order of the stack */
        uint8_t full;    /* a bit for each of st that is not empty */
        uint16_t cw, sw, ax;
        uint8_t mem[OPERAND_MAX];
} x87_result_t;

static uint64_t bits_of(double d) {
        uint64_t i;

        memcpy(&i, &d, 8);
        return i;
}
static double double_of(uint64_t i) {
        double d;

        memcpy(&d, &i, 8);
        return d;
}

static x87_reg_t extended(double d) {
        uint64_t i = bits_of(d), man = (i & 0xfffffffffffffull) << 11;
        int e = (i >> 52) & 0x7ff;
        x87_reg_t r;

        if (e == 0x7ff)
                e = 0x7fff;
        else if (e)
                e += 16383 - 1023;
        else if (man) {
                for (e = 1 + 16383 - 1023; !(man >> 63); e--)
                        man <<= 1;
                man &= ~(1ull << 63);
        }
        r.man = man | (e ? 1ull << 63 : 0);
        r.se = e | (i >> 63) << 15;
        return r;
}
/* Rounded to the nearest double, as FSTP m64 does */
static double rounded(const x87_reg_t *r) {
        uint64_t sign = (uint64_t)(r->se >> 15) << 63, man = r->man, out, rest, half;
        int e = (r->se & 0x7fff) - 16383 + 1023, shift = 11;

        if ((r->se & 0x7fff) == 0x7fff)
                return double_of(sign | 0x7ff0000000000000ull | ((man << 1) >> 12));
        if (!man)
                return double_of(sign);
        if (e >= 0x7ff)
                return double_of(sign | 0x7ff0000000000000ull);
        if (e <= 0) {
                shift += 1 - e;
                e = 0;
                if (shift > 64)
                        return double_of(sign);
        }
        if (shift == 64) {
                out = 0;
                rest = man;
                half = 1ull << 63;
        } else {
                out = man >> shift;
                rest = man & ((1ull << shift) - 1);
                half = 1ull << (shift - 1);
        }
        if (rest > half || (rest == half && (out & 1)))
                out++;
        out = e ? ((uint64_t)e << 52) + (out - (1ull << 52)) : out;
        if (out >= 0x7ff0000000000000ull)
                out = 0x7ff0000000000000ull;
        return double_of(sign | out);
}

/* ---- Running one ---- */

static void (*core_exec)(int cycs);
static int core_dynarec, on_hardware;
static int ran_recompiled; /* the last one did */

static void run(const x87_test_t *t, x87_result_t *r) {
        int pass, c;

        cpu_recomp_blocks = 0;
        for (pass = 0; pass < (core_dynarec ? 3 : 1); pass++) {
                cpu_state.abrt = 0;
                cpu_state.pc = CODE;
                cpu_state.flags = 2;
                cpu_state.eflags = 0;
                flags_extract();
                for (c = 0; c < 8; c++)
                        cpu_state.regs[c].l = 0x55550000;
                ESP = 0x9f000;
                memset(&ram[OPERAND - 4], 0xcc, OPERAND_MAX + 8);
                memcpy(&ram[OPERAND], t->mem, t->mem_len);
                cpu_state.TOP = (8 - t->regs) & 7;
                cpu_state.npxc = t->cw;
                cpu_state.npxs = CC;
                cpu_state.ismmx = 0;
                for (c = 0; c < 8; c++) {
                        int p = (cpu_state.TOP + c) & 7;

                        cpu_state.ST[p] = c < t->regs ? t->st[c] : 0.0;
                        cpu_state.tag[p] = c < t->regs ? TAG_VALID : TAG_EMPTY;
                        cpu_state.MM[p].q = 0;
                        cpu_state.MM_w4[p] = 0;
                }
                codegen_set_rounding_mode((t->cw >> 10) & 3);
#ifdef TEST_WITH_HARDWARE
                if (on_hardware) {
                        hw_fpu_set = 1;
                        hw_stop_at = CODE + t->code_len;
                        hw_copy = OPERAND + 0x1000;
                        memset(&hw_fpu, 0, sizeof(hw_fpu));
                        hw_fpu.cw = t->cw;
                        hw_fpu.sw = CC | (cpu_state.TOP << 11);
                        for (c = 0; c < t->regs; c++) {
                                hw_fpu.st[c] = extended(t->st[c]);
                                hw_fpu.full |= 1 << ((cpu_state.TOP + c) & 7);
                        }
                }
#endif
                if (core_dynarec) {
                        for (c = 0; c < 10 && cpu_state.pc == CODE; c++) {
                                cycles = 0;
                                cycles_main = 1 - 2000; /* one block */
                                core_exec(2000);
                        }
                } else {
                        cycles = 0;
                        timer_target = (uint32_t)tsc;
                        core_exec(1);
                }
        }
        ran_recompiled = cpu_recomp_blocks > 0;
        memset(r, 0, sizeof(*r));
        for (c = 0; c < 8; c++) {
                int p = (cpu_state.TOP + c) & 7;

                if (cpu_state.tag[p] != TAG_EMPTY)
                        r->full |= 1 << c;
                r->st[c] = extended(cpu_state.ST[p]);
#ifdef TEST_WITH_HARDWARE
                if (on_hardware)
                        r->st[c] = hw_fpu.st[c];
#endif
        }
        r->cw = cpu_state.npxc;
        r->sw = (cpu_state.npxs & ~0x3800) | (cpu_state.TOP & 7) << 11;
        r->ax = AX;
        memcpy(r->mem, &ram[OPERAND], OPERAND_MAX);
}

static void start(void (*exec)(int cycs), int dynarec) {
        static const uint8_t boot_end[] = {0xeb, 0xfe};
        int c;

        core_exec = exec;
        core_dynarec = dynarec;
#ifdef TEST_WITH_HARDWARE
        on_hardware = exec == hw_exec;
#endif
        /* the boot code leaves the CPU in 32-bit flat protected mode */
        test_boot(TEST_PROGRAM_ENTRY);
        memcpy(&ram[TEST_PROGRAM_ENTRY], boot_end, 2);
        for (c = 0; c < 3; c++) {
                timer_target = (uint32_t)tsc + 20000;
                cycles = 0;
                core_exec(20000);
        }
        cr0 &= ~0xe; /* no MP, EM or TS */
        cr0 |= 0x20;
}

static void place(const x87_test_t *t) {
        int c;

        for (c = 0; c < 16; c++) {
                uint8_t v = c < t->code_len ? t->code[c] : c == t->code_len ? 0xeb : c == t->code_len + 1 ? 0xfe : 0x90;

                mem_write_ramb_page(CODE + c, v, &pages[CODE >> 12]);
        }
}

/* ---- The file: a line for each test, its fields separated by spaces ---- */

static const char *put_hex(const uint8_t *p, int n) {
        static char s[2 * OPERAND_MAX + 2];
        int c;

        if (!n)
                return "-";
        for (c = 0; c < n; c++)
                sprintf(s + 2 * c, "%02x", p[c]);
        return s;
}
static int get_hex(const char *s, uint8_t *p, int max) {
        int n = 0;
        unsigned v;

        while (*s && *s != '-' && n < max && sscanf(s, "%2x", &v) == 1) {
                p[n++] = v;
                s += 2;
        }
        return n;
}

#ifdef TEST_WITH_HARDWARE
/* ---- Making it ---- */

static FILE *out;
static int written;

static void capture(const x87_test_t *t) {
        x87_result_t r;
        int c;

        place(t);
        run(t, &r);
        if (cpu_state.pc != CODE + (uint32_t)t->code_len) {
                fprintf(stderr, "%s ends at %x\n", t->name, cpu_state.pc);
                exit(2);
        }
        fprintf(out, "%s %s", t->name, put_hex(t->code, t->code_len));
        fprintf(out, " %03x %04x %d %d", t->cw, t->sw_mask, t->ulps, t->regs);
        for (c = 0; c < t->regs; c++)
                fprintf(out, " %016llx", (unsigned long long)bits_of(t->st[c]));
        fprintf(out, " %s", put_hex(t->mem, t->mem_len));
        fprintf(out, " > %03x %04x %04x %02x", r.cw, r.sw, r.ax, r.full);
        for (c = 0; c < 8; c++)
                if (r.full & (1 << c))
                        fprintf(out, " %04x:%016llx", r.st[c].se, (unsigned long long)r.st[c].man);
        fprintf(out, " %s\n", put_hex(r.mem, t->mem_len));
        written++;
}

static double values[80];
static int value_count;

static x87_test_t t;
static void op(const char *name, int b0, int b1, int mask, int ulps) {
        memset(&t, 0, sizeof(t));
        snprintf(t.name, sizeof(t.name), "%s", name);
        t.code[0] = b0;
        t.code[1] = b1;
        t.code_len = 2;
        t.sw_mask = mask;
        t.ulps = ulps;
        t.cw = 0x27f;
}
/* the same with the operand in memory: mem_len bytes of it */
static void mem_op(const char *name, int b0, int reg, int mask, int mem_len) {
        op(name, b0, 0x05 | reg << 3, mask, 0);
        t.code[2] = OPERAND & 0xff;
        t.code[3] = (OPERAND >> 8) & 0xff;
        t.code[4] = (OPERAND >> 16) & 0xff;
        t.code_len = 6;
        t.mem_len = mem_len;
}
static void st(double a, double b, double c) { /* three registers, b and c under a */
        t.regs = 3;
        t.st[0] = a;
        t.st[1] = b;
        t.st[2] = c;
}
static void every_rounding(void) {
        int rc;

        for (rc = 0; rc < 4; rc++) {
                t.cw = 0x27f | rc << 10;
                capture(&t);
        }
        t.cw = 0x27f;
}

static void make_values(void) {
        static const uint64_t special[] = {
                0x0000000000000000, 0x8000000000000000, 0x3ff0000000000000, 0xbff0000000000000, /* 0, -0, 1, -1 */
                0x3fe0000000000000, 0xbfe0000000000000, 0x3ff8000000000000, 0xbff8000000000000, /* 0.5, 1.5 */
                0x4004000000000000, 0xc004000000000000, 0x4008000000000000, 0xc01c000000000000, /* 2.5, -2.5, 3, -7 */
                0x4059000000000000, 0x3fb999999999999a, 0xbfd3333333333333, 0x400921fb54442d18, /* 100, 0.1, -0.3, pi */
                0x3ff921fb54442d18, 0x3fefffffffffffff, 0x3ff0000000000001, 0x40dfffc000000000, /* pi/2, 1-, 1+, 32767 */
                0x40dfffe000000000, 0xc0e0001000000000, 0x41dfffffffc00000, 0x41e0000000000000, /* 32767.5, -32768.5, 2^31-1, 2^31 */
                0xc1e0000000200000, 0x43abc16d674ec7ff, 0x43abc16d674ec800, 0xc341c37937e08000, /* -2^31-1, 1e18-, 1e18, -1e16 */
                0x43dfffffffffffff, 0x43e0000000000000, 0xc3e0000000000000, 0x433fffffffffffff, /* 2^63-, 2^63, -2^63, 2^53-1 */
                0x4330000000000001, 0x432fffffffffffff, 0x7e37e43c8800759c, 0x01a56e1fc2f8f359, /* 2^52+1, 2^52-0.5, 1e300, 1e-300 */
                0x7fefffffffffffff, 0x0010000000000000, 0x0000000000000001, 0x800fffffffffffff, /* max, min, denormals */
                0x7ff0000000000000, 0xfff0000000000000, 0x7ff8000000000123, 0xfff8000000000000, /* inf, NaN */
                0x3e7ad7f29abcaf48, 0xbc39e3c8f1b5e6c5, 0x3f50624dd2f1a9fc, 0x40fe240c9fbe76c9, /* 1e-7, -1.4e-18, 0.001, 123456.789 */
                0x47efffffe0000000, 0x47effffff0000000, 0x36a0000000000000, 0x3690000000000000, /* the edges of a float */
        };
        uint32_t x = 2463534242u;
        int c, i;

        for (c = 0; c < (int)(sizeof(special) / sizeof(special[0])); c++)
                values[value_count++] = double_of(special[c]);
        for (c = 0; c < 12; c++) {
                uint64_t v = 0;

                for (i = 0; i < 2; i++) {
                        x ^= x << 13;
                        x ^= x >> 17;
                        x ^= x << 5;
                        v = v << 32 | x;
                }
                /* within 2^16 of 1 either way */
                v = (v & 0x800fffffffffffffull) | (uint64_t)(1023 - 16 + (v >> 52) % 33) << 52;
                values[value_count++] = double_of(v);
        }
}

int test_x87_capture(void (*exec)(int cycs), const char *file) {
        static const char *const arith[8] = {"FADD", "FMUL", "FCOM", "FCOMP", "FSUB", "FSUBR", "FDIV", "FDIVR"};
        static const struct {
                const char *name;
                int op, mask, ulps, roundings;
        } unary[] = {{"FCHS", 0xe0, 0, 0, 0},          {"FABS", 0xe1, 0, 0, 0},     {"FTST", 0xe4, CC_COMPARE, 0, 0},
                     {"FXAM", 0xe5, CC, 0, 0},         {"F2XM1", 0xf0, 0, 2, 0},    {"FPTAN", 0xf2, C2, 2, 0},
                     {"FSQRT", 0xfa, 0, 0, 1},         {"FSINCOS", 0xfb, C2, 2, 0}, {"FRNDINT", 0xfc, 0, 0, 1},
                     {"FSIN", 0xfe, C2, 2, 0},         {"FCOS", 0xff, C2, 2, 0}},
          binary[] = {{"FYL2X", 0xf1, 0, 2, 0}, {"FPATAN", 0xf3, 0, 2, 0}, {"FPREM1", 0xf5, CC, 0, 0},
                      {"FPREM", 0xf8, CC, 0, 0}, {"FYL2XP1", 0xf9, 0, 2, 0}, {"FSCALE", 0xfd, 0, 0, 0}},
          others[] = {{"FLD1", 0xd9e8, 0, 0, 1},     {"FLDL2T", 0xd9e9, 0, 1, 0},  {"FLDL2E", 0xd9ea, 0, 1, 0},
                      {"FLDPI", 0xd9eb, 0, 1, 0},    {"FLDLG2", 0xd9ec, 0, 1, 0},  {"FLDLN2", 0xd9ed, 0, 1, 0},
                      {"FLDZ", 0xd9ee, 0, 0, 1},     {"FLD_ST2", 0xd9c2, 0, 0, 0}, {"FXCH_ST2", 0xd9ca, 0, 0, 0},
                      {"FST_ST1", 0xddd1, 0, 0, 0},  {"FSTP_ST2", 0xddda, 0, 0, 0}, {"FFREE_ST1", 0xddc1, 0, 0, 0},
                      {"FDECSTP", 0xd9f6, 0, 0, 0},  {"FINCSTP", 0xd9f7, 0, 0, 0}, {"FNOP", 0xd9d0, 0, 0, 0},
                      {"FNSTSW_AX", 0xdfe0, CC, 0, 0}, {"FNCLEX", 0xdbe2, 0, 0, 0}, {"FNINIT", 0xdbe3, CC, 0, 0}};
        static const struct {
                const char *name;
                int op, reg, size;
        } loads[] = {{"FLD_m32", 0xd9, 0, 4},  {"FLD_m64", 0xdd, 0, 8},   {"FLD_m80", 0xdb, 5, 10}, {"FILD_m16", 0xdf, 0, 2},
                     {"FILD_m32", 0xdb, 0, 4}, {"FILD_m64", 0xdf, 5, 8},  {"FBLD", 0xdf, 4, 10}},
          stores[] = {{"FST_m32", 0xd9, 2, 4},    {"FSTP_m32", 0xd9, 3, 4},  {"FST_m64", 0xdd, 2, 8},   {"FSTP_m64", 0xdd, 3, 8},
                      {"FSTP_m80", 0xdb, 7, 10},  {"FIST_m16", 0xdf, 2, 2},  {"FISTP_m16", 0xdf, 3, 2}, {"FIST_m32", 0xdb, 2, 4},
                      {"FISTP_m32", 0xdb, 3, 4},  {"FISTP_m64", 0xdf, 7, 8}, {"FBSTP", 0xdf, 6, 10}},
          envs[] = {{"FNSTENV", 0xd9, 6, 28}, {"FNSAVE", 0xdd, 6, 108}, {"FNSTCW", 0xd9, 7, 2}, {"FNSTSW", 0xdd, 7, 2}};
        static const char *const extended_loads[] = {
                "ffffffffffffffffff3f", "00fcffffffffffffff3f", "00f8ffffffffffffff3f", "0004000000000080ff3f", /* rounding */
                "000c000000000080ff3f", "0104000000000080ff3f", "0000000000000080ff7e", "0000000000000080ff43", /* too large */
                "0000000000000080fe43", "00fcfffffffffffffe43", "00f8fffffffffffffe43", "0000000000000080ff3b", /* the smallest */
                "0000000000000080013c", "0000000000000080003c", "0000000000000080cd3b", "0000000000000080cc3b",
                "0000000000000080cb3b", "00000000000000800100", "01000000000000000000", "0000000000000080ffff",
                "0000000000000080ff7f", "00000000000000c0ff7f", "00000000000000c0ffff", "35c26821a2da0fc90040",
                "0000000000000080ffc3", "000000000000c0800e40", "1234567890abcdefff3f", "1234567890abcdefffbf"};
        static const char *const bcds[] = {"00000000000000000000", "00000000000000000080", "01000000000000000000",
                                           "99999999999999999900", "99999999999999999980", "78563412907856341200",
                                           "15000000000000000080", "00000000000000000100", "21436587092143658700"};
        static const uint8_t ints[][8] = {{0}, {1}, {0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff},
                                          {0xff, 0x7f, 0xff, 0x7f, 0xff, 0xff, 0xff, 0x7f}, {0, 0x80, 0, 0x80, 0, 0, 0, 0x80},
                                          {0xff, 0xff, 0xff, 0x7f, 0, 0, 0x20, 0}, {0x39, 0x30, 1, 2, 3, 4, 5, 0xe6},
                                          {1, 0, 0, 0, 0, 0, 0x20, 0}};
        int c, d, i;

        out = fopen(file, "wb");
        if (!out) {
                fprintf(stderr, "cannot write %s\n", file);
                return 1;
        }
        make_values();
        start(exec, 0);
#define COUNT(a) ((int)(sizeof(a) / sizeof(a[0])))
        for (i = 0; i < COUNT(unary); i++)
                for (c = 0; c < value_count; c++) {
                        op(unary[i].name, 0xd9, unary[i].op, unary[i].mask, unary[i].ulps);
                        if (unary[i].op == 0xf0 && !(fabs(values[c]) <= 1.0))
                                continue; /* F2XM1 is for -1 to 1 */
                        st(values[c], 3.0, 4.0);
                        if (unary[i].roundings)
                                every_rounding();
                        else
                                capture(&t);
                }
        op("FXAM", 0xd9, 0xe5, CC, 0);
        capture(&t); /* of an empty register */
        for (i = 0; i < COUNT(binary); i++)
                for (c = 0; c < value_count; c++)
                        for (d = (c * 7 + i) % 3; d < value_count; d += 3) {
                                double a = values[c], b = values[d];

                                op(binary[i].name, 0xd9, binary[i].op, binary[i].mask, binary[i].ulps);
                                if (binary[i].op == 0xf9 && !(fabs(a) <= 0.29))
                                        continue; /* FYL2XP1 is for 1 - sqrt(2)/2 to that */
                                st(a, b, 4.0);
                                capture(&t);
                        }
        /* registers: ST(0) with ST(1), ST(1) with ST(0), and the forms that pop */
        for (i = 0; i < 8; i++)
                for (c = 0; c < value_count; c++)
                        for (d = (c * 5 + i) % 4; d < value_count; d += 4) {
                                int compare = i == 2 || i == 3, rc = (c + d) & 3;
                                char name[32];

                                snprintf(name, sizeof(name), "%s_ST0_ST1", arith[i]);
                                op(name, 0xd8, 0xc1 | i << 3, compare ? CC_COMPARE : 0, 0);
                                st(values[c], values[d], 4.0);
                                t.cw |= rc << 10;
                                capture(&t);
                                if (compare)
                                        continue;
                                /* the encodings of these swap FSUB and FSUBR, FDIV and FDIVR */
                                snprintf(name, sizeof(name), "%s_ST1_ST0", arith[i >= 4 ? i ^ 1 : i]);
                                op(name, 0xdc, 0xc1 | i << 3, 0, 0);
                                st(values[c], values[d], 4.0);
                                t.cw |= rc << 10;
                                capture(&t);
                                snprintf(name, sizeof(name), "%sP_ST1", arith[i >= 4 ? i ^ 1 : i]);
                                op(name, 0xde, 0xc1 | i << 3, 0, 0);
                                st(values[c], values[d], 4.0);
                                t.cw |= rc << 10;
                                capture(&t);
                        }
        for (i = 0; i < 4; i++)
                for (c = 0; c < value_count; c++)
                        for (d = (c + i) % 4; d < value_count; d += 4) {
                                static const char *const n[4] = {"FCOMPP", "FUCOM_ST1", "FUCOMP_ST1", "FUCOMPP"};
                                static const uint16_t o[4] = {0xded9, 0xdde1, 0xdde9, 0xdae9};

                                op(n[i], o[i] >> 8, o[i] & 0xff, CC_COMPARE, 0);
                                st(values[c], values[d], 4.0);
                                capture(&t);
                        }
        for (i = 0; i < COUNT(others); i++) {
                op(others[i].name, others[i].op >> 8, others[i].op & 0xff, others[i].mask, others[i].ulps);
                st(1.5, 0.0, -3.0);
                if (others[i].roundings)
                        every_rounding();
                else
                        capture(&t);
        }
        for (i = 0; i < COUNT(loads); i++) {
                int list = i == 2 ? COUNT(extended_loads) + value_count : i == 6 ? COUNT(bcds) : i < 2 ? value_count : COUNT(ints);

                for (c = 0; c < list; c++) {
                        mem_op(loads[i].name, loads[i].op, loads[i].reg, 0, loads[i].size);
                        st(1.5, -2.0, 4.0);
                        if (i == 0) {
                                float f = (float)values[c];

                                memcpy(t.mem, &f, 4);
                        } else if (i == 1)
                                memcpy(t.mem, &values[c], 8);
                        else if (i == 2 && c >= COUNT(extended_loads)) {
                                x87_reg_t r = extended(values[c - COUNT(extended_loads)]);

                                memcpy(t.mem, &r, 10);
                        } else if (i == 2)
                                get_hex(extended_loads[c], t.mem, 10);
                        else if (i == 6)
                                get_hex(bcds[c], t.mem, 10);
                        else
                                memcpy(t.mem, ints[c], loads[i].size);
                        capture(&t);
                }
        }
        for (i = 0; i < COUNT(stores); i++)
                for (c = 0; c < value_count; c++) {
                        mem_op(stores[i].name, stores[i].op, stores[i].reg, 0, stores[i].size);
                        st(values[c], 2.0, 4.0);
                        if (i == 2 || i == 3 || i == 4)
                                capture(&t);
                        else
                                every_rounding();
                }
        /* the operand in memory: a float, a double, a doubleword and a word */
        for (i = 0; i < 32; i++)
                for (c = 0; c < value_count; c++) {
                        static const struct {
                                const char *fmt;
                                int op, size;
                        } f[4] = {{"%s_m32", 0xd8, 4}, {"%s_m64", 0xdc, 8}, {"%s_i32", 0xda, 4}, {"%s_i16", 0xde, 2}};
                        const int k = i >> 3, r = i & 7;
                        char name[32];

                        snprintf(name, sizeof(name), f[k].fmt, arith[r]);
                        d = (c * 11 + i) % value_count;
                        mem_op(name, f[k].op, r, r == 2 || r == 3 ? CC_COMPARE : 0, f[k].size);
                        st(values[c], 2.0, 4.0);
                        t.cw |= ((c + i) & 3) << 10;
                        if (k == 0) {
                                float v = (float)values[d];

                                memcpy(t.mem, &v, 4);
                        } else if (k == 1)
                                memcpy(t.mem, &values[d], 8);
                        else
                                memcpy(t.mem, ints[d % COUNT(ints)], f[k].size);
                        capture(&t);
                }
        for (i = 0; i < COUNT(envs); i++)
                for (c = 0; c < 4; c++) {
                        mem_op(envs[i].name, envs[i].op, envs[i].reg, 0, envs[i].size);
                        st(c & 1 ? 0.0 : 1.5, c & 2 ? INFINITY : -3.25, 0x1p-1070);
                        t.cw = c & 1 ? 0xe7f : 0x272;
                        if (c == 3)
                                t.regs = 0;
                        capture(&t);
                }
        for (c = 0; c < 8; c++) {
                static const uint16_t cws[8] = {0x37f, 0x27f, 0xc7f, 0xf7f, 0x1372, 0x77b, 0x340, 0xb7f};

                mem_op("FLDCW", 0xd9, 5, 0, 2);
                t.mem[0] = cws[c];
                t.mem[1] = cws[c] >> 8;
                capture(&t);
        }
        for (c = 0; c < 6; c++) {
                static const struct {
                        uint16_t cw, sw, tw;
                } e[6] = {{0x37f, 0x0000, 0xffff}, {0x27f, 0x3800, 0x3fff}, {0xf7f, 0x6000, 0x000f},
                          {0x77f, 0x4700, 0x0000}, {0x27f, 0x2800, 0x02ff}, {0x37f, 0x1000, 0x5550}};

                for (i = 0; i < 2; i++) {
                        mem_op(i ? "FRSTOR" : "FLDENV", i ? 0xdd : 0xd9, 4, CC, i ? 108 : 28);
                        st(1.0, 2.0, 3.0);
                        t.mem[0] = e[c].cw;
                        t.mem[1] = e[c].cw >> 8;
                        t.mem[4] = e[c].sw;
                        t.mem[5] = e[c].sw >> 8;
                        t.mem[8] = e[c].tw;
                        t.mem[9] = e[c].tw >> 8;
                        for (d = 0; d < 8 && i; d++) {
                                x87_reg_t r = extended(values[(c * 9 + d * 2) % 24]);

                                memcpy(&t.mem[28 + d * 10], &r, 10);
                        }
                        capture(&t);
                }
        }
        /* loads and results with the stack full, and operands that are not there */
        for (c = 0; c < 8; c++) {
                static const uint16_t o[8] = {0xd9e8, 0xd9c1, 0xd9f2, 0xd9fb, 0xd8c1, 0xd9fa, 0xdec1, 0xddd9};
                static const char *const n[8] = {"FLD1", "FLD_ST1", "FPTAN", "FSINCOS", "FADD", "FSQRT", "FADDP", "FSTP_ST1"};
                char name[32];

                snprintf(name, sizeof(name), "%s_%s", n[c], c < 4 ? "overflow" : "underflow");
                op(name, o[c] >> 8, o[c] & 0xff, C1, 0);
                t.regs = c < 4 ? 8 : 0;
                for (i = 0; i < t.regs; i++)
                        t.st[i] = 1.0 + i;
                capture(&t);
        }
        fclose(out);
        printf("%d tests\n", written);
        return 0;
}
#endif

/* ---- Running it ---- */

/* What of a test's operand is compared: of the environment FNSTENV and FNSAVE
   store, the control, status and tag words, not the reserved upper half of
   their doublewords (the chip writes ones) nor the last instruction's pointers */
static int operand_byte(const x87_test_t *t, int c) {
        return (strcmp(t->name, "FNSTENV") && strcmp(t->name, "FNSAVE")) || (c < 12 && !(c & 2)) || c >= 28;
}

/* The arithmetic, FSQRT and the stores of a float always round to the nearest
   in MetaPC, whatever the control word's RC field says. That is one known
   difference, counted apart: the next number, or the other zero, in a test
   that rounds another way. */
static int always_nearest(const x87_test_t *t, uint64_t a, uint64_t b) {
        static const char *const names[] = {"FADD", "FSUB", "FMUL", "FDIV", "FSQRT", "FST_m32", "FSTP_m32"};
        int c;

        if (!(t->cw & 0xc00) || !((a + 1 == b) || (b + 1 == a) || (a ^ b) == 1ull << 63))
                return 0;
        for (c = 0; c < (int)(sizeof(names) / sizeof(names[0])); c++)
                if (!strncmp(t->name, names[c], strlen(names[c])))
                        return 1;
        return 0;
}

static int far_apart(double a, double b, int ulps) {
        int64_t x = bits_of(a), y = bits_of(b);

#if !defined(__x86_64__) && !defined(_M_X64) && !defined(__i386__)
        /* an invalid operation gives a NaN with its sign set on x86 hosts only */
        if (a != a && b != b && !((x ^ y) << 1))
                return 0;
#endif
        if (x == y)
                return 0;
        if (a != a || b != b || a == 0.0 || b == 0.0 || isinf(a) || isinf(b) || (x ^ y) < 0)
                return 1;
        return (x > y ? x - y : y - x) > ulps;
}

int test_x87(void (*exec)(int cycs), int dynarec, const char *file, int all) {
        buf_t b;
        char *line, *next;
        static struct {
                char name[32];
                int count;
        } seen[200];
        int names = 0;
        int total = 0, failed = 0, index = 0, shown = 0, nearest = 0, recompiled = 0;

        if (read_gz(file, &b)) {
                printf("cannot read %s\n", file);
                return 1;
        }
        b.p = realloc(b.p, b.len + 1);
        b.p[b.len] = 0;
        start(exec, dynarec);
        for (line = (char *)b.p; line && *line; line = next) {
                x87_test_t t;
                x87_result_t want, got;
                char *f[40], *p = line, why[400] = "";
                int n = 0, c, at, ok, rounding = 0;

                next = strchr(line, '\n');
                if (next)
                        *next++ = 0;
                if (*line == '#')
                        continue;
                while (n < 40 && *p) { /* not strtok(): the plugins' loader uses it */
                        f[n++] = p;
                        p = strchr(p, ' ');
                        if (!p)
                                break;
                        *p++ = 0;
                }
                memset(&t, 0, sizeof(t));
                memset(&want, 0, sizeof(want));
                snprintf(t.name, sizeof(t.name), "%s", f[0]);
                t.code_len = get_hex(f[1], t.code, sizeof(t.code));
                t.cw = strtoul(f[2], NULL, 16);
                t.sw_mask = strtoul(f[3], NULL, 16);
                t.ulps = atoi(f[4]);
                t.regs = atoi(f[5]);
                at = 6;
                for (c = 0; c < t.regs; c++)
                        t.st[c] = double_of(strtoull(f[at++], NULL, 16));
                t.mem_len = get_hex(f[at++], t.mem, OPERAND_MAX);
                if (strcmp(f[at++], ">")) {
                        printf("%s: a line that is not a test\n", f[0]);
                        return 1;
                }
                want.cw = strtoul(f[at++], NULL, 16);
                want.sw = strtoul(f[at++], NULL, 16);
                want.ax = strtoul(f[at++], NULL, 16);
                want.full = strtoul(f[at++], NULL, 16);
                for (c = 0; c < 8; c++)
                        if (want.full & (1 << c)) {
                                want.st[c].se = strtoul(f[at], NULL, 16);
                                want.st[c].man = strtoull(f[at++] + 5, NULL, 16);
                        }
                get_hex(f[at], want.mem, OPERAND_MAX);

                for (c = 0; c < names && strcmp(seen[c].name, t.name); c++)
                        ;
                if (c == names && names < (int)(sizeof(seen) / sizeof(seen[0])))
                        memcpy(seen[names++].name, t.name, sizeof(t.name));
                index = seen[c].count++; /* the nth of its name */
                place(&t);
                run(&t, &got);
#define BAD(...) snprintf(why + strlen(why), sizeof(why) - strlen(why), __VA_ARGS__)
                if (cpu_state.pc != CODE + (uint32_t)t.code_len)
                        BAD(" EIP %x;", cpu_state.pc);
                if (got.cw != want.cw)
                        BAD(" control word %04x, the chip's %04x;", got.cw, want.cw);
                if ((got.sw ^ want.sw) & (t.sw_mask | 0x3800))
                        BAD(" status word %04x, the chip's %04x (compared %04x);", got.sw, want.sw, t.sw_mask | 0x3800);
                if (!strcmp(t.name, "FNSTSW_AX") && got.ax != want.ax)
                        BAD(" AX %04x, the chip's %04x;", got.ax, want.ax);
                if (got.full != want.full)
                        BAD(" registers in use %02x, the chip's %02x;", got.full, want.full);
                for (c = 0; c < 8; c++) {
                        double g = rounded(&got.st[c]), w = rounded(&want.st[c]);

                        if (!(got.full & want.full & (1 << c)) || !far_apart(g, w, t.ulps))
                                continue;
                        if (always_nearest(&t, bits_of(g), bits_of(w)))
                                rounding = 1;
                        else
                                BAD(" ST(%d) %016llx (%.17g), the chip's %016llx (%.17g);", c, (unsigned long long)bits_of(g), g,
                                    (unsigned long long)bits_of(w), w);
                }
                if (t.mem_len == 4) {
                        uint32_t g, w;

                        memcpy(&g, got.mem, 4);
                        memcpy(&w, want.mem, 4);
                        if (g != w && always_nearest(&t, g, w)) {
                                rounding = 1;
                                memcpy(got.mem, want.mem, 4);
                        }
                }
                for (c = 0; c < t.mem_len; c++)
                        if (got.mem[c] != want.mem[c] && operand_byte(&t, c)) {
                                BAD(" memory %s,", put_hex(got.mem, t.mem_len > 20 ? 28 : t.mem_len));
                                BAD(" the chip's %s;", put_hex(want.mem, t.mem_len > 20 ? 28 : t.mem_len));
                                break;
                        }
                total++;
                ok = !why[0];
                nearest += ok && rounding;
                recompiled += ran_recompiled;
                if (known_result(t.name, index, ok))
                        continue;
                failed++;
                if (known_list_failures || (!all && shown++ >= 40))
                        continue;
                printf("%s %d (control word %03x", t.name, index, t.cw);
                for (c = 0; c < t.regs && c < 3; c++)
                        printf(", ST(%d) %.17g", c, t.st[c]);
                if (t.mem_len)
                        printf(", operand %s", put_hex(t.mem, t.mem_len > 20 ? 20 : t.mem_len));
                printf("):%s\n", ok ? " passes, and is in the list of known failures" : why);
        }
        free(b.p);
        printf("%d of %d tests as expected on %s, %llu of them known failures, %d rounded to the nearest whatever the control "
               "word says\n",
               total - failed, total, cpu_s->name, (unsigned long long)known_failed, nearest);
        if (dynarec)
                printf("%d ran recompiled\n", recompiled);
        return failed || !total;
}
