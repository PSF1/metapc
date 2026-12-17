/*
  Tests for the 8088/8086 CPU core.

  Each test case is a program built from a seed: the whole 1 MB address space
  is filled with randomly generated (mostly valid) 8088 instructions, the
  registers, segments, flags and interrupt vectors are randomised, and the
  core is run for a fixed number of execx86() calls of random length.

  Everything the outside world can observe is folded into a 64-bit FNV-1a
  hash: the register file, flags, IP, the cycle counter after each call, the
  instruction counter, every memory access that goes through readmembl() and
  friends, every port access, every timer and PIC interaction, and the
  contents of RAM at the end. Two cores that behave the same give the same
  hash for every test case.

  Usage:
    test-808x golden FIRST COUNT          print "index hash" for each case
    test-808x check GOLDEN [--core NAME]  compare every case with a golden file
    test-808x diff FIRST COUNT            run each case on the C core and the
                                          C plugin (plugins/cpu/808x) and report
                                          where they part
    test-808x plugins DIR                 the CPU plugin API tests
                                          (test_plugins.c)

  The core is "c" (src/cpu/808x.c, built in) or "plugin" (plugins/cpu/808x,
  compiled with TinyCC; TEST_808X_PLUGIN names another copy of it).
    test-808x trace INDEX [--core NAME]   print the state after every step
    test-808x bench INDEX [--core NAME]   measure the speed of a core
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x87.h"
#include "x87_timings.h"
#include "mem.h"
#include "timer.h"
#include "nmi.h"

#include "test_808x.h"
#include "cpu808x.h"
#ifdef TEST_WITH_TINYCC
#include "c-plugins.h"
int test_plugins(const char *dir);
#endif

#define STEPS 2500

extern int is8086;
extern int nmi;
extern int ins;
extern uint64_t xt_cpu_multi;
extern int tempc;
extern uint32_t oldss, easeg, rmdat;
extern uint32_t x87_pc_off, x87_op_off;
extern uint16_t x87_pc_seg, x87_op_seg;
void makeznptable();
void makemod1table();

/* ---- Hashing ---- */

static uint64_t hash;

void test_hash_bytes(const void *p, size_t n) {
        const uint8_t *b = p;
        while (n--) {
                hash ^= *b++;
                hash *= 0x100000001b3ull;
        }
}

static void hash_u32(uint32_t v) { test_hash_bytes(&v, sizeof(v)); }

static void hash_state() {
        int c;

        for (c = 0; c < 8; c++)
                hash_u32(cpu_state.regs[c].w);
        hash_u32(cpu_state.seg_cs.seg);
        hash_u32(cpu_state.seg_cs.base);
        hash_u32(cpu_state.seg_ds.seg);
        hash_u32(cpu_state.seg_ds.base);
        hash_u32(cpu_state.seg_es.seg);
        hash_u32(cpu_state.seg_es.base);
        hash_u32(cpu_state.seg_ss.seg);
        hash_u32(cpu_state.seg_ss.base);
        hash_u32(cpu_state.pc);
        hash_u32(cpu_state.flags);
        hash_u32(cpu_state.ssegs);
        hash_u32(cycles);
        hash_u32(ins);
        hash_u32(nmi);
        hash_u32(nmi_enable);
        hash_u32(pic.pend);
        hash_u32((uint32_t)tsc);
        hash_u32((uint32_t)(tsc >> 32));
        hash_u32(timer_target);
        hash_u32(cpu_state.TOP);
        hash_u32(cpu_state.npxs);
        test_hash_bytes(cpu_state.ST, sizeof(cpu_state.ST));
}

/* ---- Program generator ---- */

static uint32_t gen_seed;

static uint32_t rnd() {
        uint32_t x = gen_seed;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        gen_seed = x;
        return x;
}

static const uint8_t modrm_ops[] = {0x00, 0x01, 0x02, 0x03, 0x08, 0x09, 0x0a, 0x0b, 0x10, 0x11, 0x12, 0x13, 0x18, 0x19,
                                    0x1a, 0x1b, 0x20, 0x21, 0x22, 0x23, 0x28, 0x29, 0x2a, 0x2b, 0x30, 0x31, 0x32, 0x33,
                                    0x38, 0x39, 0x3a, 0x3b, 0x80, 0x81, 0x82, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88, 0x89,
                                    0x8a, 0x8b, 0x8c, 0x8d, 0x8e, 0x8f, 0xc4, 0xc5, 0xc6, 0xc7, 0xd0, 0xd1, 0xd2, 0xd3,
                                    0xf6, 0xf7, 0xfe, 0xff, 0xd8, 0xd9, 0xda, 0xdb, 0xdc, 0xdd, 0xde, 0xdf};
static const uint8_t imm8_ops[] = {0x04, 0x0c, 0x14, 0x1c, 0x24, 0x2c, 0x34, 0x3c, 0xa8, 0xb0, 0xb1, 0xb2,
                                   0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xd4, 0xd5, 0xe4, 0xe5, 0xe6, 0xe7, 0xcd};
static const uint8_t imm16_ops[] = {0x05, 0x0d, 0x15, 0x1d, 0x25, 0x2d, 0x35, 0x3d, 0xa9, 0xb8,
                                    0xb9, 0xba, 0xbb, 0xbc, 0xbd, 0xbe, 0xbf, 0xa0, 0xa1, 0xa2, 0xa3};
static const uint8_t single_ops[] = {0x06, 0x07, 0x0e, 0x0f, 0x16, 0x17, 0x1e, 0x1f, 0x27, 0x2f, 0x37, 0x3f, 0x40,
                                     0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b, 0x4c, 0x4d,
                                     0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a,
                                     0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x90, 0x91, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97,
                                     0x98, 0x99, 0x9b, 0x9c, 0x9d, 0x9e, 0x9f, 0xa4, 0xa5, 0xa6, 0xa7, 0xaa, 0xab,
                                     0xac, 0xad, 0xae, 0xaf, 0xc3, 0xc1, 0xcb, 0xc9, 0xcc, 0xcf, 0xd6, 0xd7, 0xec,
                                     0xed, 0xee, 0xef, 0xf0, 0xf1, 0xf5, 0xf8, 0xf9, 0xfa, 0xfb, 0xfc, 0xfd};
static const uint8_t rel8_ops[] = {0x70, 0x71, 0x72, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x7b,
                                   0x7c, 0x7d, 0x7e, 0x7f, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67,
                                   0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6f, 0xe0, 0xe1, 0xe2, 0xe3, 0xeb};
static const uint8_t string_ops[] = {0xa4, 0xa5, 0xa6, 0xa7, 0xaa, 0xab, 0xac, 0xad, 0xae, 0xaf, 0x6e, 0x08, 0x90};
static const uint8_t seg_prefixes[] = {0x26, 0x2e, 0x36, 0x3e};

#define PICK(a) (a[rnd() % sizeof(a)])

static int gen_modrm(uint8_t *p, uint8_t op) {
        uint8_t modrm = rnd();
        int mod = modrm >> 6, rm = modrm & 7, reg = (modrm >> 3) & 7;
        int n = 0;

        p[n++] = modrm;
        if (mod == 1)
                p[n++] = rnd();
        else if (mod == 2 || (mod == 0 && rm == 6)) {
                p[n++] = rnd();
                p[n++] = rnd();
        }
        switch (op) {
        case 0x80:
        case 0x82:
        case 0x83:
        case 0xc6:
                p[n++] = rnd();
                break;
        case 0x81:
        case 0xc7:
                p[n++] = rnd();
                p[n++] = rnd();
                break;
        case 0xf6:
                if (reg < 2)
                        p[n++] = rnd();
                break;
        case 0xf7:
                if (reg < 2) {
                        p[n++] = rnd();
                        p[n++] = rnd();
                }
                break;
        }
        return n;
}

/* Write one instruction at p, return its length (at most 16 bytes). */
static int gen_insn(uint8_t *p, int depth) {
        uint32_t r = rnd() % 100;
        int n = 0;
        uint8_t op;

        if (r < 40) {
                op = PICK(modrm_ops);
                p[n++] = op;
                n += gen_modrm(&p[n], op);
        } else if (r < 52) {
                p[n++] = PICK(imm8_ops);
                p[n++] = rnd();
        } else if (r < 60) {
                p[n++] = PICK(imm16_ops);
                p[n++] = rnd();
                p[n++] = rnd();
        } else if (r < 76) {
                p[n++] = PICK(single_ops);
        } else if (r < 86) {
                p[n++] = PICK(rel8_ops);
                /* Mostly short hops, so loops actually happen. */
                p[n++] = (rnd() & 1) ? (uint8_t)(rnd() % 32 - 16) : rnd();
        } else if (r < 89) {
                op = rnd() % 6;
                if (op < 2) { /* CALL/JMP rel16 */
                        p[n++] = op ? 0xe9 : 0xe8;
                        p[n++] = rnd();
                        p[n++] = rnd() & 0x0f;
                } else if (op < 4) { /* CALL/JMP far */
                        p[n++] = (op == 2) ? 0x9a : 0xea;
                        p[n++] = rnd();
                        p[n++] = rnd();
                        p[n++] = rnd();
                        p[n++] = rnd();
                } else { /* RET imm16 / RETF imm16 */
                        p[n++] = PICK(((const uint8_t[]){0xc2, 0xc0, 0xca, 0xc8}));
                        p[n++] = rnd() & 0x0f;
                        p[n++] = 0;
                }
        } else if (r < 92 && depth == 0) {
                p[n++] = PICK(seg_prefixes);
                n += gen_insn(&p[n], 1);
        } else if (r < 97) {
                /* MOV CX,small ; [seg] REP string-op */
                p[n++] = 0xb9;
                p[n++] = rnd() % 24;
                p[n++] = (rnd() % 16 == 0) ? 1 : 0;
                p[n++] = (rnd() & 1) ? 0xf3 : 0xf2;
                if (rnd() % 4 == 0)
                        p[n++] = PICK(seg_prefixes);
                p[n++] = PICK(string_ops);
        } else {
                /* Anything at all, HLT made rarer as it can stall a case */
                op = rnd();
                if (op == 0xf4 && (rnd() % 4))
                        op = 0x90;
                p[n++] = op;
        }
        return n;
}

static const uint64_t cpu_multis[4] = {
        3ull << 32,                                                 /* 4.77 MHz */
        2ull << 32,                                                 /* 7.16 MHz */
        (uint64_t)((14318184.0 * 4294967296.0) / 8000000.0),       /* 8 MHz */
        (uint64_t)((14318184.0 * 4294967296.0) / 10000000.0),      /* 10 MHz */
};

static void setup_case(int index) {
        uint32_t a;
        int c;

        gen_seed = 0x9e3779b9u ^ (uint32_t)(index * 0x6c8e9cf5u + 1);
        for (c = 0; c < 8; c++)
                rnd();

        test_mem_init();
        a = 0;
        while (a < 0x100000) {
                if (rnd() % 64 == 0) { /* a patch of plain noise */
                        int len = rnd() % 32;
                        while (len-- && a < 0x100000)
                                ram[a++] = rnd();
                } else {
                        uint8_t buf[32];
                        int len = gen_insn(buf, 0), i;
                        for (i = 0; i < len && a < 0x100000; i++)
                                ram[a++] = buf[i];
                }
        }
        /* Interrupt vectors point at random places, all of which hold code. */
        for (c = 0; c < 0x400; c++)
                ram[c] = rnd();

        /* Every case starts from what a fresh process has. */
        memset(&cpu_state, 0, sizeof(cpu_state));
        tempc = 0;
        oldss = easeg = rmdat = 0;
        x87_pc_off = x87_op_off = 0;
        x87_pc_seg = x87_op_seg = 0;
        for (c = 0; c < 8; c++)
                cpu_state.regs[c].l = rnd() & 0xffff;
        if (rnd() & 1)
                cpu_state.regs[1].w &= 0x1f; /* small CX for the string loops */
        loadseg(rnd(), &cpu_state.seg_ds);
        loadseg(rnd(), &cpu_state.seg_es);
        loadseg(rnd(), &cpu_state.seg_ss);
        loadcs(rnd());
        /* Start in the traced (non-lookup) region every other case. */
        if (index & 2)
                loadcs(0xa000 + (rnd() % 0x5000));
        cpu_state.pc = rnd() & 0xffff;
        cpu_state.flags = (rnd() & 0x0ed5) | 2;
        if (rnd() % 10 == 0)
                cpu_state.flags |= T_FLAG;
        cycles = 0;

        is8086 = index & 1;
        hasfpu = (index >> 2) & 1;
        x87_timings = x87_timings_8087;
        cpu_state.npxc = 0x37f;
        cpu_state.npxs = 0;
        cpu_state.TOP = 0;
        for (c = 0; c < 8; c++)
                cpu_state.tag[c] = 3;
        xt_cpu_multi = cpu_multis[(index >> 3) & 3];

        pic.pend = 0;
        pic.mask = (rnd() & 1) ? 0 : rnd();
        nmi = 0;
        nmi_enable = 1;
        nmi_mask = (index % 5) == 0;
        tsc = rnd();
        timer_target = (uint32_t)tsc + 64;
        ins = 0;

        test_env.rng = rnd() | 1;
        test_env.io_count = 0;
        test_env.allow_nmi = nmi_mask;
}

/* ---- Running ---- */

typedef void (*exec_fn_t)(int cycs);

static void exec_c(int cycs) { execx86(cycs); }

#ifdef TEST_WITH_TINYCC
static void exec_plugin(int cycs) {
        /* MetaPC would quietly run the built-in core if the plugin did not
           compile, which would make the plugin look right. */
        if (!c_cpu_ready()) {
                fprintf(stderr, "no C plugin runs the 8088\n");
                exit(1);
        }
        c_cpu_exec(cycs);
}
#endif

static exec_fn_t core_by_name(const char *name) {
        if (!strcmp(name, "c"))
                return exec_c;
#ifdef TEST_WITH_TINYCC
        if (!strcmp(name, "plugin"))
                return exec_plugin;
#endif
        fprintf(stderr, "unknown core '%s'\n", name);
        exit(2);
}

static void print_state(int step) {
        printf("%5d AX=%04X BX=%04X CX=%04X DX=%04X SP=%04X BP=%04X SI=%04X DI=%04X CS=%04X DS=%04X ES=%04X SS=%04X "
               "IP=%04X F=%04X cyc=%d ins=%d\n",
               step, AX, BX, CX, DX, SP, BP, SI, DI, CS, DS, ES, SS, cpu_state.pc, cpu_state.flags, cycles, ins);
}

/* Run one case; if step_hashes is given, store the running hash after each step. */
static uint64_t run_case(int index, exec_fn_t exec, uint64_t *step_hashes) {
        int step;

        setup_case(index);
        cpu808x_reset_internal();
        hash = 0xcbf29ce484222325ull;
        for (step = 0; step < STEPS; step++) {
                exec(1 + rnd() % 64);
                hash_state();
                if (test_env.verbose)
                        print_state(step);
                if (step_hashes)
                        step_hashes[step] = hash;
        }
        test_hash_bytes(ram, 0x100000);
        return hash;
}

static void usage() {
        fprintf(stderr, "usage: test-808x golden FIRST COUNT\n"
                        "       test-808x check GOLDEN [--core c|plugin]\n"
                        "       test-808x diff FIRST COUNT\n"
                        "       test-808x trace INDEX [--core c|plugin]\n"
                        "       test-808x plugins DIR\n");
        exit(2);
}

static const char *core_arg(int argc, char **argv, int from) {
        int c;
        for (c = from; c < argc - 1; c++)
                if (!strcmp(argv[c], "--core"))
                        return argv[c + 1];
        return "c";
}

int main(int argc, char **argv) {
        if (argc < 3)
                usage();

        /* Tables the core builds on reset. */
        makeznptable();
        makemod1table();

#ifdef TEST_WITH_TINYCC
        {
                /* TEST_808X_PLUGIN points the tests at another copy of the plugin. */
                const char *plugin = getenv("TEST_808X_PLUGIN");
                if (!plugin || !*plugin)
                        plugin = TEST_C_PLUGIN_DIR "/808x";
                c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
                c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
                test_env.verbose = 1; /* show why loading fails, if it does */
                if (c_plugins_load_dir(plugin)) {
                        fprintf(stderr, "cannot load the 808x C plugin from %s\n", plugin);
                        return 2;
                }
                test_env.verbose = 0;
        }
#endif

#ifdef TEST_WITH_TINYCC
        if (!strcmp(argv[1], "plugins"))
                return test_plugins(argv[2]);
#endif
        if (!strcmp(argv[1], "golden") && argc >= 4) {
                int first = atoi(argv[2]), count = atoi(argv[3]), c;
                for (c = first; c < first + count; c++)
                        printf("%d %016llx\n", c, (unsigned long long)run_case(c, exec_c, NULL));
                return 0;
        }
        if (!strcmp(argv[1], "check")) {
                exec_fn_t exec = core_by_name(core_arg(argc, argv, 3));
                FILE *f = fopen(argv[2], "r");
                int index, total = 0, failed = 0, skipped = 0;
                unsigned long long want;

                if (!f) {
                        fprintf(stderr, "cannot open %s\n", argv[2]);
                        return 2;
                }
                while (fscanf(f, "%d %llx", &index, &want) == 2) {
                        uint64_t got;
#if !defined(__i386__) && !defined(__x86_64__) && !defined(_M_IX86) && !defined(_M_X64)
                        /*The 8087 is emulated with the host's floating point, and the
                          golden file was recorded on x86 (80-bit long double). On other
                          hosts the cases with an FPU (bit 2 of the index, see run_case())
                          give other results; "diff" still checks them, plugin against C.*/
                        if ((index >> 2) & 1) {
                                skipped++;
                                continue;
                        }
#endif
                        got = run_case(index, exec, NULL);
                        total++;
                        if (got != want) {
                                failed++;
                                printf("case %d: hash %016llx, expected %016llx\n", index, (unsigned long long)got, want);
                        }
                }
                fclose(f);
                printf("%d of %d cases match\n", total - failed, total);
                if (skipped)
                        printf("%d cases with an FPU skipped: the golden file is from an x86 host\n", skipped);
                return (failed || !total) ? 1 : 0;
        }
        if (!strcmp(argv[1], "bench")) {
                /* Emulated cycles per second of host time, in slices the size
                   the emulator uses (1/100 s of a 4.77 MHz 8088). */
                exec_fn_t exec = core_by_name(core_arg(argc, argv, 3));
                int index = atoi(argv[2]), slice;
                long long emulated = 0;
                clock_t start;
                double secs;

                setup_case(index);
                cpu808x_reset_internal();
                hash = 0xcbf29ce484222325ull;
                start = clock();
                for (slice = 0; slice < 2000; slice++) {
                        exec(47727);
                        emulated += 47727;
                }
                secs = (double)(clock() - start) / CLOCKS_PER_SEC;
                printf("%.1f emulated MHz (%.1fx a 4.77 MHz 8088), %d instructions\n", emulated / secs / 1e6,
                       emulated / secs / 4772728.0, ins);
                return 0;
        }
        if (!strcmp(argv[1], "trace")) {
                exec_fn_t exec = core_by_name(core_arg(argc, argv, 3));
                test_env.verbose = 1;
                printf("hash %016llx\n", (unsigned long long)run_case(atoi(argv[2]), exec, NULL));
                return 0;
        }
#ifdef TEST_WITH_TINYCC
        if (!strcmp(argv[1], "diff") && argc >= 4) {
                int first = atoi(argv[2]), count = atoi(argv[3]), c, failed = 0;
                static uint64_t hc[STEPS], hl[STEPS];

                for (c = first; c < first + count; c++) {
                        uint64_t a = run_case(c, exec_c, hc);
                        uint64_t b = run_case(c, exec_plugin, hl);
                        if (a != b) {
                                int step = 0;
                                while (step < STEPS && hc[step] == hl[step])
                                        step++;
                                failed++;
                                if (step < STEPS)
                                        printf("case %d: cores differ from step %d\n", c, step);
                                else
                                        printf("case %d: cores differ only in final RAM\n", c);
                        }
                }
                printf("%d of %d cases match\n", count - failed, count);
                return failed ? 1 : 0;
        }
#endif
        usage();
        return 2;
}
