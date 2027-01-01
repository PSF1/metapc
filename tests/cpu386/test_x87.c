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
#include "x87_cases.h"

#define CODE 0x10000

typedef struct {
        x87_reg_t st[8]; /* in the order of the stack */
        uint8_t full;    /* a bit for each of st that is not empty */
        uint16_t cw, sw, ax;
        uint8_t mem[OPERAND_MAX];
} x87_result_t;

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

#ifdef TEST_WITH_HARDWARE
/* ---- Making it ---- */

static FILE *out;
static int written;

static void write_case(const x87_test_t *t) {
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

int test_x87_capture(void (*exec)(int cycs), const char *file) {
        out = fopen(file, "wb");
        if (!out) {
                fprintf(stderr, "cannot write %s\n", file);
                return 1;
        }
        start(exec, 0);
        x87_cases(write_case);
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
