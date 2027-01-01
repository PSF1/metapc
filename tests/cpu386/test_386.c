/*
  Tests for the 386-and-later CPU core, run as in the emulator: a K6-2+
  (or another model) set up by cpu_set(), MetaPC's memory code, the
  interpreter or the dynarec.

  A test boots one of the programs in programs.S into 32-bit protected mode
  and runs it for a number of slices of emulated time, as runpc() does.
  "bench" reports how fast the host runs it; "hash" prints a hash of the
  state the program leaves (registers, flags, cycle count, the data it
  wrote, the port accesses).
*/
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "model.h"
#include "codegen.h"
#include "cpu_irq.h"
#include "nmi.h"
#include "x86_flags.h"
#include "cpu_plugins.h"

#ifdef TEST_WITH_ZLIB
#include "moo.h"
#endif
#include "test_386.h"
#include "test_hardware.h"
#include "programs.h"
#ifdef TEST_WITH_TINYCC
#include "c-plugins.h"
#endif

void exec386_dynarec(int cycs);
void exec386(int cycs);
void resetx86();
void loadcs(uint16_t seg);
extern int cpu_use_dynarec;

int test_verbose;

/* ---- Trace hash (FNV-1a, 64-bit) ---- */

static uint64_t hash_state;

void test_hash_bytes(const void *p, size_t n) {
        const uint8_t *b = p;
        while (n--) {
                hash_state ^= *b++;
                hash_state *= 0x100000001b3ull;
        }
}

void test_hash_event(int kind, uint32_t a, uint32_t b) {
        uint32_t words[3] = {(uint32_t)kind, a, b};
        test_hash_bytes(words, sizeof(words));
}

/* ---- The machine ---- */

#define DATA_START 0x100000
#define DATA_END 0x160000

static MODEL test_model = {"Test machine", 0, "test", {{"", NULL}, {"", NULL}, {"", NULL}}, 0, 1, 64, 1};

static int find_cpu(CPU *table, const char *name) {
        int c;
        for (c = 0; table[c].cpu_type != -1; c++)
                if (!strcmp(table[c].name, name))
                        return c;
        fprintf(stderr, "no CPU model '%s'\n", name);
        exit(2);
}

static uint32_t entry_of(const char *workload) {
        if (!strcmp(workload, "int"))
                return WORK_ADDR + WORK_INT;
        if (!strcmp(workload, "branch"))
                return WORK_ADDR + WORK_BRANCH;
        if (!strcmp(workload, "string"))
                return WORK_ADDR + WORK_STRING;
        fprintf(stderr, "unknown workload '%s'\n", workload);
        exit(2);
}

/* cpu_spec is a model of the K6-2 table (K6_SS7), or TABLE:MODEL for a model
   of another CPU table (cpu_plugins.c names them: i386DX:i386DX/25,
   Pentium:Pentium 75, ...); fpu the FPU's internal name, as in a
   configuration ("none" picks the CPU's first, its built-in one if it has
   one). */
void test_machine_init(const char *cpu_spec, const char *fpu) {
        static int mem_ready, codegen_ready;
        const char *colon = strchr(cpu_spec, ':');
        CPU *table = cpus_K6_SS7;

        if (colon) {
                char name[64];

                snprintf(name, sizeof(name), "%.*s", (int)(colon - cpu_spec), cpu_spec);
                table = cpu_table_get(name);
                if (!table) {
                        fprintf(stderr, "no CPU table '%s'\n", name);
                        exit(2);
                }
                cpu_spec = colon + 1;
        }
        test_model.cpu[0].cpus = table;
        models[0] = &test_model;
        model = 0;
        cpu_manufacturer = 0;
        cpu = find_cpu(table, cpu_spec);
        mem_size = 16384;
        if (!mem_ready) {
                mem_init();
                mem_ready = 1;
        }
        mem_alloc();
        /* the CPU's FPU, as the emulator picks it (pc.c) from the configuration:
           with "none", built in for the K6-2 */
        fpu_type = fpu_get_type(model, cpu_manufacturer, cpu, fpu);
        cpu_set();
        /* once, as the emulator does: it allocates the code cache (120 MB) and never frees it */
        if (!codegen_ready) {
                codegen_init();
                codegen_ready = 1;
        }
}

void test_boot(uint32_t entry) {
        uint32_t c, x = 12345;

        mem_alloc(); /* fresh RAM: every run starts from the same state */
        test_io_reset();
        resetx86();
        /* resetx86() leaves the GDTR, LDTR and TR as the last run left them
           (LTR, LLDT): set them as a reset does, base 0 and limit 0xffff */
        memset(&gdt, 0, sizeof(gdt));
        memset(&ldt, 0, sizeof(ldt));
        memset(&tr, 0, sizeof(tr));
        gdt.limit = ldt.limit = tr.limit = 0xffff;
        /* resetx86() leaves the lazy flags as they were: start every run alike */
        cpu_state.flags_op = 0;
        cpu_state.abrt = 0; /* a run cut short may leave an exception pending */
        cpu_state.flags_res = cpu_state.flags_op1 = cpu_state.flags_op2 = 0;
        /* and the FPU registers too */
        memset(cpu_state.ST, 0, sizeof(cpu_state.ST));
        memset(cpu_state.MM, 0, sizeof(cpu_state.MM));
        memset(cpu_state.MM_w4, 0, sizeof(cpu_state.MM_w4));
        memset(cpu_state.tag, 0, sizeof(cpu_state.tag));
        cpu_state.TOP = 0;
        cpu_state.npxs = 0;
        cpu_state.npxc = 0x37f;
        cpu_state.ismmx = 0;
        /* the interpreter ends a slice once a timer is due, and the tests have
           none: the last run may have left it far below 0 */
        cycles = 0;
        memcpy(&ram[BOOT_ADDR], boot_bin, sizeof(boot_bin));
        memcpy(&ram[WORK_ADDR], work_bin, sizeof(work_bin));
        c = entry;
        memcpy(&ram[BOOT_ADDR + BOOT_WORKLOAD_PTR], &c, 4);
        for (c = DATA_START; c < DATA_END; c++) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                ram[c] = x;
        }
        loadcs(0);
        cpu_state.pc = BOOT_ADDR;
        flushmmucache();
}

/* the real mode data segments, 0x2000 to 0x3fff */
static void fill_rm_data(void) {
        uint32_t c, x = 54321;

        for (c = 0x20000; c < 0x40000; c++) {
                x ^= x << 13;
                x ^= x >> 17;
                x ^= x << 5;
                ram[c] = x;
        }
}

void test_boot_v86(void) {
        test_boot(TEST_V86_ENTRY);
        fill_rm_data();
}

void test_boot_real(void) {
        test_boot(0);
        fill_rm_data();
        loadcs(TEST_RM_CS);
        cpu_state.pc = 0x0100;
        loadseg(0x9000, &cpu_state.seg_ss);
        ESP = 0xe000;
        flushmmucache();
}

typedef void (*exec_fn_t)(int cycs);

#ifdef TEST_WITH_TINYCC
static void exec_c(int cycs) {
        if (!c_cpu_ready()) {
                fprintf(stderr, "no C plugin core runs this CPU, or it did not compile\n");
                exit(1);
        }
        c_cpu_exec(cycs);
}

/* Load the C plugin in dir (--cplugin, or TEST_386_CPLUGIN), with the SDK
   and TinyCC's files of this build. */
static void load_c_plugin(const char *dirs) {
        char list[2048], *dir, *next;

        test_verbose = 1; /* show why loading fails, if it does */
        c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
        c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
        if (!dirs) {
                fprintf(stderr, "give the C plugin's directory with --cplugin DIR\n");
                exit(2);
        }
        /* DIR,DIR...: a plugin and the plugins it is built on (base =); not
           strtok(), which the loader uses too */
        snprintf(list, sizeof(list), "%s", dirs);
        for (dir = list; dir; dir = next) {
                next = strchr(dir, ',');
                if (next)
                        *next++ = 0;
                if (c_plugins_load_dir(dir)) {
                        fprintf(stderr, "cannot load the C plugin in %s\n", dir);
                        exit(2);
                }
        }
        test_verbose = getenv("TEST_VERBOSE") != NULL;
}
#endif

static exec_fn_t core_by_name(const char *name) {
#ifdef TEST_WITH_TINYCC
        if (!strcmp(name, "c")) {
                cpu_use_dynarec = 1;
                return exec_c;
        }
        /* the plugin with the "Dynamic recompiler" box off: it interprets */
        if (!strcmp(name, "c-interp")) {
                cpu_use_dynarec = 0;
                return exec_c;
        }
#endif
        if (!strcmp(name, "dynarec")) {
                cpu_use_dynarec = 1;
                return exec386_dynarec;
        }
        if (!strcmp(name, "interp")) {
                cpu_use_dynarec = 0;
                return exec386;
        }
#ifdef TEST_WITH_HARDWARE
        /* the host's CPU, in a virtual machine */
        if (!strcmp(name, "hardware")) {
                if (hw_init())
                        exit(77);
                cpu_use_dynarec = 0;
                return hw_exec;
        }
#endif
        fprintf(stderr, "unknown core '%s'\n", name);
        exit(2);
}

static double now(void) {
        struct timespec ts;
        timespec_get(&ts, TIME_UTC);
        return ts.tv_sec + ts.tv_nsec * 1e-9;
}

static uint64_t state_hash(void) {
        int c;

        test_hash_bytes(cpu_state.regs, sizeof(cpu_state.regs));
        test_hash_bytes(&cpu_state.flags, sizeof(cpu_state.flags));
        test_hash_bytes(&cpu_state.pc, sizeof(cpu_state.pc));
        test_hash_bytes(&tsc, sizeof(tsc));
        for (c = DATA_START; c < DATA_END; c++)
                test_hash_bytes(&ram[c], 1);
        return hash_state;
}

/* Code at physical addresses past the end of RAM (issue #6): bytes the bus
   reads as 0xff, with no page_t to track them. pages[] has entries past the
   end of RAM (mem_alloc() makes 384 KB more), but their masks point past the
   ends of byte_dirty_mask and byte_code_present_mask, and after them is
   whatever the host put there: a dynarec that looks the code up in them
   crashes or not depending on the host's addresses. Here every page_t past
   the end of RAM, and 64 more, are zeros, so that reading one crashes every
   time (a NULL mask), and the test checks that none was written. Two runs:
   one starts at the first byte past RAM, the other loops on a block in the
   last bytes of RAM that ends past it: a JMP rel32 whose last 3 bytes are
   past RAM (0xffffff, so the jump goes back 9 bytes, to the first NOP); the
   block is marked, then compiled, then run. */
static int outside_ram(exec_fn_t exec, int slice) {
        static const uint8_t cross[] = {0x90, 0x90, 0x90, 0x90, 0xe9, 0xf7};
        uint32_t end = mem_size * 1024;
        int ram_pages = end >> 12, all_pages = (((mem_size + 384) * 1024) >> 12) + 64;
        int run, c, written = 0;

        for (run = 0; run < 2; run++) {
                page_t *guarded = calloc(all_pages, sizeof(page_t));
                const uint8_t *b;

                test_boot(run ? end - sizeof(cross) : end);
                if (run)
                        memcpy(&ram[end - sizeof(cross)], cross, sizeof(cross));
                memcpy(guarded, pages, ram_pages * sizeof(page_t));
                free(pages);
                pages = guarded;
                flushmmucache();
                for (c = 0; c < 4; c++)
                        exec(slice);
                for (b = (const uint8_t *)&pages[ram_pages]; b < (const uint8_t *)&pages[all_pages]; b++)
                        if (*b)
                                written = 1;
                if (written) {
                        printf("run %d: a page_t past the end of RAM was written to\n", run);
                        return 1;
                }
        }
        printf("ok\n");
        return 0;
}

/* Additions and multiplications with NaN operands (FYL2X and FYL2XP1
   multiply too), and FABS (issue #5): which NaN
   comes out must not depend on the compiler that built the core (gcc for
   the C dynarec, TinyCC for the C plugin), but be the destination's, else
   the source's, quieted, as in the recompiled code. FABS and FCHS change
   the sign bit alone, whatever fabs() does (in the C plugin, built by
   TinyCC on Windows, fabs(-0.0) is -0.0). Each case loads a and b
   (8 bytes each), runs one instruction, stores the result and loops. A run
   executes the code once: the dynarec interprets a block the first time it
   runs it. */
#define NAN_A 0x00, 0x00, 0x10, 0x00 /* DATA_START */
#define NAN_B 0x08, 0x00, 0x10, 0x00
#define NAN_RES 0x10, 0x00, 0x10, 0x00
/* movq a, %mm7; movq b, %mm3; PFxxx %mm3, %mm7; movq %mm7, res */
#define NAN_3DNOW(op) {0x0f, 0x6f, 0x3d, NAN_A, 0x0f, 0x6f, 0x1d, NAN_B, 0x0f, 0x0f, 0xfb, op, 0x0f, 0x7f, 0x3d, NAN_RES}
/* fldl a; fldl b (ST(0) = b, ST(1) = a); the instruction; fstpl res */
#define NAN_X87(m, r) {0xdd, 0x05, NAN_A, 0xdd, 0x05, NAN_B, m, r, 0xdd, 0x1d, NAN_RES}
/* fldl a; the instruction on the double at b; fstpl res */
#define NAN_X87_M64(m, r) {0xdd, 0x05, NAN_A, m, r, NAN_B, 0xdd, 0x1d, NAN_RES}
static int nans(exec_fn_t exec, int slice) {
        /* two quiet NaNs, payloads apart */
        static const uint32_t qa[2] = {0x00000aaa, 0x7ff80000}, qb[2] = {0x00000bbb, 0xfff80000};
        static const uint32_t mz[2] = {0x00000000, 0x80000000}; /* -0.0 */
        /* for 3DNow!: two quiet NaNs; then a number and a signalling NaN */
        static const uint32_t fa[2] = {0xffffffff, 0x3f800000}, fb[2] = {0xffe00000, 0x7f800002};
        static const struct {
                const char *name;
                uint8_t code[32];
                const uint32_t *a, *b;
                uint32_t want[2];
        } cases[] = {
                {"PFADD", NAN_3DNOW(0x9e), fa, fb, {0xffffffff, 0x7fc00002}},
                {"PFMUL", NAN_3DNOW(0xb4), fa, fb, {0xffffffff, 0x7fc00002}},
                /* a's halves added, then b's */
                {"PFACC", NAN_3DNOW(0xae), fa, fb, {0xffffffff, 0xffe00000}},
                {"FADD ST(0), ST(1)", NAN_X87(0xd8, 0xc1), qa, qb, {0x00000bbb, 0xfff80000}},
                {"FADDP ST(1), ST(0)", NAN_X87(0xde, 0xc1), qa, qb, {0x00000aaa, 0x7ff80000}},
                {"FADD ST(1), ST(0) then FSTP ST(0)", {0xdd, 0x05, NAN_A, 0xdd, 0x05, NAN_B, 0xdc, 0xc1, 0xdd, 0xd8, 0xdd, 0x1d, NAN_RES},
                 qa, qb, {0x00000aaa, 0x7ff80000}},
                {"FMUL ST(0), ST(1)", NAN_X87(0xd8, 0xc9), qa, qb, {0x00000bbb, 0xfff80000}},
                {"FMULP ST(1), ST(0)", NAN_X87(0xde, 0xc9), qa, qb, {0x00000aaa, 0x7ff80000}},
                {"FMUL ST(1), ST(0) then FSTP ST(0)", {0xdd, 0x05, NAN_A, 0xdd, 0x05, NAN_B, 0xdc, 0xc9, 0xdd, 0xd8, 0xdd, 0x1d, NAN_RES},
                 qa, qb, {0x00000aaa, 0x7ff80000}},
                {"FADD m64", NAN_X87_M64(0xdc, 0x05), qa, qb, {0x00000aaa, 0x7ff80000}},
                {"FMUL m64", NAN_X87_M64(0xdc, 0x0d), qa, qb, {0x00000aaa, 0x7ff80000}},
                /* ST(1) times a logarithm of ST(0), then a pop */
                {"FYL2X", NAN_X87(0xd9, 0xf1), qa, qb, {0x00000aaa, 0x7ff80000}},
                {"FYL2XP1", NAN_X87(0xd9, 0xf9), qa, qb, {0x00000aaa, 0x7ff80000}},
                /* not the host's atan2(), which gives one or the other (macOS, the
                   second): the NaN with the larger significand, as the chip */
                {"FPATAN, the larger NaN in ST(0)", NAN_X87(0xd9, 0xf3), qa, qb, {0x00000bbb, 0xfff80000}},
                {"FPATAN, the larger NaN in ST(1)", NAN_X87(0xd9, 0xf3), qb, qa, {0x00000bbb, 0xfff80000}},
                {"FPATAN, a NaN in ST(0) alone", NAN_X87(0xd9, 0xf3), mz, qb, {0x00000bbb, 0xfff80000}},
                {"FPATAN, a NaN in ST(1) alone", NAN_X87(0xd9, 0xf3), qb, mz, {0x00000bbb, 0xfff80000}},
                /* the sign bit only, of -0.0 and of a NaN too */
                {"FABS of -0.0", NAN_X87(0xd9, 0xe1), qa, mz, {0x00000000, 0x00000000}},
                {"FABS of a NaN", NAN_X87(0xd9, 0xe1), qa, qb, {0x00000bbb, 0x7ff80000}},
                {"FCHS of a NaN", NAN_X87(0xd9, 0xe0), qa, qb, {0x00000bbb, 0x7ff80000}},
        };
        static const uint8_t loop[] = {0xeb, 0xfe}; /* jmp . */
        const uint32_t code = TEST_PROGRAM_ENTRY, a = DATA_START, b = DATA_START + 8, res = DATA_START + 16;
        size_t c, len;
        int failed = 0;

        for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                uint32_t got[2];
                int s;

                test_boot(code);
                /* the code ends where its last address does */
                for (len = sizeof(cases[c].code); len && !cases[c].code[len - 1]; len--)
                        ;
                len++; /* the address's last byte is 0x00 */
                memcpy(&ram[code], cases[c].code, len);
                memcpy(&ram[code + len], loop, sizeof(loop));
                memcpy(&ram[a], cases[c].a, 8);
                memcpy(&ram[b], cases[c].b, 8);
                memset(&ram[res], 0, 8);
                for (s = 0; s < 2; s++)
                        exec(slice);
                memcpy(got, &ram[res], 8);
                if (got[0] != cases[c].want[0] || got[1] != cases[c].want[1]) {
                        printf("%s: %08x %08x, should be %08x %08x\n", cases[c].name, got[1], got[0], cases[c].want[1],
                               cases[c].want[0]);
                        failed = 1;
                }
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

/* MMX in recompiled code (upstream PCem #355, on the arm64 backend):
   PACKUSWB saturates signed words to unsigned bytes, so a negative word
   gives 0 (an unsigned narrowing gives 255), and a block that runs MMX
   code leaves ismmx set (MMX_ENTER cleared it). The code runs in a loop,
   so that the dynarec compiles it: it interprets a block the first time. */
static int mmx(exec_fn_t exec, int slice) {
        /* words 0x0080, 0xff80 (-128), 0x0100, 0x7fff; then 0x0000, 0x00ff, 0x8000, 0x0001 */
        static const uint32_t a[2] = {0xff800080, 0x7fff0100}, b[2] = {0x00ff0000, 0x00018000};
        static const uint32_t want[2] = {0xffff0080, 0x0100ff00};
        static const uint8_t code[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00,       /* movl $1000, %ecx */
                0x0f, 0x6f, 0x05, NAN_A,            /* 1: movq a, %mm0 */
                0x0f, 0x6f, 0x0d, NAN_B,            /* movq b, %mm1 */
                0x0f, 0x67, 0xc1,                   /* packuswb %mm1, %mm0 */
                0x0f, 0x7f, 0x05, NAN_RES,          /* movq %mm0, res */
                0x49,                               /* decl %ecx */
                0x75, 0xe5,                         /* jnz 1b */
                0xeb, 0xfe,                         /* jmp . */
        };
        const uint32_t entry = TEST_PROGRAM_ENTRY, res = DATA_START + 16;
        uint32_t got[2];
        int s, failed = 0;

        test_boot(entry);
        memcpy(&ram[entry], code, sizeof(code));
        memcpy(&ram[DATA_START], a, 8);
        memcpy(&ram[DATA_START + 8], b, 8);
        memset(&ram[res], 0, 8);
        for (s = 0; s < 2; s++)
                exec(slice);
        memcpy(got, &ram[res], 8);
        if (got[0] != want[0] || got[1] != want[1]) {
                printf("PACKUSWB: %08x %08x, should be %08x %08x\n", got[1], got[0], want[1], want[0]);
                failed = 1;
        }
        if (cpu_state.ismmx != 1) {
                printf("ismmx after MMX code: %d, should be 1\n", cpu_state.ismmx);
                failed = 1;
        }
        return failed;
}

/* PFMAX and PFMIN with zeros, in a loop as above. Two zeros, or a zero and a
   number that loses against it, give +0 whatever the signs (AMD's 3DNow!
   Technology Manual, 21928, tables 11 and 12). */
static int zeros_3dnow(exec_fn_t exec) {
        static const uint32_t t[][4] = {
                /* PFMAX's operand or PFMIN's, mm0, mm1, and the result */
                {0xa4, 0x80000000, 0x00000000, 0}, {0xa4, 0x00000000, 0x80000000, 0}, {0xa4, 0x80000000, 0x80000000, 0},
                {0xa4, 0x80000000, 0xbf800000, 0}, {0xa4, 0xbf800000, 0x80000000, 0}, {0xa4, 0x80000000, 0x3f800000, 0x3f800000},
                {0xa4, 0xc0000000, 0xbf800000, 0xbf800000}, {0xa4, 0x40000000, 0x3f800000, 0x40000000},
                {0x94, 0x80000000, 0x00000000, 0}, {0x94, 0x00000000, 0x80000000, 0}, {0x94, 0x80000000, 0x80000000, 0},
                {0x94, 0x80000000, 0x3f800000, 0}, {0x94, 0x3f800000, 0x80000000, 0}, {0x94, 0x80000000, 0xbf800000, 0xbf800000},
                {0x94, 0xc0000000, 0xbf800000, 0xc0000000}, {0x94, 0x40000000, 0x3f800000, 0x3f800000},
        };
        uint8_t code[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00,       /* movl $1000, %ecx */
                0x0f, 0x6f, 0x05, NAN_A,            /* 1: movq a, %mm0 */
                0x0f, 0x6f, 0x0d, NAN_B,            /* movq b, %mm1 */
                0x0f, 0x0f, 0xc1, 0x00,             /* pfmax or pfmin %mm1, %mm0 */
                0x0f, 0x7f, 0x05, NAN_RES,          /* movq %mm0, res */
                0x49,                               /* decl %ecx */
                0x75, 0xe4,                         /* jnz 1b */
                0xeb, 0xfe,                         /* jmp . */
        };
        const uint32_t entry = TEST_PROGRAM_ENTRY, res = DATA_START + 16;
        uint32_t got[2];
        int c, s, failed = 0;

        if (!cpu_has_feature(CPU_FEATURE_3DNOW))
                return 0;
        for (c = 0; c < (int)(sizeof(t) / sizeof(t[0])); c++) {
                test_boot(entry);
                code[sizeof(code) - 12 - 1] = (uint8_t)t[c][0];
                memcpy(&ram[entry], code, sizeof(code));
                for (s = 0; s < 2; s++) { /* both halves the same */
                        memcpy(&ram[DATA_START + s * 4], &t[c][1], 4);
                        memcpy(&ram[DATA_START + 8 + s * 4], &t[c][2], 4);
                }
                memset(&ram[res], 0xff, 8);
                for (s = 0; s < 2; s++)
                        exec(50000);
                memcpy(got, &ram[res], 8);
                if (got[0] != t[c][3] || got[1] != t[c][3]) {
                        printf("%s of %08x and %08x: %08x %08x, should be %08x\n", t[c][0] == 0xa4 ? "PFMAX" : "PFMIN", t[c][1],
                               t[c][2], got[1], got[0], t[c][3]);
                        failed = 1;
                }
        }
        return failed;
}

/* The time a device sees (timer_sync_tsc()): two OUTs in one block, with
   instructions between them, must come at different times. The dynarec
   used to add a block's cycles to tsc only after the block, so the PIT read
   the same count at both and the DTK 386SX BIOS stopped with "8254 ERROR".
   Once with the cache off (CR0.CD: the dynarec interprets the block), once
   in a loop (it compiles it). */
static int io_time(exec_fn_t exec, int slice) {
#define IO_TIME_BODY                                                                                                     \
        0xe6, 0x80,                                     /* outb %al, $0x80 */                                    \
                0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, /* nop x 16 */                                   \
                0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x01, 0xc3, 0x01, 0xc3, /* addl %eax, %ebx x 2 */ \
                0xe6, 0x80                                      /* outb %al, $0x80 */
        static const uint8_t cache_off[] = {
                0x0f, 0x20, 0xc0,                   /* movl %cr0, %eax */
                0x0d, 0x00, 0x00, 0x00, 0x40,       /* orl $0x40000000, %eax (CD) */
                0x0f, 0x22, 0xc0,                   /* movl %eax, %cr0 */
                IO_TIME_BODY,
                0xeb, 0xfe,                         /* jmp . */
        };
        static const uint8_t loop[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00, /* movl $1000, %ecx */
                IO_TIME_BODY,                 /* 1: */
                0x49,                         /* decl %ecx */
                0x75, 0xe5,                   /* jnz 1b */
                0xeb, 0xfe,                   /* jmp . */
        };
#undef IO_TIME_BODY
        static const struct {
                const char *name;
                const uint8_t *code;
                size_t len;
        } cases[] = {{"cache off", cache_off, sizeof(cache_off)}, {"compiled loop", loop, sizeof(loop)}};
        size_t c;
        int failed = 0;

        for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                int s;

                test_boot(TEST_PROGRAM_ENTRY);
                memcpy(&ram[TEST_PROGRAM_ENTRY], cases[c].code, cases[c].len);
                test_out_count = 0;
                for (s = 0; s < 2; s++)
                        exec(slice);
                if (test_out_count < 2 || test_out_tsc[1] <= test_out_tsc[0]) {
                        printf("%s: %d OUTs, the last two at tsc %llu and %llu\n", cases[c].name, test_out_count,
                               (unsigned long long)test_out_tsc[0], (unsigned long long)test_out_tsc[1]);
                        failed = 1;
                } else if (test_verbose)
                        printf("%s: %d OUTs, %llu cycles apart\n", cases[c].name, test_out_count,
                               (unsigned long long)(test_out_tsc[1] - test_out_tsc[0]));
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

/* FIST and FISTP to 16, 32 and 64 bits (the MetaPC test BIOS's FPU part on
   a 386 with a 387): a NaN, an infinity or a number that does not fit
   stores the integer indefinite, the lowest integer of that width, as an
   x87 does with the invalid operation masked. The interpreter used to store
   the low bits of the 64-bit integer, the recompiled 16-bit store did too,
   and the arm64 backend saturated (0x7fffffff, and 0 for a NaN). The four
   rounding modes, ties to even. The code runs in a loop, so that the
   dynarec compiles it. */
static int fist(exec_fn_t exec, int slice) {
        static const uint8_t code[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00,       /* movl $1000, %ecx */
                0xdb, 0xe3,                         /* 1: fninit */
                0xd9, 0x2d, 0x08, 0x00, 0x10, 0x00, /* fldcw cw */
                0xdd, 0x05, NAN_A,                  /* fldl v */
                0xdf, 0x15, 0x10, 0x00, 0x10, 0x00, /* fists res */
                0xdf, 0x1d, 0x12, 0x00, 0x10, 0x00, /* fistps res + 2 */
                0xdd, 0x05, NAN_A,                  /* fldl v */
                0xdb, 0x15, 0x14, 0x00, 0x10, 0x00, /* fistl res + 4 */
                0xdb, 0x1d, 0x18, 0x00, 0x10, 0x00, /* fistpl res + 8 */
                0xdd, 0x05, NAN_A,                  /* fldl v */
                0xdf, 0x3d, 0x20, 0x00, 0x10, 0x00, /* fistpll res + 16 */
                0x49,                               /* decl %ecx */
                0x75, 0xc5,                         /* jnz 1b */
                0xeb, 0xfe,                         /* jmp . */
        };
        enum { NEAREST, DOWN, UP, CHOP };
        static const struct {
                double v;
                int rounding;
                int16_t w;
                int32_t l;
                int64_t q;
        } cases[] = {
                {2.5, NEAREST, 2, 2, 2},
                {3.5, NEAREST, 4, 4, 4},
                {-2.5, NEAREST, -2, -2, -2},
                {2.5, DOWN, 2, 2, 2},
                {2.5, UP, 3, 3, 3},
                {2.5, CHOP, 2, 2, 2},
                {-2.5, DOWN, -3, -3, -3},
                {-2.5, UP, -2, -2, -2},
                {-2.5, CHOP, -2, -2, -2},
                {-32768.0, NEAREST, -32768, -32768, -32768},
                {32767.5, NEAREST, INT16_MIN, 32768, 32768},
                {40000.0, NEAREST, INT16_MIN, 40000, 40000},
                {2147483647.0, NEAREST, INT16_MIN, 2147483647, 2147483647},
                {3e9, NEAREST, INT16_MIN, INT32_MIN, 3000000000LL},
                {-3e9, CHOP, INT16_MIN, INT32_MIN, -3000000000LL},
                {1e19, NEAREST, INT16_MIN, INT32_MIN, INT64_MIN},
                {-1e19, NEAREST, INT16_MIN, INT32_MIN, INT64_MIN},
                {INFINITY, NEAREST, INT16_MIN, INT32_MIN, INT64_MIN},
                {NAN, NEAREST, INT16_MIN, INT32_MIN, INT64_MIN},
        };
        const uint32_t v = DATA_START, cw = DATA_START + 8, res = DATA_START + 16;
        size_t c;
        int failed = 0;

        for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                uint16_t control = 0x037f | cases[c].rounding << 10;
                int16_t w[2];
                int32_t l[2];
                int64_t q;
                int s;

                test_boot(TEST_PROGRAM_ENTRY);
                memcpy(&ram[TEST_PROGRAM_ENTRY], code, sizeof(code));
                memcpy(&ram[v], &cases[c].v, 8);
                memcpy(&ram[cw], &control, 2);
                memset(&ram[res], 0x55, 24);
                for (s = 0; s < 2; s++) {
                        timer_target = (uint32_t)tsc + slice; /* where the interpreter stops */
                        exec(slice);
                }
                memcpy(w, &ram[res], 4);
                memcpy(l, &ram[res + 4], 8);
                memcpy(&q, &ram[res + 16], 8);
                if (w[0] != cases[c].w || w[1] != cases[c].w || l[0] != cases[c].l || l[1] != cases[c].l || q != cases[c].q) {
                        printf("%g, rounding %d: FIST/FISTP m16 %d %d, m32 %ld %ld, FISTP m64 %lld; should be %d, %ld, %lld\n",
                               cases[c].v, cases[c].rounding, w[0], w[1], (long)l[0], (long)l[1], (long long)q, cases[c].w,
                               (long)cases[c].l, (long long)cases[c].q);
                        failed = 1;
                }
        }
        if (cpu_use_dynarec && !cpu_recomp_blocks) {
                printf("nothing ran recompiled\n");
                failed = 1;
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

/* A 64-bit integer in an x87 register, which MetaPC keeps whole beside the
   double: FNSAVE writes it as the number it is, its register is valid or zero
   in the tag word, and it comes back whole from FNSTENV and FLDENV and from
   FNSAVE and FRSTOR, its sign too. */
static int fild_save(exec_fn_t exec, int slice) {
        static const uint8_t code[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00,       /* movl $1000, %ecx */
                0xdb, 0xe3,                         /* 1: fninit */
                0xdf, 0x2d, 0x00, 0x00, 0x10, 0x00, /* fildll v */
                0xd9, 0xe8,                         /* fld1 */
                0xd9, 0x35, 0x20, 0x00, 0x10, 0x00, /* fnstenv env */
                0xd9, 0x25, 0x20, 0x00, 0x10, 0x00, /* fldenv env */
                0xdd, 0x35, 0x40, 0x00, 0x10, 0x00, /* fnsave image */
                0xdd, 0x25, 0x40, 0x00, 0x10, 0x00, /* frstor image */
                0xdd, 0xd8,                         /* fstp %st(0) */
                0xdd, 0x15, 0xc8, 0x00, 0x10, 0x00, /* fstl res + 8 */
                0xdf, 0x3d, 0xc0, 0x00, 0x10, 0x00, /* fistpll res */
                0x49,                               /* decl %ecx */
                0x75, 0xc7,                         /* jnz 1b */
                0xeb, 0xfe,                         /* jmp . */
        };
        static const int64_t cases[] = {1, -1, 0, -2, 100, 0x7fffffffffffffffll, INT64_MIN, 0x0020000000000001ll,
                                        -0x0020000000000001ll, 0x123456789abcdef1ll, -0x123456789abcdef1ll};
        size_t c;
        int s, failed = 0;

        for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                uint64_t want = cases[c] < 0 ? 0 - (uint64_t)cases[c] : (uint64_t)cases[c], man;
                uint16_t exponent = want ? 16383 + 63 : 0, se, tag, want_tag = want ? 0x0fff : 0x4fff;
                int64_t res;
                double d;

                while (want && !(want >> 63)) {
                        want <<= 1;
                        exponent--;
                }
                exponent |= cases[c] < 0 ? 0x8000 : 0;
                test_boot(TEST_PROGRAM_ENTRY);
                memcpy(&ram[TEST_PROGRAM_ENTRY], code, sizeof(code));
                memcpy(&ram[DATA_START], &cases[c], 8);
                memset(&ram[DATA_START + 0x20], 0x55, 0xc0);
                for (s = 0; s < 2; s++) {
                        timer_target = (uint32_t)tsc + slice; /* where the interpreter stops */
                        exec(slice);
                }
                memcpy(&tag, &ram[DATA_START + 0x48], 2);
                memcpy(&man, &ram[DATA_START + 0x40 + 28 + 10], 8);
                memcpy(&se, &ram[DATA_START + 0x40 + 28 + 18], 2);
                memcpy(&res, &ram[DATA_START + 0xc0], 8);
                memcpy(&d, &ram[DATA_START + 0xc8], 8);
                if (man != want || se != exponent || tag != want_tag || res != cases[c] || d != (double)cases[c]) {
                        printf("FILD m64 of %lld: FNSAVE writes %04x:%016llx, tags %04x; should be %04x:%016llx, %04x. Then FISTP gives %lld and FST %.17g\n",
                               (long long)cases[c], se, (unsigned long long)man, tag, exponent, (unsigned long long)want, want_tag,
                               (long long)res, d);
                        failed = 1;
                }
        }
        return failed;
}

/* Code a program copies into RAM (rep movsb, as a loader does) and then
   runs. Case 1: a loop; its blocks stay (none evicted) and it runs several
   turns a block. Case 2: code that patches an immediate of its own loop and
   runs it again sees the new value. Only for the dynarec: the interpreter
   keeps no blocks. */
static int loaded_code(exec_fn_t exec, int slice) {
#define LC_CODE 0x12000          /* where the loader copies the code: a page with no code */
#define LC_SRC (DATA_START + 0x100) /* where the code waits to be copied */
#define LC_RES (DATA_START + 0x10)
#define LC_FLAG (DATA_START + 0x20)
#define LC_ADDR(a) (a) & 0xff, ((a) >> 8) & 0xff, ((a) >> 16) & 0xff, ((a) >> 24) & 0xff
        /* mov $LC_SRC, %esi; mov $LC_CODE, %edi; mov $len, %ecx; rep movsb; mov $LC_CODE, %eax; jmp *%eax */
#define LC_LOADER(len) {0xbe, LC_ADDR(LC_SRC), 0xbf, LC_ADDR(LC_CODE), 0xb9, LC_ADDR(len), 0xf3, 0xa4, \
                        0xb8, LC_ADDR(LC_CODE), 0xff, 0xe0}
        static const uint8_t loop[] = {
                0xb9, 0xff, 0xff, 0xff, 0x7f, /* movl $0x7fffffff, %ecx */
                0xff, 0x05, LC_ADDR(LC_RES),  /* 1: incl res */
                0x49,                         /* decl %ecx */
                0x75, 0xf7,                   /* jnz 1b */
                0xeb, 0xfe,                   /* jmp . */
        };
        static const uint8_t smc[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00,                         /* 00 start: movl $1000, %ecx */
                0xb8, 0x01, 0x00, 0x00, 0x00,                         /* 05 1: movl $1, %eax (patched to 2) */
                0x01, 0x05, LC_ADDR(LC_RES),                          /* 0a addl %eax, res */
                0x49,                                                 /* 10 decl %ecx */
                0x75, 0xf2,                                           /* 11 jnz 1b */
                0x80, 0x3d, LC_ADDR(LC_FLAG), 0x00,                   /* 13 cmpb $0, flag */
                0x75, 0x13,                                           /* 1a jne done */
                0xc6, 0x05, LC_ADDR(LC_FLAG), 0x01,                   /* 1c movb $1, flag */
                0xc7, 0x05, LC_ADDR(LC_CODE + 6), 0x02, 0x00, 0x00, 0x00, /* 23 movl $2, the immediate at 1b */
                0xeb, 0xd1,                                           /* 2d jmp start */
                0xeb, 0xfe,                                           /* 2f done: jmp . */
        };
        static const uint8_t loop_loader[] = LC_LOADER(sizeof(loop));
        static const uint8_t smc_loader[] = LC_LOADER(sizeof(smc));
        uint32_t res, zero = 0;
        int c, s, failed = 0;

        /* case 1: the loaded loop */
        test_boot(TEST_PROGRAM_ENTRY);
        memcpy(&ram[TEST_PROGRAM_ENTRY], loop_loader, sizeof(loop_loader));
        memcpy(&ram[LC_SRC], loop, sizeof(loop));
        memcpy(&ram[LC_RES], &zero, 4);
        cpu_recomp_blocks = cpu_recomp_evicted = 0;
        for (s = 0; s < 2; s++)
                exec(slice);
        memcpy(&res, &ram[LC_RES], 4);
        if (test_verbose)
                printf("loaded loop: %u turns in %d blocks, %d evicted\n", res, cpu_recomp_blocks, cpu_recomp_evicted);
        if (cpu_recomp_evicted) {
                printf("loaded loop: %d blocks evicted, should be 0\n", cpu_recomp_evicted);
                failed = 1;
        }
        if (cpu_recomp_blocks <= 0 || res < 4u * (uint32_t)cpu_recomp_blocks) {
                printf("loaded loop: %u turns in %d recompiled blocks, should be 4 or more turns a block\n", res,
                       cpu_recomp_blocks);
                failed = 1;
        }

        /* case 2: loaded code that patches its own loop */
        test_boot(TEST_PROGRAM_ENTRY);
        memcpy(&ram[TEST_PROGRAM_ENTRY], smc_loader, sizeof(smc_loader));
        memcpy(&ram[LC_SRC], smc, sizeof(smc));
        memcpy(&ram[LC_RES], &zero, 4);
        ram[LC_FLAG] = 0;
        for (s = 0; s < 2; s++)
                exec(slice);
        memcpy(&res, &ram[LC_RES], 4);
        if (res != 3000) {
                printf("patched loop: sum %u, should be 3000 (1000 x 1, then 1000 x 2)\n", res);
                failed = 1;
        }

        /* case 3: a loop whose immediate a bus master writes (straight into RAM,
           then mem_invalidate_range()), also once the CPU wrote it before and the
           recompiler watches the code by the byte. After each write the sum has to
           be of the new number. */
        for (c = 0; c < 4; c++) {
                static const uint8_t code[] = {
                        0xb8, 0x01, 0x00, 0x00, 0x00, /* 1: movl $1, %eax (the immediate at + 1) */
                        0x01, 0x05, LC_ADDR(LC_RES),  /* addl %eax, res */
                        0xeb, 0xf3,                   /* jmp 1b */
                };
                int w;

                test_boot(LC_CODE);
                memcpy(&ram[LC_CODE], code, sizeof(code));
                exec(slice);
                for (w = 0; w < 3; w++) {
                        /* c: which of the first two writes are the CPU's */
                        if (w < 2 && (c & (1 << w)))
                                mem_writeb_phys(LC_CODE + 1, w + 2);
                        else {
                                ram[LC_CODE + 1] = w == 2 ? 0 : w + 2;
                                mem_invalidate_range(LC_CODE + 1, LC_CODE + 1);
                        }
                        exec(slice);
                        memcpy(&ram[LC_RES], &zero, 4);
                        exec(slice);
                        memcpy(&res, &ram[LC_RES], 4);
                        if (w == 2 ? res != 0 : !res || res % (w + 2)) {
                                printf("writes %d, write %d: the loop runs with an old number (sum %u)\n", c, w, res);
                                failed = 1;
                                break;
                        }
                }
        }
#undef LC_LOADER
#undef LC_ADDR
#undef LC_FLAG
#undef LC_RES
#undef LC_SRC
#undef LC_CODE
        if (!failed)
                printf("ok\n");
        return failed;
}

/* A loop closed by a backward JMP (rel8, rel32) runs several turns a
   block, as one closed by a conditional jump does, and one with its exit
   inside gives the right sum. Only for the dynarec. */
static int jmp_loop(exec_fn_t exec, int slice) {
        static const uint8_t rel8[] = {
                0xff, 0x05, 0x10, 0x00, 0x10, 0x00, /* 1: incl res */
                0xeb, 0xf8,                         /* jmp 1b */
        };
        static const uint8_t rel32[] = {
                0xff, 0x05, 0x10, 0x00, 0x10, 0x00, /* 1: incl res */
                0xe9, 0xf5, 0xff, 0xff, 0xff,       /* jmp 1b */
        };
        static const struct {
                const char *name;
                const uint8_t *code;
                size_t len;
        } cases[] = {{"JMP rel8", rel8, sizeof(rel8)}, {"JMP rel32", rel32, sizeof(rel32)}};
        /* a loop with its exit inside: the sum of 1000 down to 1 */
        static const uint8_t sum[] = {
                0xb9, 0xe8, 0x03, 0x00, 0x00,       /* movl $1000, %ecx */
                0x01, 0x0d, 0x10, 0x00, 0x10, 0x00, /* 1: addl %ecx, res */
                0x49,                               /* decl %ecx */
                0x74, 0x02,                         /* jz 2f */
                0xeb, 0xf5,                         /* jmp 1b */
                0xeb, 0xfe,                         /* 2: jmp . */
        };
        const uint32_t res_addr = DATA_START + 0x10;
        uint32_t res, zero = 0;
        size_t c;
        int s, failed = 0;

        for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                test_boot(TEST_PROGRAM_ENTRY);
                memcpy(&ram[TEST_PROGRAM_ENTRY], cases[c].code, cases[c].len);
                memcpy(&ram[res_addr], &zero, 4);
                cpu_recomp_blocks = 0;
                for (s = 0; s < 2; s++)
                        exec(slice);
                memcpy(&res, &ram[res_addr], 4);
                if (test_verbose)
                        printf("%s: %u turns in %d blocks\n", cases[c].name, res, cpu_recomp_blocks);
                if (cpu_recomp_blocks <= 0 || res < 4u * (uint32_t)cpu_recomp_blocks) {
                        printf("%s: %u turns in %d recompiled blocks, should be 4 or more turns a block\n", cases[c].name,
                               res, cpu_recomp_blocks);
                        failed = 1;
                }
        }
        test_boot(TEST_PROGRAM_ENTRY);
        memcpy(&ram[TEST_PROGRAM_ENTRY], sum, sizeof(sum));
        memcpy(&ram[res_addr], &zero, 4);
        for (s = 0; s < 2; s++)
                exec(slice);
        memcpy(&res, &ram[res_addr], 4);
        if (res != 500500) {
                printf("JMP loop with its exit inside: sum %u, should be 500500\n", res);
                failed = 1;
        }
        /* loops that start at offset 0 of their segment, in real mode */
        for (c = 0; c < 2; c++) {
                static const uint8_t at_0[2][7] = {{0x43, 0xe2, 0xfd, 0xeb, 0xfe},              /* 1: incw %bx; loop 1b; jmp . */
                                                   {0x43, 0x49, 0x75, 0xfc, 0xeb, 0xfe}};       /* 1: incw %bx; decw %cx; jnz 1b; jmp . */

                test_boot_real();
                memcpy(&ram[TEST_RM_CS << 4], at_0[c], sizeof(at_0[c]));
                cpu_state.pc = 0;
                cr0 &= ~0x60000000; /* CD, NW: with the cache off the dynarec interprets */
                cpu_recomp_blocks = 0;
                BX = 0;
                CX = 1001;
                for (s = 0; s < 2; s++)
                        exec(slice);
                if (BX != 1001 || CX) {
                        printf("a loop at offset 0, %s: %u turns and CX %u, should be 1001 and 0\n", c ? "JNZ" : "LOOP", BX, CX);
                        failed = 1;
                }
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

/* One instruction behind a very long chain of prefixes (PCem does not apply
   the 15-byte limit, and random programs make such chains): it runs once,
   with the host stack no deeper for a long chain than for a short one
   (issue #69: the C plugin, compiled by TinyCC, which makes no tail calls,
   used host stack for every prefix). Case 1 mixes every prefix but LOCK
   before INC CX; case 2 puts LOCK first, then segment and REP prefixes,
   before INC dword [res]. */
static int prefix_chain(exec_fn_t exec, int slice) {
#define PC_LEN 500000 /* the chain ends below the stack (9F000h); the plugin overflowed from ~50000 */
        static const uint8_t mixed[] = {0x3e, 0x26, 0x2e, 0x36, 0x64, 0x65, 0x66, 0x67, 0xf3, 0xf2};
        static const uint8_t segs[] = {0x3e, 0x26, 0x2e, 0x36, 0x64, 0x65, 0xf3, 0xf2};
        const uint32_t res_addr = DATA_START + 0x10, code = TEST_PROGRAM_ENTRY;
        uint32_t res, zero = 0, p, end;
        int s, failed = 0;

        /* case 1: xor %ecx, %ecx; PC_LEN prefixes; inc %cx; jmp . */
        test_boot(TEST_PROGRAM_ENTRY);
        ram[code] = 0x31;
        ram[code + 1] = 0xc9;
        for (p = 0; p < PC_LEN; p++)
                ram[code + 2 + p] = mixed[p % sizeof(mixed)];
        end = code + 2 + PC_LEN;
        ram[end] = 0x41;
        ram[end + 1] = 0xeb;
        ram[end + 2] = 0xfe;
        for (s = 0; s < 2; s++)
                exec(slice);
        if ((ECX & 0xffff) != 1 || cpu_state.pc != end + 1) {
                printf("prefixes before INC CX: ECX %08x EIP %08x, should be CX 1 and EIP %08x\n", ECX, cpu_state.pc,
                       end + 1);
                failed = 1;
        }

        /* case 2: lock; PC_LEN segment/REP prefixes; incl res; jmp . */
        test_boot(TEST_PROGRAM_ENTRY);
        memcpy(&ram[res_addr], &zero, 4);
        ram[code] = 0xf0;
        for (p = 0; p < PC_LEN; p++)
                ram[code + 1 + p] = segs[p % sizeof(segs)];
        end = code + 1 + PC_LEN;
        ram[end] = 0xff;
        ram[end + 1] = 0x05;
        memcpy(&ram[end + 2], &res_addr, 4);
        ram[end + 6] = 0xeb;
        ram[end + 7] = 0xfe;
        for (s = 0; s < 2; s++)
                exec(slice);
        memcpy(&res, &ram[res_addr], 4);
        if (res != 1 || cpu_state.pc != end + 6) {
                printf("LOCK and prefixes before INC dword [res]: res %u EIP %08x, should be 1 and %08x\n", res,
                       cpu_state.pc, end + 6);
                failed = 1;
        }
#undef PC_LEN
        if (!failed)
                printf("ok\n");
        return failed;
}

/* The stack of the C functions the translated code calls must be 16-byte
   aligned (both x86-64 calling conventions, AArch64's too): the compiler saves
   SSE registers with aligned moves, that fault otherwise. A device's memory is
   read and written in every size; its handlers look at their frame. */
static unsigned stack_misaligned[2], stack_calls[2];

static void stack_look(void *frame, int write) {
        stack_calls[write]++;
        if ((uintptr_t)frame & 15)
                stack_misaligned[write]++;
}
#define STACK_LOOK(write) stack_look(__builtin_frame_address(0), write)
static uint8_t stack_rb(uint32_t addr, void *p) {
        STACK_LOOK(0);
        return 0;
}
static uint16_t stack_rw(uint32_t addr, void *p) {
        STACK_LOOK(0);
        return 0;
}
static uint32_t stack_rl(uint32_t addr, void *p) {
        STACK_LOOK(0);
        return 0;
}
static void stack_wb(uint32_t addr, uint8_t val, void *p) { STACK_LOOK(1); }
static void stack_ww(uint32_t addr, uint16_t val, void *p) { STACK_LOOK(1); }
static void stack_wl(uint32_t addr, uint32_t val, void *p) { STACK_LOOK(1); }

static int call_stack(exec_fn_t exec, int slice) {
        static const uint8_t code[] = {
                0xdb, 0xe3,                   /* fninit */
                0xbe, 0x00, 0x00, 0x00, 0xe0, /* movl $0xe0000000, %esi */
                0xb9, 0xc8, 0x00, 0x00, 0x00, /* movl $200, %ecx */
                0x0f, 0xb6, 0x06,             /* 1: movzbl (%esi), %eax */
                0x0f, 0xb7, 0x06,             /* movzwl (%esi), %eax */
                0x8b, 0x06,                   /* movl (%esi), %eax */
                0xd9, 0x06, 0xd9, 0x1e,       /* flds (%esi); fstps (%esi) */
                0xdd, 0x06, 0xdd, 0x1e,       /* fldl (%esi); fstpl (%esi) */
                0x88, 0x06,                   /* movb %al, (%esi) */
                0x66, 0x89, 0x06,             /* movw %ax, (%esi) */
                0x89, 0x06,                   /* movl %eax, (%esi) */
                0x49,                         /* decl %ecx */
                0x75, 0xe6,                   /* jnz 1b */
                0xeb, 0xfe};                  /* jmp . */
        static mem_mapping_t mapping;
        int s;

        test_boot(TEST_PROGRAM_ENTRY);
        mem_mapping_add(&mapping, 0xe0000000, 0x10000, stack_rb, stack_rw, stack_rl, stack_wb, stack_ww, stack_wl, NULL,
                        MEM_MAPPING_EXTERNAL, NULL);
        memcpy(&ram[TEST_PROGRAM_ENTRY], code, sizeof(code));
        for (s = 0; s < 200 && cpu_state.pc != TEST_PROGRAM_ENTRY + sizeof(code) - 2; s++)
                exec(slice);
        if (cpu_state.pc != TEST_PROGRAM_ENTRY + sizeof(code) - 2 || stack_calls[0] < 1000 || stack_calls[1] < 1000) {
                printf("the program did not end: EIP %08x, %u reads, %u writes\n", cpu_state.pc, stack_calls[0], stack_calls[1]);
                return 1;
        }
        if (stack_misaligned[0] || stack_misaligned[1]) {
                printf("called with the stack misaligned: %u of %u reads, %u of %u writes\n", stack_misaligned[0],
                       stack_calls[0], stack_misaligned[1], stack_calls[1]);
                return 1;
        }
        printf("ok\n");
        return 0;
}

/*Two mappings over a bigger one, as two EMS pages over the RAM below them:
  a change in the higher one leaves the lower one where it was.*/
static uint8_t whose_rb(uint32_t addr, void *p) { return *(uint8_t *)p; }

static int check_mappings(void) {
        static uint8_t big = 1, low = 2, high = 3;
        static mem_mapping_t big_map, low_map, high_map;
        const uint32_t base = 0xe0000000;
        int failed = 0, c;
        static const struct {
                uint32_t offset;
                uint8_t want;
        } wants[] = {{0x0000, 1}, {0x4000, 2}, {0x8000, 1}, {0xc000, 3}, {0x10000, 1}};

        test_boot(TEST_PROGRAM_ENTRY);
        mem_mapping_add(&big_map, base, 0x20000, whose_rb, NULL, NULL, NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL, &big);
        mem_mapping_add(&low_map, base + 0x4000, 0x4000, whose_rb, NULL, NULL, NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL,
                        &low);
        mem_mapping_add(&high_map, base + 0xc000, 0x4000, whose_rb, NULL, NULL, NULL, NULL, NULL, NULL, MEM_MAPPING_EXTERNAL,
                        &high);
        mem_mapping_disable(&high_map);
        mem_mapping_enable(&high_map);
        for (c = 0; c < (int)(sizeof(wants) / sizeof(wants[0])); c++) {
                uint8_t got = mem_readb_phys(base + wants[c].offset);

                if (got != wants[c].want) {
                        printf("%08x: mapping %d answers, not %d\n", base + wants[c].offset, got, wants[c].want);
                        failed = 1;
                }
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

/* REP MOVS and REP STOS, which do many elements at once where they can, against
   one by one (as they go with smp_lock_ops): random sizes, counts, places (over
   each other, across pages, at the page of the program), directions and address
   sizes. Memory, registers and time have to come out the same. */
static int rep(exec_fn_t exec) {
        extern int cycles_main;
#define REP_MEM 0x20000
#define REP_LEN 0x11000
#define REP_SEG (REP_MEM + 0x810)
        static uint8_t mem[REP_LEN], seen[REP_LEN];
        uint32_t r = 12345, at_once = 0;
        int seed, c;

        for (seed = 0; seed < 800; seed++) {
                uint32_t v[8], regs[2][5], src, dst, count;
                uint64_t times[2], start;
                uint8_t code[32];
                int run, n = 0, size, addr16;

                for (c = 0; c < 8; c++) {
                        r ^= r << 13;
                        r ^= r >> 17;
                        r ^= r << 5;
                        v[c] = r;
                }
                size = v[0] % 3; /* bytes, words, dwords */
                count = (v[1] & 7) ? v[1] / 8 % 40 : v[1] / 8 % 1500;
                src = REP_MEM + 0x1800 + v[2] % 0x1800;
                dst = (v[3] & 3) ? REP_MEM + 0x1800 + (v[3] >> 2) % 0x1800 : src + (int)((v[3] >> 2) % 33) - 16;
                if (v[4] & 7) { /* mostly aligned */
                        src &= ~3;
                        dst &= ~3;
                }
                addr16 = !(v[4] & 0x300);
                if (addr16) { /* in a segment at REP_SEG, near its start or its end */
                        src = (src & 0x1ff) + ((v[4] & 0x800) ? 0xfe00 : 0);
                        dst = (dst & 0x1ff) + ((v[4] & 0x800) ? 0xfe00 : 0);
                }
                if (v[4] & 0x40)
                        code[n++] = 0xfd; /* std */
                if (addr16)
                        code[n++] = 0x67;
                code[n++] = 0xf3;
                if (size == 1)
                        code[n++] = 0x66;
                code[n++] = ((v[4] & 0x400) ? 0xa4 : 0xaa) | (size > 0);
                code[n++] = 0x43; /* 1: inc %ebx, the time left */
                code[n++] = 0xeb; /* jmp 1b */
                code[n++] = 0xfd;
                for (run = 0; run < 2; run++) {
                        test_boot(TEST_PROGRAM_ENTRY - 0x100);
                        ram[TEST_PROGRAM_ENTRY - 0x100] = 0xeb; /* jmp . */
                        ram[TEST_PROGRAM_ENTRY - 0xff] = 0xfe;
                        cycles = cycles_main = 0;
                        timer_target = (uint32_t)tsc + 2000;
                        exec(2000); /* the boot code */
                        cpu_state.pc = TEST_PROGRAM_ENTRY;
                        memcpy(&ram[TEST_PROGRAM_ENTRY], code, n);
                        for (c = 0; c < REP_LEN; c++)
                                ram[REP_MEM + c] = (c * 7) ^ (c >> 8) ^ seed;
                        EAX = v[5];
                        ESI = src;
                        EDI = dst;
                        ECX = count;
                        EBX = 0;
                        cycles = cycles_main = 0; /* nothing left of the run before */
                        timer_target = (uint32_t)tsc + 100000;
                        if (addr16) {
                                cpu_state.seg_ds.base = cpu_state.seg_es.base = REP_SEG;
                                cpu_cur_status |= CPU_STATUS_NOTFLATDS;
                                ESI |= 0x55550000;
                                EDI |= 0xaaaa0000;
                                ECX |= 0x12340000;
                        }
                        smp_lock_ops = run;
                        start = tsc;
                        for (c = 0; c < 3; c++)
                                exec(20000);
                        smp_lock_ops = 0;
                        regs[run][0] = ESI;
                        regs[run][1] = EDI;
                        regs[run][2] = ECX;
                        regs[run][3] = cpu_state.pc;
                        regs[run][4] = EBX;
                        times[run] = tsc - start;
                        memcpy(run ? seen : mem, &ram[REP_MEM], REP_LEN);
                }
                at_once += (addr16 ? CX : ECX) == 0;
                if (memcmp(mem, seen, REP_LEN) || memcmp(regs[0], regs[1], sizeof(regs[0])) || times[0] != times[1]) {
                        printf("program %d (size %d, count %u, %05x to %05x): at once ESI %08x EDI %08x ECX %u EIP %08x EBX %u time %llu, "
                               "one by one %08x %08x %u %08x %u %llu, memory %s\n",
                               seed, 1 << size, count, src, dst, regs[0][0], regs[0][1], regs[0][2], regs[0][3],
                               regs[0][4], (unsigned long long)times[0], regs[1][0], regs[1][1], regs[1][2], regs[1][3],
                               regs[1][4], (unsigned long long)times[1], memcmp(mem, seen, REP_LEN) ? "differs" : "the same");
                        return 1;
                }
        }
        if (at_once < 780) {
                printf("only %u of the programs ended\n", at_once);
                return 1;
        }
        printf("ok\n");
        return 0;
}

/* An interrupt ends HLT: its handler returns to the instruction after it. Also
   when the interrupt comes between the HLT, which found none waiting, and the
   core's own look at the end of the block (another CPU's thread or device can
   send it then), and when it is an NMI, which HLT does not look for. */
static int hlt_looks, hlt_acks, hlt_nmi;
static int hlt_irq_pending(void) { return !hlt_nmi && !hlt_acks && ++hlt_looks > 1; }
static uint8_t hlt_irq_ack(void) {
        hlt_acks++;
        return 0x40;
}
static int hlt_nmi_pending(void) { return hlt_nmi && !hlt_acks; }
static void hlt_nmi_ack(void) { hlt_acks++; }

/* flags_rebuild() (x86_flags.h) against ZF_SET(), CF_SET() and the rest, which
   give one flag each, for every kind of operation. */
static int flags(void) {
        uint32_t r = 1;
        int op, c;

        for (op = FLAGS_UNKNOWN; op <= FLAGS_SBC32; op++) {
                for (c = 0; c < 200000; c++) {
                        static const uint32_t masks[] = {0xffffffff, 0xff, 0xffff};
                        static const uint32_t edges[] = {0, 1, 0xf, 0x10, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff,
                                                         0x80000000, 0xffffffff, 0x40, 0x4000, 0x40000000};
                        uint32_t v[4], want;
                        int d;

                        for (d = 0; d < 4; d++) {
                                r ^= r << 13;
                                r ^= r >> 17;
                                r ^= r << 5;
                                v[d] = (r & 0x700) ? r : edges[(r >> 4) & 15];
                        }
                        for (d = 0; d < 3 && op; d++)
                                v[d] &= masks[op % 3];
                        if (op >= FLAGS_SHL8 && op <= FLAGS_SAR32)
                                v[1] = 1 + v[1] % 31;
                        cpu_state.flags_op1 = v[0];
                        cpu_state.flags_op2 = v[1];
                        cpu_state.flags_res = v[2];
                        cpu_state.flags = v[3];
                        cpu_state.flags_op = op;
                        want = (v[3] & 0xffff & ~0x8d5) | (CF_SET() ? C_FLAG : 0) | (PF_SET() ? P_FLAG : 0) | (AF_SET() ? A_FLAG : 0) |
                               (ZF_SET() ? Z_FLAG : 0) | (NF_SET() ? N_FLAG : 0) | (VF_SET() ? V_FLAG : 0);
                        d = CF_SET() != 0;
                        flags_rebuild_c();
                        if ((cpu_state.flags & C_FLAG) != d || ((cpu_state.flags ^ v[3]) & 0xffff & ~C_FLAG)) {
                                printf("operation %d, %08x %08x = %08x: flags_rebuild_c() %04x\n", op, v[0], v[1], v[2],
                                       cpu_state.flags);
                                return 1;
                        }
                        cpu_state.flags = v[3];
                        flags_rebuild();
                        if (cpu_state.flags != want || cpu_state.flags_op != FLAGS_UNKNOWN) {
                                printf("operation %d, %08x %08x = %08x, flags %04x: %04x, should be %04x\n", op, v[0], v[1], v[2],
                                       v[3] & 0xffff, cpu_state.flags, want);
                                return 1;
                        }
                }
        }
        printf("ok\n");
        return 0;
}

static int hlt(exec_fn_t exec, int slice) {
        static const uint8_t code[] = {
                0xfb,       /* 2000:0100: sti */
                0xf4,       /* hlt */
                0x43,       /* inc bx */
                0xeb, 0xfe, /* jmp . */
        };
        static const uint8_t handler[] = {0x41, 0xcf}; /* inc cx; iret */
        static const struct {
                const char *name;
                int nmi, hooks;
        } cases[] = {{"an NMI", 1, 0}, {"an NMI of the APIC", 1, 1}, {"an interrupt after the HLT looked", 0, 1}};
        int c, s, failed = 0;

        for (c = 0; c < 3; c++) {
                uint32_t at;

                /* the interpreters, for machines with one CPU, do not ask the APIC */
                if (cases[c].hooks && !cpu_use_dynarec)
                        continue;
                test_boot_real();
                at = cs + cpu_state.pc;
                memcpy(&ram[at], code, sizeof(code));
                memcpy(&ram[0x7f00], handler, sizeof(handler));
                memcpy(&ram[2 * 4], "\x00\x7f\x00\x00", 4);
                memcpy(&ram[0x40 * 4], "\x00\x7f\x00\x00", 4);
                EBX = ECX = 0;
                idt.base = 0;
                idt.limit = 0x3ff;
                hlt_looks = hlt_acks = 0;
                hlt_nmi = 0;
                cpu_apic_irq_pending = hlt_irq_pending;
                cpu_apic_irq_ack = hlt_irq_ack;
                cpu_apic_nmi_pending = hlt_nmi_pending;
                cpu_apic_nmi_ack = hlt_nmi_ack;
                cpu_apic_active = cases[c].hooks;
                nmi_enable = nmi_mask = 1;
                nmi = nmi_auto_clear = 0;
                if (cases[c].nmi) {
                        /* it comes once the CPU waits */
                        hlt_looks = -0x40000000;
                        exec(slice);
                        if (BX || CX) {
                                printf("HLT did not wait\n");
                                failed = 1;
                        }
                        cycles = 0; /* as in test_boot() */
                        hlt_nmi = cases[c].hooks;
                        nmi = nmi_auto_clear = !cases[c].hooks;
                }
                for (s = 0; s < 4; s++)
                        exec(slice);
                if (BX != 1 || CX != 1) {
                        printf("%s: the handler ran %d times and the instruction after HLT %d, should be once each\n",
                               cases[c].name, CX, BX);
                        failed = 1;
                }
                cpu_apic_active = nmi = nmi_mask = 0;
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

static void usage(void) {
        fprintf(stderr, "usage: test-386 bench WORKLOAD [--core CORE] [--cpu NAME] [--seconds S]\n"
                        "       test-386 hash WORKLOAD [--core CORE] [--cpu NAME] [--slices N]\n"
                        "       test-386 check outside-ram|nans|mmx|io-time|fist|loaded-code|jmp-loop|prefix-chain|call-stack|hlt|flags|flag-use|blocks|rep|mappings|pmode|models|ops [--core CORE]\n"
                        "       test-386 singlestep SUITE DATA [--core CORE] [--only NAME] [--known FILE] [--list-failures] [--all]\n"
                        "       test-386 x87 FILE [--core CORE] [--known FILE] [--list-failures] [--all]\n"
                        "       test-386 x87-capture FILE --core hardware\n"
                        "       test-386 chip IMAGE [--core CORE] [--manufacturer N] [--all]\n"
                        "       test-386 chip-x87 IMAGE FILE\n"
                        "       test-386 cdiff-run SEED FILE [--core CORE] [--slices N]\n"
                        "       test-386 cdiff-compare FILE1 FILE2\n"
                        "CORE is dynarec (the default), interp, c or c-interp: c runs the C plugin in\n"
                        "--cplugin DIR (or TEST_386_CPLUGIN), DIR,DIR... for a plugin and the plugins\n"
                        "it is built on (plugins/cpu/dynarec,plugins/cpu/k6), with the dynamic recompiler\n"
                        "on; c-interp the same plugin with it off (the plugin interprets).\n"
                        "hardware is the host's CPU, in a virtual machine (x86-64 Windows, test_hardware.c).\n"
                        "--cpu NAME is a K6-2 model (K6-2+/550, the default) or TABLE:NAME, a model of\n"
                        "another CPU table (i386DX:i386DX/25, Pentium:Pentium 75); --fpu NAME its FPU\n"
                        "(none, 387, builtin, ...). cdiff-run runs one random program and writes the\n"
                        "state after every slice to FILE; cdiff-compare compares two runs (the C\n"
                        "plugin's core against the C dynarec or interpreter, see test_cdiff.c).\n"
                        "WORKLOAD is int, branch or string.\n");
        exit(2);
}

static const char *arg(int argc, char **argv, const char *name, const char *def) {
        int c;
        for (c = 3; c < argc - 1; c++)
                if (!strcmp(argv[c], name))
                        return argv[c + 1];
        return def;
}

static int has_arg(int argc, char **argv, const char *name) {
        int c;
        for (c = 3; c < argc; c++)
                if (!strcmp(argv[c], name))
                        return 1;
        return 0;
}

int main(int argc, char **argv) {
        exec_fn_t exec;
        int slice, slices, c;

        if (argc < 3)
                usage();
        test_verbose = getenv("TEST_VERBOSE") != NULL;
        /*Unbuffered: what was printed before a crash is not lost*/
        setvbuf(stdout, NULL, _IONBF, 0);
        test_machine_init(arg(argc, argv, "--cpu", "K6-2+/550"), arg(argc, argv, "--fpu", "none"));
#ifdef TEST_WITH_TINYCC
        const char *core = arg(argc, argv, "--core", "dynarec");
        if (!strcmp(core, "c") || !strcmp(core, "c-interp"))
                load_c_plugin(arg(argc, argv, "--cplugin", getenv("TEST_386_CPLUGIN")));
        if (!strcmp(argv[1], "cdiff-run") && argc >= 4)
                return test_cdiff_run(atoi(argv[2]), atoi(arg(argc, argv, "--slices", "300")),
                                      !strcmp(core, "c") || !strcmp(core, "c-interp"),
                                      !strcmp(core, "interp") || !strcmp(core, "c-interp"), argv[3]);
        if (!strcmp(argv[1], "cdiff-compare") && argc >= 4)
                return test_cdiff_compare(argv[2], argv[3]);
#endif
        exec = core_by_name(arg(argc, argv, "--core", "dynarec"));
#ifdef TEST_WITH_ZLIB
        if (!strcmp(argv[1], "singlestep") && argc >= 4) {
                const char *known = arg(argc, argv, "--known", NULL);

                /* "NAME@CORE" in the list is for one core: the dynarec or the interpreter, a plugin's or not */
                if (known && known_load(known, cpu_use_dynarec ? "dynarec" : "interp"))
                        return 2;
                known_list_failures = has_arg(argc, argv, "--list-failures");
                return test_singlestep(exec, cpu_use_dynarec, argv[3], argv[2], arg(argc, argv, "--only", NULL),
                                       has_arg(argc, argv, "--all"));
        }
        if (!strcmp(argv[1], "x87")) {
                const char *known = arg(argc, argv, "--known", NULL);

                if (known && known_load(known, cpu_use_dynarec ? "dynarec" : "interp"))
                        return 2;
                known_list_failures = has_arg(argc, argv, "--list-failures");
                return test_x87(exec, cpu_use_dynarec, argv[2], has_arg(argc, argv, "--all"));
        }
#ifdef TEST_WITH_HARDWARE
        if (!strcmp(argv[1], "x87-capture") && exec == hw_exec)
                return test_x87_capture(exec, argv[2]);
#endif
#endif
        if (!strcmp(argv[1], "chip"))
                return test_chip(exec, cpu_use_dynarec, argv[2], atoi(arg(argc, argv, "--manufacturer", "0")), has_arg(argc, argv, "--all"));
        if (!strcmp(argv[1], "chip-x87") && argc >= 4)
                return test_chip_x87(argv[2], argv[3]);
        /* As runpc() does: 1/100 of a second of emulated time per call. */
        slice = cpu_s->rspeed / 100;
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "outside-ram"))
                return outside_ram(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "nans"))
                return nans(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "mmx"))
        {
                int failed = mmx(exec, slice);

                failed |= zeros_3dnow(exec);
                if (!failed)
                        printf("ok\n");
                return failed;
        }
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "fist"))
        {
                int failed = fild_save(exec, slice);

                return fist(exec, slice) | failed;
        }
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "mappings"))
                return check_mappings();
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "io-time"))
                return io_time(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "loaded-code"))
                return loaded_code(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "jmp-loop"))
                return jmp_loop(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "prefix-chain"))
                return prefix_chain(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "call-stack"))
                return call_stack(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "flags"))
                return flags();
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "flag-use"))
                return test_flag_use(exec);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "blocks"))
                return test_blocks(exec);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "rep"))
                return rep(exec);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "hlt"))
                return hlt(exec, slice);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "pmode"))
                return test_pmode(exec);
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "models"))
                return test_models(exec);
        if (!strcmp(argv[1], "check") && !strncmp(argv[2], "ops", 3) && (!argv[2][3] || argv[2][3] == ':'))
                return test_ops(exec, cpu_use_dynarec, argv[2][3] ? atoi(&argv[2][4]) : 0);
        test_boot(entry_of(argv[2]));

        if (!strcmp(argv[1], "bench")) {
                double seconds = atof(arg(argc, argv, "--seconds", "2")), start, wall;
                uint64_t tsc0;
                uint32_t loops0;

                exec(slice); /* warm up: blocks get compiled on their first runs */
                tsc0 = tsc;
                memcpy(&loops0, &ram[COUNTER_ADDR], 4);
                start = now();
                slices = (int)(seconds * 100);
                for (c = 0; c < slices; c++)
                        exec(slice);
                wall = now() - start;
                {
                        uint32_t loops;
                        memcpy(&loops, &ram[COUNTER_ADDR], 4);
                        printf("%-7s %-7s on %s: %.2fx real time (%.0f emulated MHz), %.0f k loops/s\n", argv[2],
                               arg(argc, argv, "--core", "dynarec"), cpu_s->name, (double)(tsc - tsc0) / cpu_s->rspeed / wall,
                               (double)(tsc - tsc0) / wall / 1e6, (loops - loops0) / wall / 1e3);
                }
                return 0;
        }
        if (!strcmp(argv[1], "hash")) {
                slices = atoi(arg(argc, argv, "--slices", "20"));
                for (c = 0; c < slices; c++)
                        exec(slice);
                if (test_verbose)
                        printf("EIP=%08x EAX=%08x EBX=%08x ECX=%08x EDX=%08x ESI=%08x CR0=%08x tsc=%llu blocks=%d\n",
                               cpu_state.pc, EAX, EBX, ECX, EDX, ESI, cr0, (unsigned long long)tsc, cpu_recomp_blocks);
                printf("%016llx\n", (unsigned long long)state_hash());
                return 0;
        }
        usage();
        return 2;
}
