/*
  Every instruction the dynarec recompiles (the recomp_opcodes tables,
  src/codegen/codegen_ops.c), run in a recompiled block and compared with
  the C interpreter (exec386()): registers, flags, segment registers, FPU
  and MMX state, memory, and the exception it raises, with its frame.

  A case is a few instructions and a mode to run them in. It runs PASSES
  times on each core, from a state (registers, flags, FPU, memory) that is
  the same for both and another one in each pass. The dynarec interprets a
  block the first time and compiles it the second, so the passes after
  those run the recompiled code, with operands it was not compiled with:

    0-4   a new block, compiled in pass 1; 4 has another FPU stack top, so
          an x87 block is compiled again for any stack top
    5-7   the memory operand out of the segment or on a page that is not
          present or read-only, a data segment register with a null
          selector, CR0.TS set
    8-10  after a write to the page of the code: compiled again, with
          written code tracked by the byte (CODEBLOCK_BYTE_MASK)
    11-13 after another one: compiled again with its immediates read from
          memory (CODEBLOCK_NO_IMMEDIATES); 13 changes the immediate

  The test sets the CPU's state itself and runs a block (an instruction in
  the interpreter) at a time, until the CPU gets to the end of the case or
  to an exception handler (each one a JMP to itself).

  At the end, every entry of the tables must have had a case, and nearly
  every case must have run recompiled: an instruction added to the
  recompiler without one here fails the test. Every 0F opcode and every x87
  one with a register runs too, also those the CPU does not have.

  Left out, as the two do not agree on purpose or it is undefined:
  - the segment limit for the loads of MOV, and MOV m8,imm8 and the F6
    group: the interpreter checks it, the recompiler does not, for speed
    (F_NOLIMIT). For most other instructions neither does.
  - FCOMPP of -0 with +0, which the interpreter makes "less"
  - 3DNow! with NaNs; AF after TEST and a few others (F_NOAF)

  "check ops" runs it all, "check ops:N" only case N, with what it does.

  Copyright (C) 2026, 2027 Pedro A. Pelaez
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
#include "x86_ops.h"
#include "x87.h"
#include "mem.h"
#include "timer.h"
#include "codegen.h"
#include "codegen_ops.h"

#include "test_386.h"
#include "test_hardware.h"

void exec386(int cycs);
int loadseg(uint16_t seg, x86seg *s);
void loadcs(uint16_t seg);
extern int cpu_use_dynarec;

#define PASSES 14

/* ---- Memory ---- */
#define GDT 0x2000
#define IDT 0x3000
#define TSS 0x4000
#define HANDLERS 0x5000 /* 16 bytes a vector, also as 0500:0000 */
#define CODE 0x10000    /* the cases' code, up to CODE_END; 1000:0000 */
#define CODE_END 0x1f000
#define RM_DATA 0x20000 /* 2000:0000 */
#define SS16 0x90000    /* the stack segment of the modes with a 16-bit stack */
#define STACK 0xe000    /* the top of the stack in it: 0x9e000 */
#define STACK0 0x9c000  /* the CPL 0 stack of the CPL 3 mode */
#define DATA 0x100000
#define PAGE_DIR 0x200000
#define PAGE_TABLES 0x201000
/* Where a jump with a 16-bit offset goes in a flat code segment, whose first
   64 KB hold no cases: to a JMP to itself, that of a vector nothing raises */
#define SAFE_TARGET (HANDLERS + 0xe0 * 16)

/* ---- Modes ---- */
enum {
        PM32,     /* 32-bit protected mode, flat, CPL 0 */
        PM32_SEG, /* the same, with segments of 8 KB and a 16-bit stack */
        PM32_PG,  /* the same, flat, CPL 3 with paging */
        REAL,
        PM16, /* 16-bit code, with a 32-bit stack */
        V86,  /* as real mode, with the IOPL of each pass */
        MODES
};
static int real_segs(int mode) { return mode == REAL || mode == V86; }
static const char *const mode_names[MODES] = {"32-bit", "32-bit, small segments", "32-bit, CPL 3, paging", "real mode",
                                              "16-bit, 32-bit stack", "virtual 8086 mode"};

/* What a case may write to in each mode, compared after each pass */
static const struct {
        uint32_t start, size;
        int modes;
} windows[] = {{RM_DATA, 0x4000, 1 << REAL | 1 << V86},
               {RM_DATA + 0xf000, 0x4000, 1 << REAL | 1 << V86},
               {SS16, 0x3000, 1 << REAL | 1 << V86 | 1 << PM32_SEG | 1 << PM16},
               {SS16 + 0xff00, 0x100, 1 << REAL | 1 << V86 | 1 << PM32_SEG | 1 << PM16},
               {STACK0 - 0x100, 0x200, 1 << PM32_PG | 1 << V86},
               {SS16 + STACK - 0x400, 0x800, 0xff},
               {DATA, 0x5000, 0xff & ~(1 << REAL | 1 << V86)},
               {DATA + STACK - 0x400, 0x800, 1 << PM32_SEG | 1 << PM16}};
#define WINDOWS ((int)(sizeof(windows) / sizeof(windows[0])))
#define WINDOW_BYTES 0x11400

/* Where the memory of a pass comes from: random bytes, and floats, doubles
   and integers with a small exponent, and floats only */
#define POOL_BYTES (WINDOW_BYTES + 0x8000)
static uint32_t pools[3][POOL_BYTES / 4];
static const uint8_t *mem_start;
static uint8_t mem_ref[WINDOW_BYTES];

#define CS32 0x08
#define DS32 0x10
#define CS32_3 0x1b
#define DS32_3 0x23
#define CS16 0x28
#define DSMALL 0x30 /* DATA, 8 KB */
#define DDOWN 0x38  /* DATA, expand-down: from 4 KB on */
#define DRO 0x40    /* DATA, 8 KB, read-only */
#define SSMALL 0x48 /* SS16, 64 KB, 16-bit */
#define SBIG 0x50   /* SS16, 64 KB, 32-bit */
#define TR 0x58
#define SMALL_LIMIT 0x1fff

typedef struct {
        cpu_state_t cpu;
        /* named apart from the CPU's variables, which are macros (cpu_ctx.h) */
        uint32_t s_cr2, s_cr3;
        uint16_t status;
        uint32_t s_use32;
        int s_stack32, s_oldcpl;
} machine_t;

static machine_t mode_state[MODES];

static uint32_t rng;
static uint32_t rnd(void) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}
static uint32_t rnd_below(uint32_t n) { return (rnd() >> 4) % n; }

static void put16(uint32_t a, uint32_t v) {
        ram[a] = v;
        ram[a + 1] = v >> 8;
}
static void put32(uint32_t a, uint32_t v) {
        put16(a, v);
        put16(a + 2, v >> 16);
}

static void desc(int sel, uint32_t base, uint32_t limit, int access, int flags) {
        uint32_t d = GDT + (sel & ~7);

        put16(d, limit);
        put16(d + 2, base);
        ram[d + 4] = base >> 16;
        ram[d + 5] = access;
        ram[d + 6] = (flags << 4) | ((limit >> 16) & 15);
        ram[d + 7] = base >> 24;
}

static void save_machine(machine_t *m) {
        m->cpu = cpu_state;
        m->s_cr2 = cr2;
        m->s_cr3 = cr3;
        m->status = cpu_cur_status;
        m->s_use32 = use32;
        m->s_stack32 = stack32;
        m->s_oldcpl = oldcpl;
}
static void load_machine(const machine_t *m) {
        cpu_state = m->cpu;
        cr2 = m->s_cr2;
        cr3 = m->s_cr3;
        cpu_cur_status = m->status;
        use32 = m->s_use32;
        stack32 = m->s_stack32;
        oldcpl = m->s_oldcpl;
}

static void bad_setup(int mode) {
        fprintf(stderr, "cannot set up the mode '%s'\n", mode_names[mode]);
        exit(2);
}

/* The tables in memory, and the CPU's state in each mode */
static void set_up(void) {
        static const uint16_t rm_segs[4] = {0x2000, 0x2100, 0x2200, 0x2080}; /* DS ES FS GS */
        int c, mode;

        test_boot(0);
        for (c = 0; c < 256; c++) {
                uint32_t g = IDT + c * 8;

                put16(HANDLERS + c * 16, 0xfeeb); /* jmp . */
                put16(g, HANDLERS + c * 16);
                put16(g + 2, CS32);
                put16(g + 4, 0xee00); /* DPL 3, 32-bit interrupt gate */
                put16(g + 6, 0);
                put16(c * 4, c * 16);
                put16(c * 4 + 2, HANDLERS >> 4);
        }
        desc(CS32, 0, 0xfffff, 0x9b, 0xc);
        desc(DS32, 0, 0xfffff, 0x93, 0xc);
        desc(CS32_3, 0, 0xfffff, 0xfb, 0xc);
        desc(DS32_3, 0, 0xfffff, 0xf3, 0xc);
        desc(CS16, CODE, 0xffff, 0x9b, 0);
        desc(DSMALL, DATA, SMALL_LIMIT, 0x93, 4);
        desc(DDOWN, DATA, 0xfff, 0x97, 4);
        desc(DRO, DATA, SMALL_LIMIT, 0x91, 4);
        desc(SSMALL, SS16, 0xffff, 0x93, 0);
        desc(SBIG, SS16, 0xffff, 0x93, 4);
        desc(TR, TSS, 0x67, 0x8b, 0);
        put32(TSS + 4, STACK0);
        put32(TSS + 8, DS32);
        /* 8 MB onto themselves; in the data, the third page is not present,
           the fourth read-only */
        for (c = 0; c < 2; c++)
                put32(PAGE_DIR + c * 4, (PAGE_TABLES + c * 0x1000) | 7);
        for (c = 0; c < 2048; c++)
                put32(PAGE_TABLES + c * 4, (c << 12) | 7);
        put32(PAGE_TABLES + ((DATA >> 12) + 2) * 4, 0);
        put32(PAGE_TABLES + ((DATA >> 12) + 3) * 4, (DATA + 0x3000) | 5);

        for (mode = 0; mode < MODES; mode++) {
                int pm = mode != REAL;

                resetx86();
                cr0 &= ~0x60000000; /* CD, NW: with the cache off the dynarec interprets */
                gdt.base = GDT;
                gdt.limit = 0xff;
                idt.base = pm ? IDT : 0;
                idt.limit = 0x7ff;
                tr.seg = TR;
                tr.base = TSS;
                tr.limit = 0x67;
                tr.access = 0x8b;
                cpu_state.flags = 2;
                cpu_state.eflags = 0;
                cpu_state.npxc = 0x37f;
                cpu_state.npxs = 0;
                cpu_cur_status &= ~CPU_STATUS_PMODE;
                if (pm) {
                        cr0 |= 1;
                        cpu_cur_status |= CPU_STATUS_PMODE;
                }
                if (mode == V86) {
                        cpu_state.eflags = VM_FLAG;
                        cpu_cur_status |= CPU_STATUS_V86;
                }
                if (mode == PM32_PG) {
                        cr3 = PAGE_DIR;
                        cr0 |= 0x80010000; /* PG, WP */
                }
                flushmmucache();
                cpu_state.seg_cs.access = mode == PM32_PG || mode == V86 ? 0xfb : 0x9b;
                loadcs(mode == PM16 ? CS16 : mode == PM32_PG ? CS32_3 : pm && mode != V86 ? CS32 : CODE >> 4);
                if (!real_segs(mode)) {
                        static const uint16_t small[4] = {DSMALL, DSMALL, DDOWN, DRO};
                        int flat = mode == PM32_PG ? DS32_3 : DS32, seg = mode == PM32_SEG || mode == PM16;

                        loadseg(mode == PM32_SEG ? SSMALL : mode == PM16 ? SBIG : flat, &cpu_state.seg_ss);
                        loadseg(seg ? small[0] : flat, &cpu_state.seg_ds);
                        loadseg(seg ? small[1] : flat, &cpu_state.seg_es);
                        loadseg(seg ? small[2] : flat, &cpu_state.seg_fs);
                        loadseg(seg ? small[3] : flat, &cpu_state.seg_gs);
                } else {
                        loadseg(SS16 >> 4, &cpu_state.seg_ss);
                        loadseg(rm_segs[0], &cpu_state.seg_ds);
                        loadseg(rm_segs[1], &cpu_state.seg_es);
                        loadseg(rm_segs[2], &cpu_state.seg_fs);
                        loadseg(rm_segs[3], &cpu_state.seg_gs);
                }
                if (cpu_state.abrt)
                        bad_setup(mode);
                save_machine(&mode_state[mode]);
        }
}

/* The GDTR, IDTR and TR are not in cpu_state_t */
static void set_tables(int mode) { idt.base = mode == REAL ? 0 : IDT; }

/* ---- A case ---- */

#define F_FPU 1    /* x87: another TOP in passes 4 and on, CR0.TS in 7 */
#define F_MMX 2    /* MMX or 3DNow!: CR0.TS in 7 */
#define F_IMM 4    /* the case's last byte is of an immediate that may change */
#define F_CROSS 8  /* the last bytes of the case on another page */
#define F_LOOP 16  /* CX counts a loop: 1 to 12 */
#define F_NOBLOCK 32 /* may not run recompiled */
#define F_NOAF 64  /* AF is undefined */
#define F_NOLIMIT 128 /* no offsets beyond the segment's limit: only the interpreter
                         checks it for this instruction, as neither does for most */
#define F_BIGSS 256 /* with a 32-bit stack, which real mode keeps from protected mode */

static struct {
        int mode;
        uint8_t code[128];
        int len;
        int flags;
        int ptrs; /* registers that point into the data, a bit each */
        int idxs; /* index registers: small numbers */
        int cross;
        char name[64];
        /* where the case goes on: a displacement or an offset at code[fix],
           fix_size bytes (relative or not), a far one's selector after it */
        int fix, fix_size, fix_rel, fix_far;
        /* what the memory at poke, or the register poke_reg - 1, holds when it
           starts: a target of poke_size bytes, a selector (SEL_*), or both */
        uint32_t poke;
        int poke_reg, poke_size, poke_target, poke_sel;
} t;

static int code32(void) { return t.mode <= PM32_PG; }
static int flat_data(void) { return t.mode == PM32 || t.mode == PM32_PG; }

static int only_case, case_nr, failures, not_recompiled, body_ran_recompiled;
static void (*core_exec)(int cycs);
static int on_hardware; /* the core under test is the host's CPU (test_hardware.c) */
static int core_dynarec; /* cpu_use_dynarec of the core under test */
static uint32_t code_at;
static const char *op_name = "";

/* The selectors a case loads */
enum { SEL_NONE, SEL_DATA, SEL_STACK, SEL_CODE };
#define ON_STACK 0xffffffff /* a poke at the top of the stack */

static uint16_t a_selector(int kind, int p) {
        static const uint16_t data[MODES][4] = {{DS32, DSMALL, DRO, DDOWN},
                                                {DSMALL, DS32, DRO, DDOWN},
                                                {DS32_3, DS32_3, 0, DS32_3},
                                                {0x2000, 0x2080, 0x2100, 0x9000},
                                                {DS32, DSMALL, DRO, DDOWN},
                                                {0x2000, 0x2080, 0x2100, 0x9000}};
        static const uint16_t stack[MODES][2] = {{DS32, SBIG}, {SSMALL, SBIG}, {DS32_3, DS32_3}, {0x9000, 0x9000}, {SBIG, SSMALL}, {0x9000, 0x9000}};
        static const uint16_t code[MODES] = {CS32, CS32, CS32_3, CODE >> 4, CS16, CODE >> 4};

        if (kind == SEL_CODE)
                return code[t.mode];
        if (p >= 5 && p <= 7 && !real_segs(t.mode))
                return p == 5 ? 0 : p == 6 ? 0xf8 : TR; /* null, no such segment, not one for data */
        return kind == SEL_STACK ? stack[t.mode][p & 1] : data[t.mode][p & 3];
}

static void begin(int mode, int flags) {
        memset(&t, 0, sizeof(t));
        t.mode = mode;
        t.flags = flags;
        snprintf(t.name, sizeof(t.name), "%s", op_name);
}
static void b8(uint32_t v) { t.code[t.len++] = v; }
static void b16(uint32_t v) {
        b8(v);
        b8(v >> 8);
}
static void b32(uint32_t v) {
        b16(v);
        b16(v >> 16);
}
static void bytes(const uint8_t *p, int n) {
        while (n--)
                b8(*p++);
}

/* An offset in the data, for a memory operand that is right */
static uint32_t good_offset(void) {
        uint32_t o = 0x1100 + rnd_below(0xd00);

        if (rnd_below(4) == 0)
                o = (o & ~0x1f) | 0x1c; /* some, misaligned (or 4-aligned) */
        else if (rnd_below(3) == 0)
                o &= ~7;
        return o;
}

static double nice_double(void) {
        static const double v[] = {0.0,  -0.0, 1.0,   -1.0,  2.5,    -2.5,     3.5,        100.25, -1e10,
                                   1e19, 1e-5, 32768, 0.125, -65536, 1.0 / 3.0, 2147483648.0, 7.0,    -3.75};
        double d;
        uint64_t bits;

        switch (rnd_below(12)) {
        case 0:
                return HUGE_VAL;
        case 1:
                bits = 0x7ff8000000000000ull | rnd() | ((uint64_t)rnd_below(2) << 63);
                memcpy(&d, &bits, 8);
                return d;
        case 2:
                return (double)(int32_t)rnd();
        default:
                return v[rnd_below(sizeof(v) / sizeof(v[0]))];
        }
}

static uint32_t nice_int(void) {
        static const uint32_t v[] = {0,      1,      2,      0x7f,       0x80,       0xff,       0x7fff,    0x8000,
                                     0xffff, 0x8080, 0x00ff, 0x7fffffff, 0x80000000, 0xffffffff, 0x80008000, 0x01010101};

        return rnd_below(2) ? rnd() : v[rnd_below(sizeof(v) / sizeof(v[0]))];
}

/* 3DNow!, by the name of the case */
static int is_3dnow(void) { return (t.flags & F_MMX) && !strncmp(t.name, "PF", 2); }

/* The flags as an earlier instruction left them, half of the times: not worked
   out yet */
static void lazy_flags(cpu_state_t *s) {
        static const uint8_t ops[] = {FLAGS_ZN8,   FLAGS_ZN16,  FLAGS_ZN32,  FLAGS_ADD8,  FLAGS_ADD16, FLAGS_ADD32,
                                      FLAGS_SUB8,  FLAGS_SUB16, FLAGS_SUB32, FLAGS_INC32, FLAGS_DEC32, FLAGS_SHL32,
                                      FLAGS_SHR32, FLAGS_SAR32, FLAGS_ADC32, FLAGS_SBC32};
        int c = rnd_below(2 * sizeof(ops));
        uint32_t mask = c >= 9 || c % 3 == 2 ? 0xffffffff : c % 3 ? 0xffff : 0xff;

        s->flags_op = FLAGS_UNKNOWN;
        if (c >= (int)sizeof(ops))
                return;
        s->flags_op = ops[c];
        s->flags_op1 = nice_int() & mask;
        s->flags_op2 = nice_int() & mask;
        if (c >= 9 && c <= 13)
                s->flags_op2 = 1;
        if (c <= 2)
                s->flags_res = s->flags_op1;
        else if (c <= 5 || c == 9 || c == 14)
                s->flags_res = (s->flags_op1 + s->flags_op2) & mask;
        else if (c <= 8 || c == 10 || c == 15)
                s->flags_res = (s->flags_op1 - s->flags_op2) & mask;
        else if (c == 11)
                s->flags_res = s->flags_op1 << 1;
        else if (c == 12)
                s->flags_res = s->flags_op1 >> 1;
        else
                s->flags_res = (uint32_t)((int32_t)s->flags_op1 >> 1);
}

static int number_pool(int flags) { return is_3dnow() ? 2 : (flags & (F_FPU | F_MMX)) != 0; }

/* The state pass p starts from: in the machine, and mem_start */
static machine_t start;
static void make_start(int p) {
        cpu_state_t *s = &start.cpu;
        int c;

        start = mode_state[t.mode];
        for (c = 0; c < 8; c++)
                s->regs[c].l = nice_int();
        for (c = 0; c < 8; c++) {
                uint32_t base = flat_data() ? DATA : 0;

                if (t.idxs & (1 << c))
                        s->regs[c].l = rnd_below(32);
                else if (t.ptrs & (1 << c)) {
                        uint32_t o = good_offset();

                        if (p >= 5 && p <= 6 && !(is_3dnow() && real_segs(t.mode))) {
                                /* the edge of the segment, or of the bad pages */
                                static const uint32_t edge[MODES][4] = {{0xffe, 0xfff, 0x1000, 0x1ffd},
                                                                        {0x1ffe, 0x1fff, 0x2000, 0xffe},
                                                                        {0x1ffe, 0x3010, 0x2010, 0x2ffe},
                                                                        {0xfffe, 0xffff, 0xfffd, 0xfff9},
                                                                        {0x1ffe, 0x1fff, 0x2000, 0xffe},
                                                                        {0xfffe, 0xffff, 0xfffd, 0xfff9}};
                                o = edge[t.mode][rnd_below(4)];
                                if ((t.flags & F_NOLIMIT) && !flat_data())
                                        o = real_segs(t.mode) ? 0xfe00 : 0x1e00;
                        }
                        s->regs[c].l = base + o;
                }
        }
        if (t.flags & F_LOOP)
                s->regs[1].l = 1 + rnd_below(12) + (p == 1 ? 3 : 0);
        s->regs[4].l = (flat_data() ? SS16 : 0) + STACK - rnd_below(8) * 4;
        s->flags = 2 | (rnd() & 0x0cd5);
        if (t.mode != REAL)
                /* the IOPL: it may do everything in the passes that compile it */
                s->flags |= (p < 2 || p == 8 || p == 9 || p == 11 || p == 12 ? 3 : rnd_below(4)) << 12;
        lazy_flags(s);
        s->eflags = t.mode == V86 ? VM_FLAG : 0;

        /* the FPU */
        s->TOP = p >= 4 && (t.flags & F_FPU) ? (int)rnd_below(8) : 3;
        for (c = 0; c < 8; c++) {
                s->ST[c] = nice_double();
                s->tag[c] = TAG_VALID;
                s->MM[c].l[0] = nice_int();
                s->MM[c].l[1] = nice_int();
                s->MM_w4[c] = 0;
        }
        if (is_3dnow()) /* numbers: what it does with a NaN is undefined */
                for (c = 0; c < 8; c++) {
                        s->MM[c].f[0] = (float)(int32_t)rnd() / (float)(1 << rnd_below(24));
                        s->MM[c].f[1] = (float)(int32_t)rnd_below(1000) - 500.0f;
                }
        /* -0 with +0: the interpreter's FCOMPP gives "less", which the detection
           of a 387 wants of the infinities */
        if ((t.flags & F_FPU) && t.code[t.len - 2] == 0xde && t.code[t.len - 1] == 0xd9 && s->ST[s->TOP & 7] == 0.0)
                s->ST[s->TOP & 7] = 0.0;
        if (t.flags & F_FPU)
                s->npxc |= (case_nr & 3) << 10; /* the rounding */
        if ((t.flags & F_FPU) && case_nr % 8 == 7)
                s->npxc &= ~4; /* a division by zero raises the exception */
        s->ismmx = 0;
        s->npxs = rnd() & 0x4700;
        if (p == 7) {
                if (t.flags & (F_FPU | F_MMX))
                        s->CR0.l |= 8; /* TS */
        }

        mem_start = (const uint8_t *)pools[number_pool(t.flags)] + rnd_below(0x1000) * 8;
}

/* Pass 7, unless it is an FPU case: DS and ES null, if this is a mode that
   checks them */
static void null_segments(int p) {
        if (p == 7 && t.mode == PM32_SEG && !(t.flags & (F_FPU | F_MMX))) {
                loadseg(0, &cpu_state.seg_es);
                loadseg(0, &cpu_state.seg_ds);
        }
}

static void copy_windows(uint8_t *to, const uint8_t *from) {
        int c, at = 0;

        for (c = 0; c < WINDOWS; c++) {
                if (!(windows[c].modes & (1 << t.mode)))
                        continue;
                if (to)
                        memcpy(to + at, &ram[windows[c].start], windows[c].size);
                else
                        memcpy(&ram[windows[c].start], from + at, windows[c].size);
                at += windows[c].size;
        }
}

/* Calls the dynarec's core. The caller of recompiled code is C code, which may
   keep its own values in the registers a function has to leave as they were: on
   ARM hosts also d8-d15, which hold the FPU and MMX registers of a block. (Clang
   does keep some there and GCC rarely, so the damage showed far from here.) */
static int host_regs_lost;
static void call_core(int cycs) {
#if defined(__aarch64__)
        uint64_t lost, mark = 0x5a0f5a0f12345678ull;

        __asm__ volatile("fmov d8, %1\n fmov d9, %1\n fmov d10, %1\n fmov d11, %1\n"
                         "fmov d12, %1\n fmov d13, %1\n fmov d14, %1\n fmov d15, %1\n"
                         "mov w0, %w3\n blr %2\n"
                         "fmov x9, d8\n eor %0, x9, %1\n"
                         "fmov x9, d9\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         "fmov x9, d10\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         "fmov x9, d11\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         "fmov x9, d12\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         "fmov x9, d13\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         "fmov x9, d14\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         "fmov x9, d15\n eor x9, x9, %1\n orr %0, %0, x9\n"
                         : "=&r"(lost)
                         : "r"(mark), "r"(core_exec), "r"(cycs)
                         : "x0", "x1", "x2", "x3", "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14",
                           "x15", "x16", "x17", "x30", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v8", "v9", "v10",
                           "v11", "v12", "v13", "v14", "v15", "v16", "v17", "v18", "v19", "v20", "v21", "v22", "v23", "v24",
                           "v25", "v26", "v27", "v28", "v29", "v30", "v31", "cc", "memory");
        if (lost)
                host_regs_lost = 1;
#else
        core_exec(cycs);
#endif
}

/* Runs from the start state until the end of the case or a handler; returns
   the number of blocks (instructions in the interpreter), or -1 */
#define MAX_STEPS 1500
static int tlb_mode = -1; /* the mode the TLB's entries are of, or -1 */
static int run(int on_core, int p, uint32_t start_at, uint32_t end_at) {
        int c, was_recompiled = cpu_recomp_blocks;

        load_machine(&start);
        if (t.flags & F_BIGSS) {
                stack32 = 1;
                cpu_cur_status |= CPU_STATUS_STACK32;
        }
        codegen_set_rounding_mode((cpu_state.npxc >> 10) & 3);
        copy_windows(NULL, mem_start);
        null_segments(p);
        set_tables(t.mode);
        if (t.poke || t.poke_reg) {
                uint32_t at = t.poke == ON_STACK ? ss + (stack32 ? ESP : SP) : t.poke;
                uint32_t target = t.poke_size == 2 && cs == 0 ? SAFE_TARGET : end_at - cs;

                if (t.poke_reg && t.poke_sel)
                        cpu_state.regs[t.poke_reg - 1].w = a_selector(t.poke_sel, p);
                else if (t.poke_reg)
                        cpu_state.regs[t.poke_reg - 1].l = target;
                if (t.poke && t.poke_target) {
                        if (t.poke_size == 2)
                                put16(at, target);
                        else
                                put32(at, target);
                }
                if (t.poke && t.poke_sel)
                        put16(at + t.poke_size, a_selector(t.poke_sel, p));
        }
        cpu_state.pc = start_at - cs;
        cpu_end_block_after_ins = 0;
        /* a flush is slow: only when the pages change, or CPL 0 used them */
        if (tlb_mode != t.mode && (t.mode == PM32_PG || tlb_mode == PM32_PG || tlb_mode < 0))
                flushmmucache();
        tlb_mode = t.mode;
        cpu_use_dynarec = on_core ? core_dynarec : 0;
#ifdef TEST_WITH_HARDWARE
        hw_stop_at = end_at;
        hw_halts = HANDLERS;
        hw_copy = 0x210000;
        hw_mmx = !!(t.flags & F_MMX);
#endif
        for (c = 0; c < MAX_STEPS; c++) {
                uint32_t at = cs + cpu_state.pc;

                if (at == end_at || (at >= HANDLERS && at < HANDLERS + 0x1000))
                        break;
                cycles = 0;
                if (on_core && core_dynarec) {
                        /* one period of one cycle: a single block */
                        cycles_main = 1 - 2000;
                        call_core(2000);
                } else {
                        timer_target = (uint32_t)tsc;
                        (on_core ? core_exec : exec386)(1);
                }
                if (on_core && c == 0)
                        body_ran_recompiled = cpu_recomp_blocks != was_recompiled;
        }
        if (t.mode == PM32_PG && cs + cpu_state.pc != end_at)
                tlb_mode = -1;
        flags_rebuild();
        copy_windows(mem_ref, NULL);
        return c == MAX_STEPS ? -1 : c;
}

/* ---- Comparing ---- */

static int differs; /* in this case */
static int cur_pass;
static void show_case(void) {
        int c;

        printf("case %d, %s (%s), pass %d:", case_nr, t.name, mode_names[t.mode], cur_pass);
        for (c = 0; c < t.len; c++)
                printf(" %02x", t.code[c]);
        printf("\n");
}
static void differ(const char *what, int n, uint64_t want, uint64_t got) {
        if (!differs) {
                failures++;
                show_case();
        }
        if (differs++ < 10)
                printf("  %s%c is %llx, the interpreter gives %llx\n", what, n < 0 ? ' ' : '0' + n, (unsigned long long)got,
                       (unsigned long long)want);
}

/* The same number. An invalid operation gives a NaN with its sign set on x86
   hosts and clear on ARM ones, where the C library's sqrt() may set it (Windows)
   and the recompiler's FSQRT does not: there two NaNs are the same but for the sign. */
static int same_double(uint64_t x, uint64_t y) {
#if defined(__aarch64__) || defined(__arm__)
        if ((x & 0x7fffffffffffffffull) > 0x7ff0000000000000ull)
                return !((x ^ y) << 1);
#endif
        return x == y;
}
static int same_mm(uint64_t x, uint64_t y) {
#if defined(__aarch64__) || defined(__arm__)
        int c;

        for (c = 0; c < 64 && is_3dnow(); c += 32)
                if (((x >> c) & 0x7fffffff) > 0x7f800000 && !(((x ^ y) >> c) & 0x7fffffff))
                        y ^= (x ^ y) & (0x80000000ull << c);
#endif
        return x == y;
}

/* The rest of compare(), with the host's CPU as the core under test. Three
   differences are known, and only counted: the segment limits and access
   rights that the interpreter does not check, EFLAGS.RF, which it does not set
   in the image an exception pushes, and a page fault's W/R bit when an
   instruction reads what it is to write, which depends on the CPU. */
static int known_limits, known_rf, known_rmw, known_stack;
/* The flags an instruction leaves undefined, which the chip may set otherwise */
static uint32_t undefined_flags(void) {
        int c = 0, op;

        while (strchr("\x26\x2e\x36\x3e\x64\x65\x66\x67\x90\xf0", t.code[c]) && t.code[c])
                c++;
        op = t.code[c];
        if (!strcmp(t.name, "MUL") || !strcmp(t.name, "IMUL"))
                return N_FLAG | Z_FLAG | A_FLAG | P_FLAG;
        if (op == 0xd0 || op == 0xd1)
                return A_FLAG;
        if (op == 0xc0 || op == 0xc1 || op == 0xd2 || op == 0xd3 || !strncmp(t.name, "SHLD", 4) || !strncmp(t.name, "SHRD", 4))
                return V_FLAG | A_FLAG;
        return 0;
}
static int known_difference(const machine_t *a, const machine_t *b) {
        uint32_t hw_at = b->cpu.seg_cs.base + b->cpu.pc, at = a->cpu.seg_cs.base + a->cpu.pc;

        if (t.flags & F_MMX) { /* with an operand size prefix these are SSE2's */
                int c;

                for (c = 0; c < t.len && strchr("\x26\x2e\x36\x3e\x64\x65\x66\x67", t.code[c]); c++)
                        if (t.code[c] == 0x66)
                                return 1;
        }
        if (hw_at != at && (hw_at == HANDLERS + 13 * 16 || hw_at == HANDLERS + 12 * 16)) {
                if (only_case)
                        printf("only the chip raises exception %u\n", (hw_at - HANDLERS) >> 4);
                known_limits++;
                return 1;
        }
        return 0;
}
static void compare_hardware(const machine_t *a, const machine_t *b, const uint8_t *mem_a, const uint8_t *mem_b) {
        const cpu_state_t *x = &a->cpu, *y = &b->cpu;
        int c, i, at = 0;

#define SAME_SEL(what, f)                                                                                                        \
        if (x->f.seg != y->f.seg || ((x->f.seg & ~3) && x->f.base != y->f.base))                                                 \
        differ(what, -1, x->f.seg | ((uint64_t)x->f.base << 32), y->f.seg | ((uint64_t)y->f.base << 32))
        uint32_t frame = 0;

        if (cs + cpu_state.pc >= HANDLERS && cs + cpu_state.pc < HANDLERS + 0x1000 && t.mode != REAL)
                frame = ss + ESP;
        if ((x->eflags ^ y->eflags) & 2)
                differ("EFLAGS.VM", -1, x->eflags, y->eflags);
        if ((x->CR0.l ^ y->CR0.l) & 0x8001000f)
                differ("CR0", -1, x->CR0.l, y->CR0.l);
        SAME_SEL("CS", seg_cs);
        SAME_SEL("DS", seg_ds);
        SAME_SEL("ES", seg_es);
        SAME_SEL("SS", seg_ss);
        SAME_SEL("FS", seg_fs);
        SAME_SEL("GS", seg_gs);
        if ((a->s_cr2 ^ b->s_cr2) >> 12)
                differ("CR2", -1, a->s_cr2, b->s_cr2);
        if (y->npxs & 0x40) { /* MetaPC has no stack fault */
                known_stack++;
                return;
        }
        if (t.flags & F_FPU) {
                if ((x->TOP ^ y->TOP) & 7)
                        differ("TOP", -1, x->TOP & 7, y->TOP & 7);
                /* the status word and the rest of the rounding modes: test_x87.c */
                for (c = 0; c < 8; c++) {
                        uint64_t sx, sy;

                        memcpy(&sx, &x->ST[c], 8);
                        memcpy(&sy, &y->ST[c], 8);
                        if ((x->tag[c] ? 1 : 0) != (y->tag[c] ? 1 : 0))
                                differ("the tag of FPU register ", c, x->tag[c], y->tag[c]);
                        if (y->tag[c] && sx != sy && !(x->ST[c] != x->ST[c] && y->ST[c] != y->ST[c]) && !(x->npxc & 0xc00))
                                differ("FPU register ", c, sx, sy);
                }
        }
        if (t.flags & F_MMX)
                for (c = 0; c < 8; c++)
                        if (x->MM[c].q != y->MM[c].q)
                                differ("MM", c, x->MM[c].q, y->MM[c].q);
        for (c = 0; c < WINDOWS; c++) {
                if (!(windows[c].modes & (1 << t.mode)))
                        continue;
                for (i = 0; i < (int)windows[c].size; i++)
                        if (mem_a[at + i] != mem_b[at + i]) {
                                uint32_t off = windows[c].start + i - frame;
                                char what[40];

                                if (frame && (off == 14 || off == 10) && (mem_a[at + i] ^ mem_b[at + i]) == 1) {
                                        known_rf++;
                                        continue;
                                }
                                /* PUSH of a segment register, 32 bits: "either a zero-extended value is
                                   pushed on the stack or the segment selector is written on the stack
                                   using a 16-bit move" (Intel SDM volume 2, PUSH) */
                                if (!strncmp(t.name, "PUSH sreg", 9) && !mem_a[at + i])
                                        continue;
                                /* a float stored rounding another way: test_x87.c */
                                if ((t.flags & F_FPU) && (x->npxc & 0xc00))
                                        continue;
                                /* FNSTCW: the chip runs with 53 bits of precision */
                                if (!strcmp(t.name, "FPU D9") && (mem_a[at + i] ^ mem_b[at + i]) == 1)
                                        continue;
                                if (frame && off == 0 && (mem_a[at + i] ^ mem_b[at + i]) == 2) {
                                        known_rmw++;
                                        continue;
                                }
                                snprintf(what, sizeof(what), "the byte at %06x", (unsigned)windows[c].start + i);
                                differ(what, -1, mem_a[at + i], mem_b[at + i]);
                        }
                at += windows[c].size;
        }
}

static void compare(const machine_t *a, const machine_t *b, const uint8_t *mem_a, const uint8_t *mem_b) {
        static const char *const reg_names[8] = {"EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI"};
        const cpu_state_t *x = &a->cpu, *y = &b->cpu;
        int c, i, at = 0, af = t.flags & F_NOAF ? A_FLAG : 0;

        if (on_hardware)
                af |= undefined_flags();

#define SAME(what, f)                                                                                                            \
        if (x->f != y->f)                                                                                                        \
        differ(what, -1, x->f, y->f)
#define SAME_SEG(what, f)                                                                                                        \
        if (x->f.seg != y->f.seg || x->f.base != y->f.base || x->f.limit_low != y->f.limit_low ||                                \
            x->f.limit_high != y->f.limit_high || x->f.access != y->f.access)                                                    \
        differ(what, -1, x->f.seg | ((uint64_t)x->f.base << 32), y->f.seg | ((uint64_t)y->f.base << 32))
        if (on_hardware && known_difference(a, b))
                return;
        SAME("EIP", pc);
        for (c = 0; c < 8; c++)
                if (x->regs[c].l != y->regs[c].l)
                        differ(reg_names[c], -1, x->regs[c].l, y->regs[c].l);
        if ((x->flags ^ y->flags) & ~af)
                differ("FLAGS", -1, x->flags, y->flags);
        if (on_hardware) {
                compare_hardware(a, b, mem_a, mem_b);
                return;
        }
        SAME("EFLAGS' upper half", eflags);
        SAME("CR0", CR0.l);
        SAME_SEG("CS", seg_cs);
        SAME_SEG("DS", seg_ds);
        SAME_SEG("ES", seg_es);
        SAME_SEG("SS", seg_ss);
        SAME_SEG("FS", seg_fs);
        SAME_SEG("GS", seg_gs);
        if (a->status != b->status)
                differ("cpu_cur_status", -1, a->status, b->status);
        /* the page: what crosses into it tells one byte or another there */
        if ((a->s_cr2 ^ b->s_cr2) >> 12)
                differ("CR2", -1, a->s_cr2, b->s_cr2);
        if ((x->TOP ^ y->TOP) & 7)
                differ("TOP", -1, x->TOP & 7, y->TOP & 7);
        SAME("the FPU's control word", npxc);
        SAME("the FPU's status word", npxs);
        SAME("ismmx", ismmx);
        for (c = 0; c < 8; c++) {
                uint64_t sx, sy;

                memcpy(&sx, &x->ST[c], 8);
                memcpy(&sy, &y->ST[c], 8);
                if (!same_double(sx, sy))
                        differ("FPU register ", c, sx, sy);
                if (!same_mm(x->MM[c].q, y->MM[c].q))
                        differ("MM", c, x->MM[c].q, y->MM[c].q);
                if (x->tag[c] != y->tag[c])
                        differ("the tag of FPU register ", c, x->tag[c], y->tag[c]);
        }
        for (c = 0; c < WINDOWS; c++) {
                if (!(windows[c].modes & (1 << t.mode)))
                        continue;
                if (memcmp(mem_a + at, mem_b + at, windows[c].size))
                        for (i = 0; i < (int)windows[c].size; i++)
                                if (mem_a[at + i] != mem_b[at + i]) {
                                        char what[40];

                                        snprintf(what, sizeof(what), "the byte at %06x", (unsigned)windows[c].start + i);
                                        differ(what, -1, mem_a[at + i], mem_b[at + i]);
                                }
                at += windows[c].size;
        }
}

static void end_case(void) {
        static machine_t ref, got;
        static uint8_t mem_a[WINDOW_BYTES];
        uint32_t at, end;
        int p, recompiled = 0; /* bits: the passes that ran recompiled, or ended in a handler */

        case_nr++;
        /* after the case, a jump to a JMP to itself */
        if (t.flags & F_CROSS) {
                /* the instruction's last bytes on the next page */
                code_at = (code_at + 0xfff) & ~0xfff;
                at = code_at + 0x1000 - t.len + t.cross;
                code_at += 0x1100;
        } else {
                code_at = (code_at + 63) & ~63;
                if ((code_at & 0xfff) > 0xf00)
                        code_at = (code_at + 0xfff) & ~0xfff;
                at = code_at + (case_nr & 15);
                code_at = at + t.len + 8;
        }
        if (code_at >= CODE_END) {
                /* from the start again, with no blocks */
                code_at = CODE;
                set_up();
                codegen_reset();
                case_nr--;
                end_case();
                return;
        }
        rng = 0x9e3779b9u * (uint32_t)case_nr + 77;
        if (only_case && case_nr != only_case)
                return;
        memcpy(&ram[at], t.code, t.len);
        end = at + t.len + 2;
        if (t.fix_size) {
                uint32_t base = code32() ? 0 : CODE;
                uint32_t to = t.fix_size == 2 && code32() ? SAFE_TARGET : end - base;

                if (t.fix_rel)
                        to -= at + t.fix + t.fix_size - base;
                if (t.fix_size == 1)
                        ram[at + t.fix] = to;
                else if (t.fix_size == 2)
                        put16(at + t.fix, to);
                else
                        put32(at + t.fix, to);
                if (t.fix_far)
                        put16(at + t.fix + t.fix_size, a_selector(SEL_CODE, 0));
        }
        put16(at + t.len, 0x00eb); /* jmp $+2 */
        put16(end, 0xfeeb);        /* jmp . */
        differs = 0;
        for (p = 0; p < PASSES; p++) {
                int steps_ref, steps;

                cur_pass = p;
                make_start(p);
                if (p == 8 || p == 11) { /* as if the program wrote over its code */
                        uint8_t was = ram[at];

                        mem_writeb_phys(at, ~was); /* the same byte would not count as a change */
                        mem_writeb_phys(at, was);
                }
                if (p == 13 && (t.flags & F_IMM))
                        mem_writeb_phys(at + t.len - 1, ram[at + t.len - 1] ^ 0x21);
                steps_ref = run(0, p, at, end);
                save_machine(&ref);
                memcpy(mem_a, mem_ref, WINDOW_BYTES);
                body_ran_recompiled = 0;
                steps = run(1, p, at, end);
                save_machine(&got);
                if (body_ran_recompiled || cs + cpu_state.pc != end)
                        recompiled |= 1 << p;
                if (only_case)
                        printf("pass %d: %d instructions, %d blocks%s, EIP %x\n", p, steps_ref, steps,
                               body_ran_recompiled ? " (recompiled)" : "", got.cpu.pc);
                if ((steps < 0) != (steps_ref < 0))
                        differ("the number of steps", -1, steps_ref, steps);
                compare(&ref, &got, mem_a, mem_ref);
                if (host_regs_lost)
                        differ("the host's d8-d15, which the block has to keep: lost", -1, 0, 1);
                host_regs_lost = 0;
                if (differs)
                        break;
        }
        if (core_dynarec && !differs && !(t.flags & F_NOBLOCK) &&
            (!(recompiled & 0x00c) || !(recompiled & 0x600) || !(recompiled & 0x3000))) {
                show_case();
                printf("  did not run recompiled in every state (passes %x)\n", recompiled);
                not_recompiled++;
        }
        /* the CPU may have been left anywhere: nothing of it goes to the next case */
}

/* ---- Which instructions had a case ---- */

enum { T_1, T_0F, T_3DNOW, T_D8, T_DF = T_D8 + 7, TABLES };
static uint8_t seen[TABLES][512];

static void mark(int table, int opcode, int op32) { seen[table][opcode | (op32 ? 0x100 : 0)] = 1; }

static int mmx_opcode(int op) { return (op >= 0x60 && op < 0x80) || op >= 0xd0; }

static int check_tables(void) {
        static const char *const names[TABLES] = {"", "0F ", "0F 0F ", "D8 ", "D9 ", "DA ", "DB ", "DC ", "DD ", "DE ", "DF "};
        static RecompOpFn *const tables[TABLES] = {
                recomp_opcodes,    recomp_opcodes_0f, recomp_opcodes_3DNOW, recomp_opcodes_d8, recomp_opcodes_d9, recomp_opcodes_da,
                recomp_opcodes_db, recomp_opcodes_dc, recomp_opcodes_dd,    recomp_opcodes_de, recomp_opcodes_df};
        int i, c, missing = 0;

        for (i = 0; i < TABLES; i++)
                for (c = 0; c < (i == T_3DNOW ? 256 : 512); c++) {
                        int at = c;

                        if (i >= T_D8 && (c & 0xff) < 0xc0)
                                at &= ~0xc7; /* any memory operand */
                        if (i == T_0F && mmx_opcode(c & 0xff) && !cpu_has_feature(CPU_FEATURE_MMX))
                                continue;
                        if ((i == T_3DNOW && !cpu_has_feature(CPU_FEATURE_3DNOW)) || (i >= T_D8 && !hasfpu))
                                continue;
                        if (tables[i][c] && !seen[i][at]) {
                                printf("no case for %s%02x, %d-bit operands\n", names[i], c & 0xff, c & 0x100 ? 32 : 16);
                                missing++;
                        }
                }
        return missing;
}

/* ---- Instructions ---- */

#define EITHER_SIZE 0x100 /* also with a 66 prefix */
#define NO_REG 0x200      /* no register operand in the r/m field */
#define NO_MEM 0x400      /* no memory one */
#define SEGS 0x800        /* memory: with segment prefixes in every mode */
#define ALL_MODES 0x1000  /* also the register forms in every mode */

/* The prefixes of an operand and an address size, and the opcode; marks it */
static int cur_a32;
static void opcode(int op, int size32, int a32) {
        cur_a32 = a32;
        if (size32 != code32())
                b8(0x66);
        if (a32 != code32())
                b8(0x67);
        if (op & 0xf00) {
                b8(0x0f);
                mark(T_0F, op & 0xff, size32);
        } else if (op >= 0xd8 && op <= 0xdf)
                ; /* by its ModR/M byte */
        else
                mark(T_1, op, size32);
        b8(op);
        if (op >= 0xd8 && op <= 0xdf)
                t.flags |= F_FPU;
}
#define OP0F(n) (0x100 | (n))

/* A byte before and one after every instruction of rm_op(), and whether the
   immediates are small */
static int lead, suffix, small_imms;

/* A memory operand, the reg field being reg: the addressing forms in turn */
static int mem_form;
static void modrm_mem(int reg) {
        uint32_t base = flat_data() ? DATA : 0;

        reg <<= 3;
        if (cur_a32) {
                switch (mem_form++ % 14) {
                case 0: /* [EBX] */
                        b8(0x03 | reg);
                        t.ptrs |= 1 << 3;
                        break;
                case 1: /* [ESI+d8] */
                        b8(0x46 | reg);
                        b8(rnd_below(16) - 8);
                        t.ptrs |= 1 << 6;
                        break;
                case 2: /* [EDI+d32] */
                        b8(0x87 | reg);
                        b32(0u - rnd_below(64));
                        t.ptrs |= 1 << 7;
                        break;
                case 3: /* [d32] */
                        b8(0x05 | reg);
                        b32(base + good_offset());
                        break;
                case 4: /* [EBX+ECX] */
                        b16(0x0b04 | reg);
                        t.ptrs |= 1 << 3;
                        t.idxs |= 1 << 1;
                        break;
                case 5: /* [EBP+d8] */
                        b8(0x45 | reg);
                        b8(rnd_below(16) - 8);
                        t.ptrs |= 1 << 5;
                        break;
                case 6: /* [ESI+EDX*2+d8] */
                        b16(0x5644 | reg);
                        b8(rnd_below(16) - 8);
                        t.ptrs |= 1 << 6;
                        t.idxs |= 1 << 2;
                        break;
                case 7: /* [EBP+EAX*4+d32] */
                        b16(0x8584 | reg);
                        b32(0u - rnd_below(64));
                        t.ptrs |= 1 << 5;
                        t.idxs |= 1 << 0;
                        break;
                case 8: /* [ECX*8+d32] */
                        b16(0xcd04 | reg);
                        b32(base + good_offset());
                        t.idxs |= 1 << 1;
                        break;
                case 9: /* [ESP+d8] */
                        b16(0x2444 | reg);
                        b8(rnd_below(16) - 8);
                        break;
                case 10: /* [EDI] */
                        b8(0x07 | reg);
                        t.ptrs |= 1 << 7;
                        break;
                case 11: /* [EBX+d32] */
                        b8(0x83 | reg);
                        b32(rnd_below(64));
                        t.ptrs |= 1 << 3;
                        break;
                case 12: /* [EDI+EDX*4] */
                        b16(0x9704 | reg);
                        t.ptrs |= 1 << 7;
                        t.idxs |= 1 << 2;
                        break;
                default: /* [ESP] */
                        b16(0x2404 | reg);
                        break;
                }
                return;
        }
        switch (mem_form++ % 9) {
        case 0: /* [BX+SI] */
        case 1: /* [BX+DI] */
        case 2: /* [BP+SI] */
        case 3: /* [BP+DI] */
        {
                int form = (mem_form - 1) % 9;

                b8(0x40 | form | reg);
                b8(rnd_below(16) - 8);
                t.ptrs |= 1 << (form & 2 ? 5 : 3);
                t.idxs |= 1 << (form & 1 ? 7 : 6);
                break;
        }
        case 4: /* [SI] */
                b8(0x04 | reg);
                t.ptrs |= 1 << 6;
                break;
        case 5: /* [DI+d16] */
                b8(0x85 | reg);
                b16(0u - rnd_below(64));
                t.ptrs |= 1 << 7;
                break;
        case 6: /* [d16] */
                b8(0x06 | reg);
                b16(good_offset());
                break;
        case 7: /* [BP+d8] */
                b8(0x46 | reg);
                b8(rnd_below(16) - 8);
                t.ptrs |= 1 << 5;
                break;
        default: /* [BX] */
                b8(0x07 | reg);
                t.ptrs |= 1 << 3;
                break;
        }
}

static void immediate(int imm, int size32) {
        if (!imm)
                return;
        if (imm < 0)
                imm = size32 ? 4 : 2;
        if (imm == 1)
                b8(small_imms ? rnd_below(36) : nice_int());
        else if (imm == 2)
                b16(nice_int());
        else if (imm == 4)
                b32(nice_int());
        t.flags |= F_IMM;
}

/* The registers of the reg and r/m fields, in turn */
static const uint8_t pairs[8][2] = {{0, 1}, {4, 3}, {1, 7}, {6, 6}, {5, 0}, {2, 2}, {3, 4}, {7, 5}};
#define PAIRS 8

/* An instruction with a ModR/M byte, in its forms: reg the reg field, or -1
   for every register in turn; imm the bytes of its immediate, -1 for the
   operand's size, up to 4 */
static void rm_op(const char *name, int op, int reg, int imm, int flags) {
        static int turn;
        int s, c, mode;

        op_name = name;
        /* cases are numbered the same whatever runs before them */
        for (s = 0; s < (flags & EITHER_SIZE ? 2 : 1); s++) {
                for (mode = 0; mode < MODES; mode++) {
                        int size32 = (mode <= PM32_PG) ^ s;

                        if (!(flags & NO_REG) && (mode == PM32 || mode == REAL || (flags & ALL_MODES)))
                                for (c = 0; c < PAIRS; c++) {
                                        if (reg >= 0 && c == 5)
                                                break; /* pairs[][1] already varied enough */
                                        rng = ++turn * 7919;
                                        begin(mode, flags & 0xff);
                                        if (lead)
                                                b8(lead);
                                        opcode(op, size32, code32());
                                        b8(0xc0 | ((reg >= 0 ? reg : pairs[c][0]) << 3) | pairs[c][1]);
                                        immediate(imm, size32);
                                        if (suffix)
                                                b8(suffix);
                                        end_case();
                                }
                        if (!(flags & NO_MEM))
                                for (c = 0; c < 4; c++) {
                                        static const uint8_t prefixes[8] = {0x26, 0x64, 0x65, 0x36, 0x3e, 0x26, 0x64, 0x2e};
                                        int a32 = code32() ^ 0;

                                        rng = ++turn * 7919;
                                        begin(mode, flags & 0xff);
                                        if (lead)
                                                b8(lead);
                                        a32 = code32() ^ (c == 3); /* the last with the other address size */
                                        if (flat_data() && c == 3)
                                                a32 = 1; /* the data is past 64 KB */
                                        if (c == 1 || ((mode == PM32_SEG || (flags & SEGS)) && c == 2)) {
                                                int prefix = prefixes[turn & 7];

                                                /* CS is the data only where all is flat */
                                                b8(prefix == 0x2e && !flat_data() ? 0x36 : prefix);
                                        }
                                        opcode(op, size32, a32);
                                        modrm_mem(reg >= 0 ? reg : pairs[turn & 7][0]);
                                        immediate(imm, size32);
                                        if (suffix)
                                                b8(suffix);
                                        end_case();
                                }
                }
        }
        if (imm && !(flags & NO_REG)) {
                /* the immediate across two pages */
                for (s = 0; s < 2; s++)
                        for (c = 1; c <= 4; c++) {
                                int size32 = !s;

                                rng = ++turn * 7919;
                                begin(PM32, (flags & 0xff) | F_CROSS);
                                opcode(op, size32, 1);
                                b8(0xc0 | ((reg >= 0 ? reg : 2) << 3) | 1);
                                immediate(imm, size32);
                                t.cross = c;
                                end_case();
                        }
        }
}

/* The operand [offset], in the data segment, for a poke */
#define POKE_AT 0x1200
static void modrm_poke(int reg, int size, int target, int sel) {
        if (code32()) {
                b8(0x05 | (reg << 3));
                b32((flat_data() ? DATA : 0) + POKE_AT);
        } else {
                b8(0x06 | (reg << 3));
                b16(POKE_AT);
        }
        t.poke = (real_segs(t.mode) ? RM_DATA : DATA) + POKE_AT;
        t.poke_size = size;
        t.poke_target = target;
        t.poke_sel = sel;
}

/* One without: n bytes of immediate as above */
static void plain_op(const char *name, int op, int imm, int flags) {
        static int turn;
        int s, mode, c;

        op_name = name;
        for (s = 0; s < (flags & EITHER_SIZE ? 2 : 1); s++)
                for (mode = 0; mode < MODES; mode++) {
                        int size32 = (mode <= PM32_PG) ^ s;

                        rng = ++turn * 104729;
                        begin(mode, flags & 0xff);
                        opcode(op, size32, code32());
                        immediate(imm, size32);
                        end_case();
                }
        if (imm)
                for (s = 0; s < 2; s++)
                        for (c = 1; c <= 4; c++) {
                                rng = ++turn * 104729;
                                begin(PM32, (flags & 0xff) | F_CROSS);
                                opcode(op, !s, 1);
                                immediate(imm, !s);
                                t.cross = c;
                                end_case();
                        }
}

static void alu_ops(void) {
        static const char *const names[8] = {"ADD", "OR", "ADC", "SBB", "AND", "SUB", "XOR", "CMP"};
        int op;

        for (op = 0; op < 8; op++) {
                int logic = op == 1 || op == 4 || op == 6 ? F_NOAF : 0;

                rm_op(names[op], op * 8, -1, 0, logic);
                rm_op(names[op], op * 8 + 1, -1, 0, logic | EITHER_SIZE);
                rm_op(names[op], op * 8 + 2, -1, 0, logic);
                rm_op(names[op], op * 8 + 3, -1, 0, logic | EITHER_SIZE);
                plain_op(names[op], op * 8 + 4, 1, logic | EITHER_SIZE);
                plain_op(names[op], op * 8 + 5, -1, logic | EITHER_SIZE);
                rm_op(names[op], 0x80, op, 1, logic | EITHER_SIZE);
                rm_op(names[op], 0x81, op, -1, logic | EITHER_SIZE);
                rm_op(names[op], 0x82, op, 1, logic | EITHER_SIZE | NO_MEM);
                rm_op(names[op], 0x83, op, 1, logic | EITHER_SIZE);
        }
        rm_op("TEST", 0x84, -1, 0, F_NOAF | EITHER_SIZE);
        rm_op("TEST", 0x85, -1, 0, F_NOAF | EITHER_SIZE);
        plain_op("TEST", 0xa8, 1, F_NOAF | EITHER_SIZE);
        plain_op("TEST", 0xa9, -1, F_NOAF | EITHER_SIZE);
}

static void mov_ops(void) {
        static const int sregs[5] = {0, 3, 4, 5, 2};
        int c, s, mode;

        rm_op("MOV", 0x88, -1, 0, EITHER_SIZE);
        rm_op("MOV", 0x89, -1, 0, EITHER_SIZE);
        rm_op("MOV", 0x8a, -1, 0, EITHER_SIZE | F_NOLIMIT);
        rm_op("MOV", 0x8b, -1, 0, EITHER_SIZE | F_NOLIMIT);
        for (c = 0; c < 8; c++) {
                plain_op("MOV r8, imm", 0xb0 + c, 1, EITHER_SIZE);
                plain_op("MOV r, imm", 0xb8 + c, -1, EITHER_SIZE);
                plain_op("XCHG eAX, r", 0x90 + c, 0, EITHER_SIZE);
        }
        rm_op("MOV", 0xc6, 0, 1, EITHER_SIZE | F_NOLIMIT);
        rm_op("MOV", 0xc7, 0, -1, EITHER_SIZE);
        rm_op("LEA", 0x8d, -1, 0, EITHER_SIZE | NO_REG);
        rm_op("XCHG", 0x86, -1, 0, EITHER_SIZE);
        rm_op("XCHG", 0x87, -1, 0, EITHER_SIZE);
        rm_op("MOVZX", OP0F(0xb6), -1, 0, EITHER_SIZE);
        rm_op("MOVZX", OP0F(0xb7), -1, 0, EITHER_SIZE);
        rm_op("MOVSX", OP0F(0xbe), -1, 0, EITHER_SIZE);
        rm_op("MOVSX", OP0F(0xbf), -1, 0, EITHER_SIZE);
        plain_op("CBW, CWDE", 0x98, 0, EITHER_SIZE);
        plain_op("CWD, CDQ", 0x99, 0, EITHER_SIZE);
        for (c = 0; c < 6; c++)
                rm_op("MOV r/m, sreg", 0x8c, c, 0, EITHER_SIZE);

        for (s = 0; s < 2; s++)
                for (mode = 0; mode < MODES; mode++) {
                        for (c = 0; c < 8; c++) {
                                /* AL and eAX at an absolute address, and XLAT */
                                static const uint8_t ops[8] = {0xa0, 0xa1, 0xa2, 0xa3, 0xa0, 0xa3, 0xd7, 0xd7};

                                op_name = ops[c] == 0xd7 ? "XLAT" : "MOV moffs";
                                begin(mode, 0);
                                rng = 31 * c + mode + 1;
                                if (c >= 5)
                                        b8(0x26); /* ES */
                                opcode(ops[c], (mode <= PM32_PG) ^ s, c == 4 && !flat_data() ? !code32() : code32());
                                if (ops[c] == 0xd7)
                                        t.ptrs = 1 << 3;
                                else if (cur_a32)
                                        b32((flat_data() ? DATA : 0) + good_offset());
                                else
                                        b16(good_offset());
                                end_case();
                        }
                        /* segment registers, from a register, memory and the stack */
                        for (c = 0; c < 5; c++) {
                                static const int pops[4] = {0x07, 0x1f, OP0F(0xa1), OP0F(0xa9)};
                                static const int far[5] = {0xc4, 0xc5, OP0F(0xb4), OP0F(0xb5), OP0F(0xb2)};
                                int size32 = (mode <= PM32_PG) ^ s, kind = sregs[c] == 2 ? SEL_STACK : SEL_DATA;

                                op_name = "MOV sreg, r/m";
                                begin(mode, 0);
                                opcode(0x8e, size32, code32());
                                b8(0xc0 | (sregs[c] << 3) | 2);
                                t.poke_reg = 3;
                                t.poke_sel = kind;
                                end_case();
                                begin(mode, 0);
                                opcode(0x8e, size32, code32());
                                modrm_poke(sregs[c], 0, 0, kind);
                                end_case();
                                op_name = "LDS, LES, LFS, LGS, LSS";
                                begin(mode, 0);
                                opcode(far[c], size32, code32());
                                modrm_poke(6, size32 ? 4 : 2, 0, kind);
                                end_case();
                                op_name = "POP sreg";
                                if (sregs[c] == 2)
                                        continue;
                                begin(mode, 0);
                                opcode(pops[c], size32, code32());
                                t.poke = ON_STACK;
                                t.poke_sel = kind;
                                end_case();
                        }
                }
}

static void misc_ops(void) {
        static const char *const shifts[8] = {"ROL", "ROR", "RCL", "RCR", "SHL", "SHR", "SAL", "SAR"};
        static const uint8_t flag_ops[7] = {0xf5, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd};
        int c;

        for (c = 0; c < 8; c++) {
                plain_op("INC", 0x40 + c, 0, EITHER_SIZE);
                plain_op("DEC", 0x48 + c, 0, EITHER_SIZE);
        }
        for (c = 0; c < 2; c++) {
                rm_op(c ? "DEC" : "INC", 0xfe, c, 0, EITHER_SIZE);
                rm_op(c ? "DEC" : "INC", 0xff, c, 0, EITHER_SIZE);
                rm_op("TEST", 0xf6, c, 1, EITHER_SIZE | F_NOAF | F_NOLIMIT);
                rm_op("TEST", 0xf7, c, -1, EITHER_SIZE | F_NOAF);
        }
        rm_op("NOT", 0xf6, 2, 0, EITHER_SIZE | F_NOLIMIT);
        rm_op("NOT", 0xf7, 2, 0, EITHER_SIZE);
        rm_op("NEG", 0xf6, 3, 0, EITHER_SIZE | F_NOLIMIT);
        rm_op("NEG", 0xf7, 3, 0, EITHER_SIZE);
        rm_op("MUL", 0xf6, 4, 0, EITHER_SIZE | F_NOLIMIT);
        rm_op("IMUL", 0xf7, 5, 0, EITHER_SIZE);
        for (c = 0; c < 7; c++)
                plain_op("a flag instruction", flag_ops[c], 0, EITHER_SIZE);
        plain_op("NOP", 0x90, 0, EITHER_SIZE);

        small_imms = 1;
        for (c = 0; c < 8; c++) {
                rm_op(shifts[c], 0xc0, c, 1, EITHER_SIZE);
                rm_op(shifts[c], 0xc1, c, 1, EITHER_SIZE);
                rm_op(shifts[c], 0xd0, c, 0, EITHER_SIZE);
                rm_op(shifts[c], 0xd1, c, 0, EITHER_SIZE);
                /* by CL: recompiled only after another instruction */
                lead = 0x90;
                rm_op(shifts[c], 0xd2, c, 0, EITHER_SIZE);
                rm_op(shifts[c], 0xd3, c, 0, EITHER_SIZE);
                lead = 0;
        }
        rm_op("SHLD", OP0F(0xa4), -1, 1, EITHER_SIZE);
        rm_op("SHRD", OP0F(0xac), -1, 1, EITHER_SIZE);
        small_imms = 0;
}

static void stack_ops(void) {
        static const int plain[] = {0x06, 0x0e, 0x16, 0x1e, OP0F(0xa0), OP0F(0xa8), 0x60, 0x61, 0x9c};
        int c, s, mode;

        for (c = 0; c < 8; c++) {
                plain_op("PUSH r", 0x50 + c, 0, EITHER_SIZE);
                plain_op("POP r", 0x58 + c, 0, EITHER_SIZE);
        }
        for (c = 0; c < (int)(sizeof(plain) / sizeof(plain[0])); c++)
                plain_op("PUSH sreg, PUSHA, POPA, PUSHF", plain[c], 0, EITHER_SIZE);
        plain_op("PUSH imm", 0x68, -1, EITHER_SIZE);
        plain_op("PUSH imm8", 0x6a, 1, EITHER_SIZE);
        rm_op("PUSH r/m", 0xff, 6, 0, EITHER_SIZE);
        rm_op("POP r/m", 0x8f, 0, 0, EITHER_SIZE);
        for (s = 0; s < 2; s++)
                for (mode = 0; mode < MODES; mode++) {
                        op_name = "LEAVE";
                        begin(mode, 0);
                        opcode(0xc9, (mode <= PM32_PG) ^ s, code32());
                        t.ptrs = 1 << 5;
                        end_case();
                }
}

/* Jumps, calls and returns, to the end of the case */
static void jump_ops(void) {
        static const uint8_t near[3] = {0xe8, 0xe9, 0xeb}, rets[4] = {0xc3, 0xc2, 0xcb, 0xca};
        int s, mode, c;

        for (s = 0; s < 2; s++)
                for (mode = 0; mode < MODES; mode++) {
                        int size32 = (mode <= PM32_PG) ^ s, size = size32 ? 4 : 2;

                        for (c = 0; c < 3; c++) {
                                op_name = c ? "JMP rel" : "CALL rel";
                                if (near[c] == 0xeb && size32 != code32() && code32())
                                        continue; /* leaves the case's 64 KB */
                                begin(mode, 0);
                                opcode(near[c], size32, code32());
                                t.fix = t.len;
                                t.fix_size = near[c] == 0xeb ? 1 : size;
                                t.fix_rel = 1;
                                if (near[c] == 0xeb)
                                        b8(0);
                                else if (size32)
                                        b32(0);
                                else
                                        b16(0);
                                end_case();
                        }
                        op_name = "JMP far";
                        begin(mode, 0);
                        opcode(0xea, size32, code32());
                        t.fix = t.len;
                        t.fix_size = size;
                        t.fix_far = 1;
                        b32(0);
                        if (size32)
                                b16(0);
                        end_case();
                        for (int i = 0; i < 4 << (mode == REAL); i++) {
                                c = i & 3;
                                op_name = c < 2 ? "RET" : "RETF";
                                begin(mode, i < 4 ? 0 : F_BIGSS);
                                opcode(rets[c], size32, code32());
                                if (!(rets[c] & 1))
                                        b16(8);
                                t.poke = ON_STACK;
                                t.poke_target = 1;
                                t.poke_size = size;
                                t.poke_sel = c < 2 ? SEL_NONE : SEL_CODE;
                                end_case();
                        }
                        for (c = 2; c <= 5; c++) {
                                op_name = c < 4 ? "CALL r/m" : "JMP r/m";
                                begin(mode, 0);
                                opcode(0xff, size32, code32());
                                modrm_poke(c, size, 1, c & 1 ? SEL_CODE : SEL_NONE);
                                end_case();
                                if (c & 1)
                                        continue;
                                begin(mode, 0);
                                opcode(0xff, size32, code32());
                                b8(0xc0 | (c << 3) | 2);
                                t.poke_reg = 3;
                                t.poke_size = size;
                                end_case();
                        }
                }
}

/* The conditions, after each kind of instruction that sets the flags (the
   recompiled jump tests what that one left), forwards and back in a loop
   (which the recompiler unrolls) */
static void condition_ops(void) {
        static const struct {
                const char *name;
                uint8_t code[3]; /* the 16/32-bit form; the 8-bit one is an opcode less */
                int len;
        } setters[] = {{"nothing", {0}, 0},
                       {"AND eAX, eDX", {0x21, 0xd0}, 2},
                       {"ADD eAX, eDX", {0x01, 0xd0}, 2},
                       {"SUB eAX, eDX", {0x29, 0xd0}, 2},
                       {"CMP eAX, eDX", {0x39, 0xd0}, 2},
                       {"ADC eAX, eDX", {0x11, 0xd0}, 2},
                       {"SBB eAX, eDX", {0x19, 0xd0}, 2},
                       {"INC eAX", {0xff, 0xc0}, 2},
                       {"DEC eAX", {0xff, 0xc8}, 2},
                       {"SHL eAX, 3", {0xc1, 0xe0, 3}, 3},
                       {"SHR eAX, 1", {0xc1, 0xe8, 1}, 3},
                       {"SAR eAX, 2", {0xc1, 0xf8, 2}, 3},
                       {"ROL eAX, 1", {0xc1, 0xc0, 1}, 3},
                       {"NEG eAX", {0xf7, 0xd8}, 2},
                       {"NOT eAX", {0xf7, 0xd0}, 2},
                       {"OR eAX, eDX", {0x09, 0xd0}, 2},
                       {"XOR eAX, eAX", {0x31, 0xc0}, 2},
                       {"XOR eAX, eAX; CMC", {0x31, 0xc0, 0xf5}, 3}};
        static const int modes[2] = {PM32, REAL};
        int n, cc, size, m, back, near, turn = 0;
        char name[64];

        op_name = name;
        for (n = 0; n < (int)(sizeof(setters) / sizeof(setters[0])); n++)
                for (size = 0; size < 3; size++) /* 8, 16, 32 bits */
                        for (cc = 0; cc < 20; cc++)
                                for (m = 0; m < 2; m++)
                                        for (back = 0; back < 2; back++) {
                                                int size32 = modes[m] == PM32, i, a32 = size32;

                                                if (!setters[n].len && size)
                                                        continue;
                                                near = ++turn % 3 == 0 && cc < 16;
                                                snprintf(name, sizeof(name), "%s %x after %s, %d bits", cc < 16 ? "Jcc" : "LOOPcc",
                                                         cc & 15, setters[n].name, 8 << size);
                                                begin(modes[m], F_LOOP);
                                                if (back && cc < 16) {
                                                        b8(0x49); /* dec eCX; jcxz end */
                                                        b8(0xe3);
                                                        b8(0);
                                                }
                                                if (setters[n].len) {
                                                        if (size && (size == 2) != size32)
                                                                b8(0x66);
                                                        b8(setters[n].code[0] - !size);
                                                        for (i = 1; i < setters[n].len; i++)
                                                                b8(setters[n].code[i]);
                                                }
                                                if (cc >= 16) {
                                                        if (turn % 3 == 0)
                                                                a32 = !size32;
                                                        opcode(0xe0 + cc - 16, size32, a32);
                                                } else
                                                        opcode(near ? OP0F(0x80 + cc) : 0x70 + cc, size32, size32);
                                                i = !near ? 1 : size32 ? 4 : 2; /* bytes of displacement */
                                                i = back && cc < 19 ? -t.len - i : 2;
                                                if (!near)
                                                        b8(i);
                                                else if (size32)
                                                        b32(i);
                                                else
                                                        b16(i);
                                                b8(0xb2); /* mov dl, 55h: not run if it jumped forwards */
                                                b8(0x55);
                                                if (back && cc < 16)
                                                        t.code[2] = t.len - 3;
                                                end_case();
                                        }
        /* a JMP back, in a loop that ends otherwise */
        op_name = "JMP rel, in a loop";
        for (near = 0; near < 2; near++)
                for (m = 0; m < 2; m++)
                        for (n = 0; n < 2; n++) {
                                int size32 = modes[m] == PM32;

                                begin(modes[m], F_LOOP);
                                b8(0x49); /* dec eCX; jcxz end; add eAX, eDX (or none); jmp back */
                                b8(0xe3);
                                b8(0);
                                if (n) {
                                        b8(0x01);
                                        b8(0xd0);
                                }
                                opcode(near ? 0xe9 : 0xeb, size32, size32);
                                if (!near)
                                        b8(-t.len - 1);
                                else if (size32)
                                        b32(-t.len - 4);
                                else
                                        b16(-t.len - 2);
                                t.code[2] = t.len - 3;
                                end_case();
                        }
        /* the other operand size: the target is cut to 16 bits in 32-bit code */
        op_name = "Jcc, the other operand size";
        for (cc = 0; cc < 20; cc++)
                for (near = 0; near < 2; near++)
                        for (m = 0; m < 2; m++) {
                                int size32 = modes[m] == PM32;

                                if ((near && cc >= 16) || (size32 && !near))
                                        continue;
                                begin(modes[m], F_LOOP);
                                opcode(near ? OP0F(0x80 + cc) : cc < 16 ? 0x70 + cc : 0xe0 + cc - 16, !size32, size32);
                                t.fix = t.len;
                                t.fix_rel = 1;
                                t.fix_size = !near ? 1 : size32 ? 2 : 4;
                                if (!near)
                                        b8(0);
                                else if (size32)
                                        b16(0);
                                else
                                        b32(0);
                                b8(0xb2);
                                b8(0x55);
                                end_case();
                        }
}

static void fpu_ops(void) {
        static const char *const names[8] = {"FPU D8", "FPU D9", "FPU DA", "FPU DB", "FPU DC", "FPU DD", "FPU DE", "FPU DF"};
        static RecompOpFn *const tables[8] = {recomp_opcodes_d8, recomp_opcodes_d9, recomp_opcodes_da, recomp_opcodes_db,
                                              recomp_opcodes_dc, recomp_opcodes_dd, recomp_opcodes_de, recomp_opcodes_df};
        int i, c, s;

        /* whatever the tables have, with memory and with registers */
        for (i = 0; i < 8; i++) {
                for (c = 0; c < 0x40; c += 8)
                        if (tables[i][0x100 | c]) {
                                rm_op(names[i], 0xd8 + i, c >> 3, 0, F_FPU | NO_REG | EITHER_SIZE);
                                mark(T_D8 + i, c, 0);
                                mark(T_D8 + i, c, 1);
                        }
                op_name = names[i];
                for (c = 0xc0; c < 0x100; c++)
                        for (s = 0; s < 2 && tables[i][0x100 | c]; s++) {
                                begin(s ? REAL : PM32, F_FPU);
                                b8(0xd8 + i);
                                b8(c);
                                mark(T_D8 + i, c, !s);
                                end_case();
                        }
        }
}

static void mmx_ops(void) {
        int op, c;

        if (!cpu_has_feature(CPU_FEATURE_MMX))
                return; /* the instructions raise #UD, which the interpreter does */
        for (op = 0x60; op < 0x100; op++)
                if (mmx_opcode(op) && recomp_opcodes_0f[0x100 | op]) {
                        if (op >= 0x71 && op <= 0x73)
                                for (c = 0; c < 8; c++) { /* 2, 4 and 6; the others and 73h's 4 do not exist: #UD */
                                        small_imms = 1;
                                        rm_op("PSxx", OP0F(op), c, 1, F_MMX | NO_MEM | EITHER_SIZE);
                                        small_imms = 0;
                                        rm_op("PSxx", OP0F(op), c, 1, F_MMX | NO_MEM | EITHER_SIZE);
                                }
                        else
                                rm_op("MMX", OP0F(op), -1, 0, F_MMX | EITHER_SIZE);
                }
        for (op = 1; op < 0x100 && cpu_has_feature(CPU_FEATURE_3DNOW); op++)
                if (recomp_opcodes_3DNOW[op]) {
                        suffix = op;
                        rm_op("PF 3DNow!", OP0F(0x0f), -1, 0, F_MMX);
                        suffix = 0;
                        mark(T_3DNOW, op, 0);
                }
}

/* A few instructions in a row, which the recompiler joins into one block: what
   it keeps in host registers, writes back late or does not write at all.
   They write to eAX, eCX and eDX only; eBX, eSI and eDI point into the data. */
static void sequence_int(int size32) {
        static const uint8_t pairs[8] = {0x03, 0x0b, 0x13, 0x1b, 0x23, 0x2b, 0x33, 0x3b};
        static const uint8_t shifts[5] = {0, 1, 4, 5, 7};
        int dst = rnd_below(3), byte = rnd_below(3) == 0, other = rnd_below(4) == 0, mem = rnd_below(3) == 0;
        int high = byte ? rnd_below(2) * 4 : 0; /* AH, CH, DH */
        int src = byte ? (int)rnd_below(3) + (int)rnd_below(2) * 4 : (int)rnd_below(8);
        int op32 = size32 ^ other;
        /* [eBX + disp8], [eSI + disp8] in both address sizes */
        int rm = mem ? 0x40 | (rnd_below(2) ? (code32() ? 3 : 7) : (code32() ? 6 : 4)) : 0xc0 | src;
        int disp = (int)rnd_below(64) - 32, kind = rnd_below(12);

        if (other && kind != 9)
                b8(0x66);
        switch (kind) {
        case 0:
        case 1:
        case 2: /* op r, r/m */
                b8(pairs[rnd_below(8)] - byte);
                break;
        case 3: /* op r/m, r */
                b8(pairs[rnd_below(8)] - 2 - byte);
                if (!mem)
                        rm = 0xc0 | high | rnd_below(3);
                break;
        case 4: /* MOV r, r/m */
                b8(0x8b - byte);
                break;
        case 5: /* MOV r/m, r */
                b8(0x89 - byte);
                if (!mem)
                        rm = 0xc0 | high | rnd_below(3);
                break;
        case 6: /* op r, imm8 */
                b8(byte ? 0x80 : 0x83);
                b8(0xc0 | (rnd_below(8) << 3) | dst | high);
                b8(nice_int());
                return;
        case 7: /* a shift by an immediate */
                b8(0xc1 - byte);
                b8(0xc0 | (shifts[rnd_below(5)] << 3) | dst | high);
                b8(rnd_below(8));
                return;
        case 8: /* INC, DEC, NOT, NEG */
                b8((rnd_below(2) ? 0xff : 0xf7) - byte);
                b8(0xc0 | (t.code[t.len - 1] >= 0xfe ? rnd_below(2) : 2 + rnd_below(2)) << 3 | dst | high);
                return;
        case 9: /* PUSH and POP */
                b8(0x50 + rnd_below(8));
                b8(0x58 + dst);
                return;
        case 10: /* MOVZX, MOVSX */
                b8(0x0f);
                b8((rnd_below(2) ? 0xb6 : 0xbe) + !byte);
                high = 0;
                break;
        default: /* MOV r, imm */
                b8(0xb8 + dst);
                if (op32)
                        b32(nice_int());
                else
                        b16(nice_int());
                return;
        }
        b8(rm | ((dst | high) << 3));
        if (mem)
                b8(disp);
}

static void sequence_fpu(void) {
        static const uint8_t mem[][2] = {{0xd9, 0}, {0xd9, 2}, {0xd9, 3}, {0xdd, 0}, {0xdd, 2}, {0xdd, 3}, {0xdb, 0},
                                         {0xdb, 2}, {0xdb, 3}, {0xdf, 0}, {0xdf, 3}, {0xdf, 5}, {0xdf, 7}, {0xd8, 0},
                                         {0xd8, 1}, {0xdc, 4}, {0xdc, 6}, {0xd8, 3}, {0xda, 1}, {0xde, 5}, {0xdd, 7}};
        static const uint8_t reg[][2] = {{0xd9, 0xc0}, {0xd9, 0xc8}, {0xd9, 0xc8}, {0xdd, 0xd0}, {0xdd, 0xd8}, {0xd8, 0xc0},
                                         {0xd8, 0xc8}, {0xdc, 0xe0}, {0xdc, 0xf8}, {0xde, 0xc0}, {0xde, 0xc8}, {0xde, 0xe8},
                                         {0xde, 0xf8}, {0xdd, 0xc0}, {0xd8, 0xd0}, {0xd8, 0xd8}};
        static const uint8_t alone[][2] = {{0xd9, 0xe0}, {0xd9, 0xe1}, {0xd9, 0xe4}, {0xd9, 0xe8}, {0xd9, 0xee}, {0xdf, 0xe0}, {0xda, 0xe9}};
        int c;

        switch (rnd_below(5)) {
        case 0:
        case 1:
                c = rnd_below(sizeof(mem) / 2);
                b8(mem[c][0]);
                b8(0x40 | (mem[c][1] << 3) | (rnd_below(2) ? (code32() ? 3 : 7) : (code32() ? 6 : 4)));
                b8((int)rnd_below(64) - 32);
                break;
        case 2:
        case 3:
                c = rnd_below(sizeof(reg) / 2);
                b8(reg[c][0]);
                b8(reg[c][1] + rnd_below(8));
                break;
        default:
                c = rnd_below(sizeof(alone) / 2);
                b8(alone[c][0]);
                b8(alone[c][1]);
        }
}

static void sequence_mmx(void) {
        static const uint8_t ops[] = {0x6f, 0x6f, 0x7f, 0x6e, 0x7e, 0x60, 0x62, 0x63, 0x67, 0x6b, 0x75, 0x76, 0xd5, 0xdb,
                                      0xdd, 0xdf, 0xe5, 0xeb, 0xef, 0xef, 0xf5, 0xf8, 0xf9, 0xfa, 0xfc, 0xfd, 0xfe, 0xec};
        int op = ops[rnd_below(sizeof(ops))];

        b8(0x0f);
        if (rnd_below(6) == 0) { /* a shift */
                b8(0x71 + rnd_below(2));
                b8(0xc0 | ((1 + rnd_below(3)) << 4) | rnd_below(8));
                b8(rnd_below(20));
                return;
        }
        b8(op);
        if (op == 0x7e)
                b8(0xc0 | (rnd_below(8) << 3) | rnd_below(3));
        else if (rnd_below(3))
                b8(0xc0 | (rnd_below(8) << 3) | rnd_below(8));
        else {
                b8(0x40 | (rnd_below(8) << 3) | (code32() ? 3 : 7));
                b8((int)rnd_below(64) - 32);
        }
}

/* MMX and x87 instructions in one block, and those that empty the registers'
   tags (EMMS, FNINIT): the next MMX instruction marks them all valid again. */
static void mixed_sequences(void) {
        static const uint8_t empty[3][2] = {{0x0f, 0x77}, {0xdb, 0xe3}, {0xdd, 0xc0}}; /* EMMS, FNINIT, FFREE ST(0) */
        static const uint8_t shifts[] = {0xd1, 0xd2, 0xd3, 0xe1, 0xe2, 0xf1, 0xf2, 0xf3}; /* the interpreter runs these */
        int c, n, k;

        if (!hasfpu || !cpu_has_feature(CPU_FEATURE_MMX))
                return;
        op_name = "a sequence, MMX and x87";
        for (c = 0; c < 600; c++) {
                rng = 0x20001u * (c + 1);
                begin(c % MODES, F_FPU | F_MMX | F_NOAF | F_NOLIMIT);
                t.ptrs = 0xc8;
                for (n = 3 + rnd_below(8); n; n--) {
                        k = rnd_below(6);
                        if (k < 2) {
                                k = rnd_below(3);
                                b8(empty[k][0]);
                                b8(empty[k][1]);
                        } else if (k == 2)
                                sequence_fpu();
                        else if (k == 3 && rnd_below(2)) {
                                b8(0x0f);
                                b8(shifts[rnd_below(sizeof(shifts))]);
                                b8(0xc0 | rnd_below(64));
                        }
                        else
                                sequence_mmx();
                }
                end_case();
        }
}

/* The instructions that load TOP from memory or reset it, with x87 instructions
   after them in the block: TOP is another one in each pass. */
static void top_sequences(void) {
        static const uint8_t load[3][2] = {{0xd9, 4}, {0xdd, 4}, {0xdd, 6}}; /* FLDENV, FRSTOR, FNSAVE */
        static const uint8_t after[4][2] = {{0xd9, 0xc1}, {0xd9, 0xca}, {0xdd, 0xd3}, {0xd9, 0xe0}}; /* FLD ST(1), FXCH ST(2), FST ST(3), FCHS */
        int c, k;

        if (!hasfpu)
                return;
        for (c = 0; c < 3 * 4 * MODES; c++) {
                op_name = "a sequence, FLDENV, FRSTOR or FNSAVE and x87";
                rng = 0x30001u * (c + 1);
                begin(c % MODES, F_FPU | F_NOAF | F_NOLIMIT);
                t.ptrs = 0xc8;
                k = c / MODES;
                b8(0xd9); /* FLD1 */
                b8(0xe8);
                b8(load[k % 3][0]);
                b8(0x40 | (load[k % 3][1] << 3) | (code32() ? 3 : 7));
                b8(0);
                b8(after[k / 3][0]);
                b8(after[k / 3][1]);
                end_case();
        }
}

/* Every 0F opcode, those the CPU does not have too: the interpreter raises
   #UD. NOPs after it, whatever it takes of them. Not those that change the
   system's state, give another result each time or go elsewhere, nor those
   that write where a register that is no pointer says. */
static void whole_0f_map(void) {
        int op, mem, mode, c;

        for (op = 0; op < 0x100; op++) {
                if (op <= 0x01 || (op >= 0x05 && op <= 0x09) || (op >= 0x20 && op <= 0x27) || (op >= 0x30 && op <= 0x3f) ||
                    (op >= 0x80 && op <= 0x8f) || (op >= 0xa0 && op <= 0xa2) || (op >= 0xa8 && op <= 0xaa) || op == 0xb2 ||
                    op == 0xb4 || op == 0xb5 || op == 0xcc)
                        continue;
                for (mem = 0; mem < 2; mem++)
                        for (mode = PM32; mode <= REAL; mode += REAL - PM32) {
                                if (op == 0x0f && cpu_has_feature(CPU_FEATURE_3DNOW)) /* mmx_ops() has them */
                                        continue;
                                if (!mem && op == 0xf7) /* MASKMOVQ of later CPUs */
                                        continue;
                                if (mem && (op == 0xa3 || op == 0xab || op == 0xb3 || op == 0xbb)) /* a bit anywhere */
                                        continue;
                                op_name = "the 0F map";
                                rng = 0x40001u * (op + 1);
                                begin(mode, F_NOBLOCK | F_NOAF | F_NOLIMIT | (hasfpu ? F_MMX : 0));
                                t.ptrs = 0xc8;
                                b8(0x0f);
                                b8(op);
                                if (mem)
                                        b8(code32() ? 0x03 : 0x07); /* (%ebx), (%bx) */
                                b8(0xf8); /* %eax, and CLC after one without a ModRM */
                                for (c = 0; c < 5; c++)
                                        b8(0x90);
                                end_case();
                        }
        }
}

/* Every x87 opcode with a register, the undefined ones too */
static void whole_x87_map(void) {
        int op, modrm;

        for (op = 0xd8; op <= 0xdf; op++)
                for (modrm = 0xc0; modrm < 0x100; modrm++) {
                        op_name = "the x87 map";
                        rng = 0x50001u * (((op - 0xd8) << 8) + modrm);
                        begin(modrm & 1 ? PM32 : REAL, F_NOBLOCK | F_FPU | F_NOAF | F_NOLIMIT);
                        t.ptrs = 0xc8;
                        b8(op);
                        b8(modrm);
                        b8(0x90);
                        end_case();
                }
}

#define SEQUENCES 3000
static void sequences(void) {
        static const char *const names[3] = {"a sequence", "a sequence, x87", "a sequence, MMX"};
        int c, n, kind;

        for (c = 0; c < SEQUENCES; c++) {
                kind = c % 4 == 2 && hasfpu ? 1 : c % 4 == 3 && cpu_has_feature(CPU_FEATURE_MMX) ? 2 : 0;
                op_name = names[kind];
                rng = 0x10001u * (c + 1);
                begin(c / 4 % MODES, kind == 1 ? F_FPU | F_NOAF | F_NOLIMIT : kind == 2 ? F_MMX | F_NOAF | F_NOLIMIT : F_NOAF | F_NOLIMIT);
                t.ptrs = 0xc8;
                for (n = 3 + rnd_below(10); n; n--) {
                        if (kind == 1 && rnd_below(4))
                                sequence_fpu();
                        else if (kind == 2 && rnd_below(4))
                                sequence_mmx();
                        else
                                sequence_int(code32());
                }
                end_case();
        }
}

int test_ops(void (*exec)(int cycs), int dynarec, int only) {
        int missing, c;

        core_exec = exec;
        core_dynarec = dynarec;
#ifdef TEST_WITH_HARDWARE
        on_hardware = exec == hw_exec;
#endif
        only_case = only;
        code_at = CODE;
        rng = 1;
        for (c = 0; c < POOL_BYTES / 4; c++) {
                pools[0][c] = rnd();
                pools[1][c] = c & 1 ? 0x40000000 | (rnd() & 0x80ffffff) : rnd();
                pools[2][c] = 0x3f000000 | (rnd() & 0x80dfdfdf); /* no NaN, misaligned either */
        }
        for (c = 0; c < POOL_BYTES / 4; c += 16) {
                double d = nice_double(); /* zeros, infinities and NaNs too */

                memcpy(&pools[1][c], &d, 8);
        }
        set_up();
        alu_ops();
        mov_ops();
        misc_ops();
        stack_ops();
        jump_ops();
        condition_ops();
        if (hasfpu)
                fpu_ops();
        mmx_ops();
        sequences();
        mixed_sequences();
        top_sequences();
        whole_0f_map();
        whole_x87_map();
        missing = only ? 0 : check_tables();
        if (on_hardware)
                printf("only the chip checks a segment in %d runs; EFLAGS.RF differs in %d frames, a page fault's W/R bit in %d, an x87 stack fault in %d\n",
                       known_limits, known_rf, known_rmw, known_stack);
        if (failures || missing || not_recompiled) {
                printf("%d of %d cases differ, %d did not run recompiled, %d instructions have no case\n", failures, case_nr,
                       not_recompiled, missing);
                return 1;
        }
        printf("ok: %d cases\n", case_nr);
        return 0;
}
