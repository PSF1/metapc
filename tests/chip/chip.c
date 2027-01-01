/*
  The program of the floppy of tests/chip: runs the tests of cases.h and
  x87_cases.h on the PC it boots on and writes what its CPU did to the floppy.
  No DOS and no C library; chip.S has the start and the way to the BIOS.

  Each group of tests is marked in the status track when it starts and when it
  ends. If the PC hangs in one, the next boot leaves it out and goes on with
  the rest.

  Copyright (C) 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdint.h>

#define OPERAND 0x61000
#define C0 0x100
#define C1 0x200
#define C2 0x400
#define C3 0x4000
#define snprintf(...) ((void)0) /* the names stay out */
void *memset(void *p, int v, unsigned n);
void *memcpy(void *to, const void *from, unsigned n);
#include "../cpu386/x87_cases.h"
#include "cases.h"

#define TRACK ((uint8_t *)0x8000)

int bios_track(int write, int track);
void run_case(void);
unsigned time_case(unsigned loops);
extern uint8_t case_end[], timed_end[], vectors[];
extern uint64_t idt[32], mm_in[2], mm_out[2];
extern uint32_t in_regs[8], out_regs[8], in_flags, in_fpu, out_flags, out_vec, out_error, out_eip, use_tsc, tsc_ticks;
extern uint8_t fpu_in[108], fpu_out[108];

void *memset(void *p, int v, unsigned n) {
        void *d = p;

        __asm__ volatile("rep stosb" : "+D"(d), "+c"(n) : "a"(v) : "memory");
        return p;
}
void *memcpy(void *to, const void *from, unsigned n) {
        void *d = to;

        __asm__ volatile("rep movsb" : "+D"(d), "+S"(from), "+c"(n) : : "memory");
        return to;
}

/* ---- The screen ---- */

static int row, col;
static uint16_t *screen(void) { return (uint16_t *)((*(volatile uint16_t *)0x410 & 0x30) == 0x30 ? 0xb0000 : 0xb8000); }
static void put(const char *s) {
        for (; *s; s++) {
                int c;

                if (*s != '\n')
                        screen()[row * 80 + col++] = 0x0700 | (uint8_t)*s;
                if (*s == '\n' || col == 80) {
                        col = 0;
                        row++;
                }
                if (row == 25) {
                        for (c = 0; c < 24 * 80; c++)
                                screen()[c] = screen()[c + 80];
                        for (; c < 25 * 80; c++)
                                screen()[c] = 0x0720;
                        row = 24;
                }
        }
}
static void put_hex(uint32_t v, int digits) {
        char s[9];
        int c;

        for (c = 0; c < digits; c++)
                s[c] = "0123456789ABCDEF"[v >> (4 * (digits - 1 - c)) & 15];
        s[c] = 0;
        put(s);
}
static void put_number(uint32_t v) {
        char s[11];
        int c = 10;

        s[c] = 0;
        do
                s[--c] = '0' + v % 10;
        while (v /= 10);
        put(&s[c]);
}
static void stop(const char *why) {
        put("\n");
        put(why);
        put("\nSTOPPED\n");
        for (;;)
                ;
}

/* ---- The floppy ---- */

static chip_status_t status;
static uint32_t at, total; /* in the track, and of the group */

static void write_track(int track) {
        int e = bios_track(1, track);

        if (e) {
                put("\nBIOS error ");
                put_hex(e & 0x7f, 2);
                stop("The floppy cannot be written. Is it write protected?");
        }
}
static void write_status(void) {
        memset(TRACK, 0, CHIP_TRACK_BYTES);
        memcpy(TRACK, &status, sizeof(status));
        write_track(CHIP_STATUS_TRACK);
}
static void next_track(void) {
        if (status.next_track >= CHIP_TRACKS)
                stop("The floppy is full.");
        write_track(status.next_track++);
        memset(TRACK, 0, CHIP_TRACK_BYTES);
        at = 0;
        put(".");
}
static void emit8(uint32_t v) {
        TRACK[at++] = v;
        total++;
        if (at == CHIP_TRACK_BYTES)
                next_track();
}
static void emit16(uint32_t v) {
        emit8(v);
        emit8(v >> 8);
}
static void emit32(uint32_t v) {
        emit16(v);
        emit16(v >> 16);
}
static void emit(const void *p, int n) {
        const uint8_t *b = p;

        while (n--)
                emit8(*b++);
}

/* ---- The tests ---- */

static uint32_t cases, cpuid_edx, amd_edx;
static int show_cases;

static void place(const uint8_t *code, int len) {
        uint8_t *p = (uint8_t *)CHIP_CODE;

        memcpy(p, code, len);
        p[len] = 0xe9; /* jmp case_end */
        *(uint32_t *)&p[len + 1] = (uint32_t)case_end - (uint32_t)&p[len + 5];
}

static void give(const chip_case_t *t) {
        uint8_t *mem = (uint8_t *)CHIP_MEM;
        uint32_t what = 0;
        uint64_t changed = 0;
        int c;

        place(t->code, t->len);
        memcpy(mem, t->mem, CHIP_MEM_SIZE);
        memcpy(in_regs, t->regs, 32);
        in_flags = t->flags;
        in_fpu = t->mmx == 1 || (t->mmx && (cpuid_edx & 0x800000)) ? 2 : 0;
        memcpy(mm_in, t->mm, 16);
        if (show_cases) { /* the last one on the screen is the one that hangs */
                col = 0;
                for (c = 0; c < t->len; c++)
                        put_hex(t->code[c], 2);
                col = 0;
        }
        run_case();
        cases++;
        for (c = 0; c < 8; c++)
                if (out_regs[c] != t->regs[c])
                        what |= 1 << c;
        for (c = 0; c < CHIP_MEM_SIZE; c++)
                if (mem[c] != t->mem[c])
                        changed |= 1ull << c;
        if (out_flags != t->flags)
                what |= R_FLAGS;
        if (changed)
                what |= R_MEM;
        if (out_vec != 0xff)
                what |= R_VECTOR;
        if (in_fpu && mm_out[0] != t->mm[0])
                what |= R_MM;
        emit16(what);
        for (c = 0; c < 8; c++)
                if (what & (1 << c))
                        emit32(out_regs[c]);
        if (what & R_FLAGS)
                emit32(out_flags);
        if (what & R_MEM) {
                emit(&changed, 8);
                for (c = 0; c < CHIP_MEM_SIZE; c++)
                        if (changed >> c & 1)
                                emit8(mem[c]);
        }
        if (what & R_VECTOR) {
                emit8(out_vec);
                emit16(out_error);
                emit8(out_eip - CHIP_CODE);
        }
        if (what & R_MM)
                emit(mm_out, 8);
}

/* One more word of a result for the x87: see test_chip.c, which reads it */
static void give_x87(const x87_test_t *t) {
        uint8_t code[8], how[8];
        x87_reg_t in[8];
        uint8_t *mem = (uint8_t *)OPERAND;
        int c, k, n, full = 0, what = 0, top = (8 - t->regs) & 7;
        uint16_t tags = 0xffff, sw, tw;

        memcpy(code, t->code, 8);
        place(code, t->code_len);
        memset(mem - 4, 0xcc, OPERAND_MAX + 8);
        memcpy(mem, t->mem, t->mem_len);
        memset(in, 0, sizeof(in));
        memset(fpu_in, 0, 108);
        for (c = 0; c < t->regs; c++) {
                in[c] = extended(t->st[c]);
                memcpy(&fpu_in[28 + 10 * c], &in[c], 10);
                tags &= ~(3 << (2 * ((top + c) & 7)));
        }
        *(uint16_t *)&fpu_in[0] = t->cw;
        *(uint16_t *)&fpu_in[4] = CC | top << 11;
        *(uint16_t *)&fpu_in[8] = tags;
        for (c = 0; c < 8; c++)
                in_regs[c] = 0x55550000;
        in_regs[4] = CHIP_STACK;
        in_flags = 2;
        in_fpu = 1;
        run_case();
        in_fpu = 0;
        cases++;
        sw = *(uint16_t *)&fpu_out[4];
        tw = *(uint16_t *)&fpu_out[8];
        for (c = 0; c < 8; c++)
                if ((tw >> (2 * (((sw >> 11) + c) & 7)) & 3) != 3)
                        full |= 1 << c;
        if (*(uint16_t *)&fpu_out[0] != t->cw)
                what |= 1;
        if (out_regs[0] & 0xffff)
                what |= 2;
        for (c = 0; c < t->mem_len; c++)
                if (mem[c] != t->mem[c])
                        what |= 4;
        if (out_vec != 0xff)
                what |= 8;
        emit8(what);
        emit16(sw);
        emit8(full);
        if (what & 1)
                emit(&fpu_out[0], 2);
        if (what & 2)
                emit(out_regs, 2);
        if (what & 4)
                emit(mem, t->mem_len);
        if (what & 8)
                emit8(out_vec);
        for (c = n = 0; c < 8; c++) { /* which of the registers it started with each one is, or 15: a new one */
                if (!(full & (1 << c)))
                        continue;
                for (k = 0; k < t->regs; k++) {
                        const uint8_t *a = &fpu_out[28 + 10 * c], *b = &fpu_in[28 + 10 * k];
                        int i;

                        for (i = 0; i < 10 && a[i] == b[i]; i++)
                                ;
                        if (i == 10)
                                break;
                }
                how[n++] = k < t->regs ? k : 15;
        }
        for (c = 0; c < n; c += 2)
                emit8(how[c] | (c + 1 < n ? how[c + 1] : 0) << 4);
        for (c = n = 0; c < 8; c++)
                if ((full & (1 << c)) && how[n++] == 15)
                        emit(&fpu_out[28 + 10 * c], 10);
}

/* ---- What the CPU is ---- */

static int has_cpuid, has_fpu;

static void cpuid(uint32_t leaf, uint32_t *r) {
        __asm__ volatile("cpuid" : "=a"(r[0]), "=b"(r[1]), "=c"(r[2]), "=d"(r[3]) : "a"(leaf), "c"(0));
}
static void find_cpu(void) {
        uint32_t a, b, r[4];
        uint16_t sw = 0x5a5a;

        __asm__ volatile("movl %%cr0, %0" : "=r"(a));
        a = (a & ~0x4000e) | 0x20; /* no AM, MP, EM or TS; NE */
        __asm__ volatile("movl %0, %%cr0" : : "r"(a));
        __asm__ volatile("fninit\n fnstsw %0" : "+m"(sw));
        has_fpu = sw == 0;
        __asm__ volatile("pushfl\n popl %0\n movl %0, %1\n xorl $0x200000, %0\n pushl %0\n popfl\n pushfl\n popl %0\n"
                         "pushl %1\n popfl"
                         : "=&r"(a), "=&r"(b));
        has_cpuid = ((a ^ b) & 0x200000) != 0;
        if (!has_cpuid)
                return;
        cpuid(0, r);
        if (r[0] >= 1) {
                cpuid(1, r);
                cpuid_edx = r[3];
        }
        cpuid(0x80000000, r);
        if (r[0] > 0x80000000 && r[0] < 0x80000100) {
                cpuid(0x80000001, r);
                amd_edx = r[3];
        }
}

/* Lines of four doublewords after a mark and a number: 1 CR0 and what there is, 2 a CPUID leaf, 3 an MSR
   (read: its two halves, or the exception) */
static void line(uint32_t kind, uint32_t n, uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
        emit32(kind);
        emit32(n);
        emit32(a);
        emit32(b);
        emit32(c);
        emit32(d);
        cases++;
}
static void info(void) {
        static const uint32_t msrs[] = {0x00, 0x01, 0x0e, 0x10, 0xc0000080, 0xc0000081, 0xc0000082, 0xc0000083, 0xc0000084,
                                        0xc0000085, 0xc0000086, 0xc0000087, 0xc0000088, 0xc0000089};
        static const uint8_t rdmsr[2] = {0x0f, 0x32};
        uint32_t r[4], cr0, n, top, base;
        int c;

        __asm__ volatile("movl %%cr0, %0" : "=r"(cr0));
        line(1, 0, cr0, has_fpu, has_cpuid, *(volatile uint16_t *)0x413);
        if (!has_cpuid)
                return;
        for (base = 0;; base = 0x80000000) {
                cpuid(base, r);
                top = r[0];
                if (top - base > 32)
                        top = base;
                for (n = base; n <= top; n++) {
                        cpuid(n, r);
                        line(2, n, r[0], r[1], r[2], r[3]);
                }
                if (base)
                        break;
        }
        if (!(cpuid_edx & 0x20))
                return;
        for (c = 0; c < (int)(sizeof(msrs) / sizeof(msrs[0])); c++) {
                place(rdmsr, 2);
                memset(in_regs, 0, 32);
                in_regs[1] = msrs[c];
                in_regs[4] = CHIP_STACK;
                in_flags = 2;
                in_fpu = 0;
                run_case();
                line(3, msrs[c], out_regs[0], out_regs[2], out_vec, 0);
        }
}

/* ---- Time ---- */

static void times(void) {
        int c, i;

        use_tsc = (cpuid_edx & 0x10) != 0;
        for (c = 0; c < CHIP_TIMED; c++) {
                const chip_timed_t *t = &chip_timed[c];
                uint8_t *p = (uint8_t *)CHIP_CODE;
                uint32_t loops, ticks = 0, tsc = 0, best;

                if ((t->fpu == 1 && !has_fpu) || (t->fpu == 2 && !(cpuid_edx & 0x800000)) ||
                    (t->fpu == 3 && !(amd_edx & 0x80000000)))
                        continue;
                for (i = 0; i < CHIP_UNROLL; i++) {
                        memcpy(p, t->code, t->len);
                        p += t->len;
                }
                *p++ = 0x49; /* dec ecx */
                *p++ = 0x0f; /* jnz */
                *p++ = 0x85;
                *(uint32_t *)p = CHIP_CODE - (uint32_t)(p + 4);
                p += 4;
                *p++ = 0xe9;
                *(uint32_t *)p = (uint32_t)timed_end - (uint32_t)(p + 4);
                memset((void *)CHIP_MEM, 0, CHIP_MEM_SIZE);
                *(uint32_t *)CHIP_MEM = 1;
                *(uint32_t *)(CHIP_MEM + 8) = CHIP_MEM;
                in_regs[0] = 0x12345;
                in_regs[2] = 0x1000;
                in_regs[3] = 3;
                in_regs[5] = 0x1234567;
                in_regs[6] = CHIP_MEM;
                in_regs[7] = 4;
                for (loops = 16;; loops *= 2) {
                        if (t->fpu == 1)
                                __asm__ volatile("fninit\n fld1\n fld1");
                        ticks = time_case(loops);
                        if (ticks >= 12000)
                                break;
                }
                best = ticks;
                tsc = tsc_ticks;
                for (i = 0; i < 4; i++) { /* the shortest of five */
                        if (t->fpu == 1)
                                __asm__ volatile("fninit\n fld1\n fld1");
                        ticks = time_case(loops);
                        if (ticks < best) {
                                best = ticks;
                                tsc = tsc_ticks;
                        }
                }
                if (t->fpu)
                        __asm__ volatile("fninit");
                emit32(c);
                emit32(loops);
                emit32(best);
                emit32(use_tsc ? tsc : 0);
                cases++;
        }
}

static void group(int g, const char *name, int there, void (*tests)(void)) {
        put(name);
        if (!there || status.group[g].state == NOT_THERE) {
                status.group[g].state = NOT_THERE;
                put(": not in this CPU\n");
                return;
        }
        if (status.group[g].state == DONE) {
                put(": done before\n");
                return;
        }
        if (status.group[g].state == STARTED || status.group[g].state == HUNG) {
                status.group[g].state = HUNG;
                put(": it did not end the last time, left out\n");
                return;
        }
        status.group[g].state = STARTED;
        status.group[g].track = status.next_track;
        write_status();
        memset(TRACK, 0, CHIP_TRACK_BYTES);
        at = total = cases = 0;
        put(" ");
        tests();
        if (at)
                next_track();
        status.group[g].state = DONE;
        status.group[g].bytes = total;
        status.group[g].cases = cases;
        write_status();
        put(" ");
        put_number(cases);
        put(" tests\n");
}
static void int_tests(void) { chip_int_cases(give); }
static void mmx_tests(void) { chip_mmx_cases(give); }
static void x87_tests(void) { x87_cases(give_x87); }
static void opcode_tests(void) {
        show_cases = 1;
        put("\n");
        chip_opcode_cases(give);
        show_cases = 0;
        col = 0;
        put("                                \n");
}

void chip_main(void) {
        int c, e;

        for (c = 0; c < 32; c++) {
                uint32_t v = (uint32_t)vectors + 16 * c;

                idt[c] = (v & 0xffff) | 0x80000 | (uint64_t)((v & 0xffff0000) | 0x8e00) << 32;
        }
        put("MetaPC chip test: what this CPU does, written to this floppy\n\n");
        e = bios_track(0, CHIP_STATUS_TRACK);
        if (e)
                stop("The floppy cannot be read.");
        memcpy(&status, TRACK, sizeof(status));
        if (status.magic != CHIP_MAGIC || status.version != CASES_VERSION) {
                memset(&status, 0, sizeof(status));
                status.magic = CHIP_MAGIC;
                status.version = CASES_VERSION;
                status.next_track = CHIP_FIRST_TRACK;
        }
        write_status();
        find_cpu();
        group(GROUP_INFO, "CPU", 1, info);
        group(GROUP_INT, "Integer", 1, int_tests);
        group(GROUP_MMX, "MMX and 3DNow!", (cpuid_edx & 0x800000) != 0, mmx_tests);
        group(GROUP_X87, "x87", has_fpu, x87_tests);
        group(GROUP_TIME, "Time", 1, times);
        group(GROUP_OPCODES, "Opcodes", 1, opcode_tests);
        write_status();
        put("\nALL DONE. Turn the PC off and keep the floppy, or its image.\n");
}
