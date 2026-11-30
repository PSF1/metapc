/*
  Tests for the 80186/80188 CPU core (plugins/lua/186.lua) on tests taken
  from real chips: the SingleStepTests suites for the 8086 and the NEC V20,
  the parts of them that hold for the 80186 (see README.md and
  make-tests.py, which built data/ from them).

  Each test gives the registers and the memory before one instruction and
  what changed after it. The core runs the instruction (a REP string
  instruction may take more than one call to the core: it stops at the end
  of each slice and starts again), and everything the test lists is
  compared: every register, the flags (less the ones the instruction leaves
  undefined) and every memory byte. Cycle counts are not compared: the core's
  are approximate, and the tests' are an 8086's or a V20's anyway.

  Usage:
    test-186 DATA_DIR [--plugin FILE] [--cpu 80186|80188] [--only NAME] [-v]
    test-186 bench SLICES TABLE MODEL [--plugin FILE]

  DATA_DIR holds the folders of test files (8086/, v20/). Every file runs on
  the 80186 and on the 80188 (the 16-bit and the 8-bit bus) unless --cpu
  picks one; --only runs the files whose name starts with NAME (as "8086/F6"),
  and -v prints every failing test rather than the first few of each file.

  bench runs a fixed program on MODEL of CPU table TABLE for SLICES slices
  of 1/100 s of its clock and prints the speed, to compare cores: as
  "bench 300 8088 8088/16 --plugin 808x.lua" and "bench 300 8088 80188/16".
  BENCH_IO=1 runs a loop on IN AL,DX instead, BENCH_IRQ=1 adds timer
  interrupts.
*/
#ifdef _WIN32
#include <windows.h>
#else
#include <dirent.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <zlib.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "cpu_plugins.h"
#include "lua-cpu.h"

#include "test_808x.h"
#include "cpu808x.h"

extern int is8086;
extern int nmi;
extern int ins;

static CPU *find_model(const char *table, const char *name);

/* The trace hash of the 808x tests: not used here. */
void test_hash_bytes(const void *p, size_t n) {}

/* ---- MOO files ---- */

typedef struct buf_t {
        uint8_t *p;
        size_t len;
} buf_t;

static int read_gz(const char *path, buf_t *b) {
        gzFile f = gzopen(path, "rb");
        size_t cap = 1 << 20;
        int n;

        if (!f)
                return -1;
        b->p = malloc(cap);
        b->len = 0;
        while ((n = gzread(f, b->p + b->len, (unsigned)(cap - b->len))) > 0) {
                b->len += n;
                if (b->len == cap) {
                        cap *= 2;
                        b->p = realloc(b->p, cap);
                }
        }
        gzclose(f);
        return n < 0 ? -1 : 0;
}

static uint32_t u32(const uint8_t *p) { return p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t u16(const uint8_t *p) { return p[0] | (p[1] << 8); }

/* Find the chunk "type" in [p, end): its payload and length, or NULL. */
static const uint8_t *find_chunk(const uint8_t *p, const uint8_t *end, const char *type, uint32_t *len) {
        while (p + 8 <= end) {
                uint32_t l = u32(p + 4);
                if (!memcmp(p, type, 4)) {
                        *len = l;
                        return p + 8;
                }
                p += 8 + l;
        }
        return NULL;
}

/* Registers in the MOO order */
enum { R_AX, R_BX, R_CX, R_DX, R_CS, R_SS, R_DS, R_ES, R_SP, R_BP, R_SI, R_DI, R_IP, R_FLAGS, R_COUNT };
static const char *reg_names[R_COUNT] = {"ax", "bx", "cx", "dx", "cs", "ss", "ds", "es", "sp", "bp", "si", "di", "ip", "flags"};
/* MOO order -> index in cpu_state.regs (AX CX DX BX SP BP SI DI), or -1 */
static const int x86_index[R_COUNT] = {0, 3, 1, 2, -1, -1, -1, -1, 4, 5, 6, 7, -1, -1};

/* Read a REGS or RMSK payload into regs[], setting present[] for those given. */
static void read_regs(const uint8_t *p, uint16_t *regs, int *present) {
        uint16_t mask = u16(p);
        int c;

        p += 2;
        for (c = 0; c < R_COUNT; c++) {
                if (mask & (1 << c)) {
                        regs[c] = u16(p);
                        p += 2;
                        if (present)
                                present[c] = 1;
                }
        }
}

typedef struct state_t {
        uint16_t regs[R_COUNT];
        uint16_t mask[R_COUNT];
        const uint8_t *ram, *mmsk;
        uint32_t ram_count, mmsk_count;
} state_t;

static void read_state(const uint8_t *p, uint32_t len, state_t *s, int final) {
        const uint8_t *end = p + len, *c;
        uint32_t l;
        int r;

        for (r = 0; r < R_COUNT; r++)
                s->mask[r] = 0xffff;
        if ((c = find_chunk(p, end, "REGS", &l)))
                read_regs(c, s->regs, NULL);
        if (final && (c = find_chunk(p, end, "RMSK", &l)))
                read_regs(c, s->mask, NULL);
        s->ram = NULL;
        s->ram_count = 0;
        if ((c = find_chunk(p, end, "RAM ", &l))) {
                s->ram_count = u32(c);
                s->ram = c + 4;
        }
        s->mmsk = NULL;
        s->mmsk_count = 0;
        if (final && (c = find_chunk(p, end, "MMSK", &l))) {
                s->mmsk_count = u32(c);
                s->mmsk = c + 4;
        }
}

/* ---- Running ---- */

static int verbose;
static uint64_t total_tests, total_failed;

static void reset_ram_entries(const state_t *s) {
        uint32_t c;
        for (c = 0; c < s->ram_count; c++)
                ram[u32(s->ram + c * 5) & 0xfffff] = 0x90;
}

static uint8_t mem_mask(const state_t *s, uint32_t addr) {
        uint32_t c;
        for (c = 0; c < s->mmsk_count; c++)
                if (u32(s->mmsk + c * 5) == addr)
                        return s->mmsk[c * 5 + 4];
        return 0xff;
}

static uint16_t got_reg(int r) {
        switch (r) {
        case R_CS:
                return CS;
        case R_SS:
                return SS;
        case R_DS:
                return DS;
        case R_ES:
                return ES;
        case R_IP:
                return cpu_state.pc;
        case R_FLAGS:
                return cpu_state.flags | 0xf000;
        default:
                return cpu_state.regs[x86_index[r]].w;
        }
}

/* Run one test; returns 1 if it passes. */
static int run_test(const char *file, const uint8_t *test, uint32_t len, int print) {
        const uint8_t *end = test + len, *c;
        state_t init, fin;
        uint16_t want[R_COUNT];
        int present[R_COUNT] = {0}, r, ok = 1, calls, has_rep = 0;
        uint32_t l, i, name_len = 0, nbytes = 0;
        const char *name = "?";
        const uint8_t *bytes = NULL;
        char failures[2048] = "";

        test += 4; /* the index */
        if ((c = find_chunk(test, end, "NAME", &l))) {
                name_len = u32(c);
                name = (const char *)c + 4;
        }
        if ((c = find_chunk(test, end, "BYTS", &l))) {
                nbytes = u32(c);
                bytes = c + 4;
        }
        c = find_chunk(test, end, "INIT", &l);
        read_state(c, l, &init, 0);
        c = find_chunk(test, end, "FINA", &l);
        memset(fin.regs, 0, sizeof(fin.regs));
        read_state(c, l, &fin, 1);
        if ((c = find_chunk(c, c + l, "REGS", &l)))
                read_regs(c, fin.regs, present);
        for (r = 0; r < R_COUNT; r++)
                want[r] = present[r] ? fin.regs[r] : init.regs[r];
        for (i = 0; i < nbytes; i++) {
                if (bytes[i] == 0xf2 || bytes[i] == 0xf3)
                        has_rep = 1;
                else if (bytes[i] != 0x26 && bytes[i] != 0x2e && bytes[i] != 0x36 && bytes[i] != 0x3e && bytes[i] != 0xf0)
                        break;
        }

        /* The machine before the instruction */
        memset(&cpu_state, 0, sizeof(cpu_state));
        for (r = 0; r < R_COUNT; r++)
                if (x86_index[r] >= 0)
                        cpu_state.regs[x86_index[r]].w = init.regs[r];
        loadseg(init.regs[R_DS], &cpu_state.seg_ds);
        loadseg(init.regs[R_ES], &cpu_state.seg_es);
        loadseg(init.regs[R_SS], &cpu_state.seg_ss);
        loadcs(init.regs[R_CS]);
        cpu_state.pc = init.regs[R_IP];
        cpu_state.flags = (init.regs[R_FLAGS] & 0x0fd5) | 2;
        for (i = 0; i < init.ram_count; i++)
                ram[u32(init.ram + i * 5) & 0xfffff] = init.ram[i * 5 + 4];
        cpu808x_reset_internal();
        pic.pend = 0;
        pic.mask = 0xff;
        nmi = 0;
        nmi_enable = 1;
        nmi_mask = 0;
        tsc = 0;
        timer_target = 0x7fffffff;
        hasfpu = 0;

        /* One instruction; a REP string instruction may need more calls. */
        calls = 0;
        do {
                cycles = 0;
                if (!lua_cpu_ready() || lua_cpu_exec(1)) {
                        fprintf(stderr, "no Lua core runs %s, or it raised an error and was dropped\n", cpu_s->name);
                        exit(2);
                }
                calls++;
        } while (has_rep && CS == init.regs[R_CS] && cpu_state.pc == init.regs[R_IP] && calls < 200000);

        /* Compare */
        for (r = 0; r < R_COUNT; r++) {
                uint16_t got = got_reg(r), m = fin.mask[r];
                if ((got & m) != (want[r] & m)) {
                        ok = 0;
                        snprintf(failures + strlen(failures), sizeof(failures) - strlen(failures),
                                 "  %s: %04X, expected %04X (compared %04X)\n", reg_names[r], got, want[r], m);
                }
        }
        for (i = 0; i < fin.ram_count; i++) {
                uint32_t a = u32(fin.ram + i * 5) & 0xfffff;
                uint8_t w = fin.ram[i * 5 + 4], m = mem_mask(&fin, a);
                if ((ram[a] & m) != (w & m)) {
                        ok = 0;
                        snprintf(failures + strlen(failures), sizeof(failures) - strlen(failures),
                                 "  [%05X]: %02X, expected %02X\n", a, ram[a], w);
                }
        }
        if (!ok && print) {
                printf("%s on %s: test \"%.*s\" (", file, cpu_s->name, (int)name_len, name);
                for (i = 0; i < nbytes; i++)
                        printf("%s%02X", i ? " " : "", bytes[i]);
                printf(") failed:\n%s", failures);
                printf("  before:");
                for (r = 0; r < R_COUNT; r++)
                        printf(" %s=%04X", reg_names[r], init.regs[r]);
                printf("\n");
        }

        reset_ram_entries(&init);
        reset_ram_entries(&fin);
        return ok;
}

static int run_file(const char *path, const char *label) {
        buf_t b;
        const uint8_t *p, *end;
        int count = 0, failed = 0;

        if (read_gz(path, &b)) {
                printf("%s: cannot read %s\n", label, path);
                return -1;
        }
        p = b.p;
        end = b.p + b.len;
        while (p + 8 <= end) {
                uint32_t l = u32(p + 4);
                if (!memcmp(p, "TEST", 4)) {
                        count++;
                        if (!run_test(label, p + 8, l, verbose || failed < 3))
                                failed++;
                }
                p += 8 + l;
        }
        free(b.p);
        total_tests += count;
        total_failed += failed;
        if (failed)
                printf("%s on %s: %d of %d tests failed\n", label, cpu_s->name, failed, count);
        return failed;
}

static int name_compare(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static void run_dir(const char *data, const char *sub, const char *only) {
        char dir[1024], path[1200], label[256];
        char *names[1024];
        int count = 0, c;
#ifdef _WIN32
        WIN32_FIND_DATAA fd;
        HANDLE h;

        snprintf(dir, sizeof(dir), "%s/%s", data, sub);
        snprintf(path, sizeof(path), "%s\\*.MOO.gz", dir);
        h = FindFirstFileA(path, &fd);
        if (h == INVALID_HANDLE_VALUE) {
                printf("cannot open %s\n", dir);
                total_failed++;
                return;
        }
        do
                names[count++] = strdup(fd.cFileName);
        while (count < 1024 && FindNextFileA(h, &fd));
        FindClose(h);
#else
        struct dirent *e;
        DIR *d;

        snprintf(dir, sizeof(dir), "%s/%s", data, sub);
        d = opendir(dir);
        if (!d) {
                printf("cannot open %s\n", dir);
                total_failed++;
                return;
        }
        while ((e = readdir(d)) && count < 1024) {
                size_t n = strlen(e->d_name);
                if (n > 7 && !strcmp(e->d_name + n - 7, ".MOO.gz"))
                        names[count++] = strdup(e->d_name);
        }
        closedir(d);
#endif
        qsort(names, count, sizeof(names[0]), name_compare);
        for (c = 0; c < count; c++) {
                snprintf(label, sizeof(label), "%s/%.*s", sub, (int)(strlen(names[c]) - 7), names[c]);
                snprintf(path, sizeof(path), "%s/%s", dir, names[c]);
                if (!only || !strncmp(label, only, strlen(only)))
                        run_file(path, label);
                free(names[c]);
        }
}

/* ---- Scenarios: what one instruction at a time cannot show ---- */

static int scenario_failures;

#define CHECK(cond)                                                                                                              \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        printf("FAIL %s on %s, line %d: %s\n", scenario, cpu_s->name, __LINE__, #cond);                          \
                        scenario_failures++;                                                                                     \
                }                                                                                                                \
        } while (0)

#define CODE_CS 0x1000
#define HANDLER_CS 0x0050
#define STACK_SS 0x2000
#define STACK_SP 0x1000

/* Run for cycs clocks from an instruction boundary (with cycs = 1, one
   instruction or interrupt). */
static void exec1(int cycs) {
        cycles = 0;
        if (!lua_cpu_ready() || lua_cpu_exec(cycs)) {
                fprintf(stderr, "no Lua core runs %s, or it raised an error and was dropped\n", cpu_s->name);
                exit(2);
        }
}

/* A machine with the code at CODE_CS:0, every interrupt vector pointing at
   an IRET at HANDLER_CS:0, and no interrupt pending. */
static void scenario_setup(const uint8_t *code, int len) {
        int c;

        memset(ram, 0x90, 0x100000);
        for (c = 0; c < 256; c++) {
                ram[c * 4] = 0;
                ram[c * 4 + 1] = 0;
                ram[c * 4 + 2] = HANDLER_CS & 0xff;
                ram[c * 4 + 3] = HANDLER_CS >> 8;
        }
        ram[HANDLER_CS << 4] = 0xcf; /* IRET */
        memcpy(&ram[CODE_CS << 4], code, len);
        memset(&cpu_state, 0, sizeof(cpu_state));
        loadcs(CODE_CS);
        loadseg(STACK_SS, &cpu_state.seg_ss);
        loadseg(0x3000, &cpu_state.seg_ds);
        loadseg(0x4000, &cpu_state.seg_es);
        SP = STACK_SP;
        cpu_state.pc = 0;
        cpu_state.flags = 2;
        cpu808x_reset_internal();
        pic.pend = 0;
        pic.mask = 0;
        nmi = 0;
        nmi_enable = 1;
        nmi_mask = 0;
        tsc = 0;
        timer_target = 0x7fffffff;
        hasfpu = 0;
        cycles = 0;
}

static uint16_t stack_word(int n) {
        uint32_t a = (STACK_SS << 4) + ((SP + n * 2) & 0xffff);
        return ram[a] | (ram[a + 1] << 8);
}

static void run_scenarios(void) {
        const char *scenario;
        int c, start_ins;

        scenario = "invalid opcode 0F returns after the opcode";
        {
                static const uint8_t code[] = {0x0f, 0x90};
                scenario_setup(code, sizeof(code));
                exec1(1);
                CHECK(CS == HANDLER_CS && cpu_state.pc == 0);
                CHECK(stack_word(0) == 1 && stack_word(1) == CODE_CS);
        }

        scenario = "divide error returns after the instruction";
        {
                static const uint8_t code[] = {0xf6, 0xf3, 0x90}; /* DIV BL */
                scenario_setup(code, sizeof(code));
                BX = 0;
                AX = 1234;
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 2);
        }

        scenario = "MUL changes ZF, as on Intel chips (NEC V20/V30 keep it)";
        {
                static const uint8_t code[] = {
                        0x30, 0xc0, /* XOR AL,AL: ZF = 1 */
                        0xb0, 0x40, /* MOV AL,40h */
                        0xf6, 0xe0, /* MUL AL: AX = 1000h */
                };
                scenario_setup(code, sizeof(code));
                for (c = 0; c < 3; c++)
                        exec1(1);
                CHECK(AX == 0x1000 && !(cpu_state.flags & Z_FLAG));
        }

        scenario = "peripheral control block: relocation, read back, ESC trap";
        {
                static const uint8_t code[] = {
                        0xba, 0xfe, 0xff, /* MOV DX,FFFE */
                        0xb8, 0xff, 0xa0, /* MOV AX,A0FF: ESC trap on, block at FF00 */
                        0xef,             /* OUT DX,AX */
                        0xb8, 0x00, 0x00, /* MOV AX,0 */
                        0xed,             /* IN AX,DX */
                        0x2e, 0xd8, 0xc0, /* CS: FADD ST,ST(0) -> interrupt 7 */
                };
                scenario_setup(code, sizeof(code));
                for (c = 0; c < 5; c++)
                        exec1(1);
                CHECK(AX == 0xa0ff);
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 11); /* the prefix */
                /* Move the block to ports 1000-10FF; FFFE is an ISA port again. */
                {
                        static const uint8_t code2[] = {
                                0xba, 0xfe, 0xff, /* MOV DX,FFFE */
                                0xb8, 0x10, 0x20, /* MOV AX,2010 */
                                0xee,             /* OUT DX,AL: a byte write writes all of AX */
                                0xba, 0xfe, 0x10, /* MOV DX,10FE */
                                0xed,             /* IN AX,DX */
                                0x8b, 0xd8,       /* MOV BX,AX */
                                0xba, 0xfe, 0xff, /* MOV DX,FFFE */
                                0xed,             /* IN AX,DX: the ISA bus, FFFF here */
                                0x8b, 0xc8,       /* MOV CX,AX */
                                0xb8, 0xff, 0x20, /* MOV AX,20FF */
                                0xba, 0xfe, 0x10, /* MOV DX,10FE */
                                0xef,             /* OUT DX,AX: back to FF00 */
                        };
                        scenario_setup(code2, sizeof(code2));
                        for (c = 0; c < 12; c++)
                                exec1(1);
                        CHECK(BX == 0x2010);
                        CHECK(CX == 0xffff);
                        CHECK(AX == 0x20ff && DX == 0x10fe && cpu_state.pc == sizeof(code2));
                }
                {
                        /* The ISA read in between */
                        static const uint8_t code3[] = {0xba, 0xfe, 0xff, 0xed}; /* MOV DX,FFFE; IN AX,DX */
                        scenario_setup(code3, sizeof(code3));
                        exec1(1);
                        exec1(1);
                        CHECK(AX == 0x20ff); /* the block is back at FF00 */
                }
        }

        scenario = "REP MOVSB with a segment prefix, interrupted, resumes from its first prefix";
        {
                static const uint8_t code[] = {0xf3, 0x2e, 0xa4, 0x90}; /* REP CS: MOVSB */
                scenario_setup(code, sizeof(code));
                for (c = 0; c < 100; c++)
                        ram[(CODE_CS << 4) + 0x100 + c] = c + 1;
                CX = 100;
                SI = 0x100;
                DI = 0;
                cpu_state.flags = 2 | I_FLAG;
                pic.pend = 0;
                exec1(40); /* some of the elements */
                CHECK(CX > 0 && CX < 100 && cpu_state.pc == 0);
                pic.pend = 1; /* IRQ 0, taken at the next boundary */
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 0 && stack_word(1) == CODE_CS);
                for (c = 0; c < 200 && !(CS == CODE_CS && cpu_state.pc == 3); c++)
                        exec1(1);
                CHECK(CX == 0 && SI == 0x164 && DI == 0x64);
                for (c = 0; c < 100; c++)
                        if (ram[(0x4000 << 4) + c] != c + 1)
                                break;
                CHECK(c == 100);
        }

        scenario = "HLT waits for an interrupt and returns after itself";
        {
                static const uint8_t code[] = {0xf4, 0x90};
                scenario_setup(code, sizeof(code));
                cpu_state.flags = 2 | I_FLAG;
                exec1(200);
                CHECK(CS == CODE_CS && cpu_state.pc == 1);
                pic.pend = 1;
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 1);
                exec1(1); /* IRET */
                exec1(1); /* NOP */
                CHECK(CS == CODE_CS && cpu_state.pc == 2);
        }

        scenario = "STI holds interrupts off for one instruction";
        {
                static const uint8_t code[] = {0xfb, 0x90, 0x90};
                scenario_setup(code, sizeof(code));
                pic.pend = 1;
                exec1(1); /* STI */
                exec1(1); /* NOP, no interrupt before it */
                CHECK(CS == CODE_CS && cpu_state.pc == 2);
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 2);
        }

        scenario = "MOV SS holds interrupts off for one instruction";
        {
                static const uint8_t code[] = {0x8e, 0xd0, 0x90, 0x90}; /* MOV SS,AX */
                scenario_setup(code, sizeof(code));
                AX = STACK_SS;
                cpu_state.flags = 2 | I_FLAG;
                exec1(1);
                pic.pend = 1;
                exec1(1);
                CHECK(CS == CODE_CS && cpu_state.pc == 3);
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 3);
        }

        scenario = "TF traps after each instruction";
        {
                static const uint8_t code[] = {0x90, 0x90};
                scenario_setup(code, sizeof(code));
                cpu_state.flags = 2 | T_FLAG;
                exec1(1);
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 1 && (stack_word(2) & T_FLAG));
                CHECK(!(cpu_state.flags & T_FLAG));
        }

        scenario = "the 80188 is slower than the 80186 on word moves";
        {
                /* MOV AX,imm16 x 1000 then a jump back: bus-bound on the 80188 */
                static uint8_t code[3003];
                double per[2];
                int k;
                CPU *saved = cpu_s;
                for (c = 0; c < 1000; c++) {
                        code[c * 3] = 0xb8;
                        code[c * 3 + 1] = c;
                        code[c * 3 + 2] = c >> 8;
                }
                code[3000] = 0xe9; /* JMP 0 */
                code[3001] = (uint8_t)(-3003);
                code[3002] = (uint8_t)((-3003) >> 8);
                for (k = 0; k < 2; k++) {
                        cpu_s = find_model(k ? "8088" : "8086", k ? "80188/8" : "80186/8");
                        is8086 = !k;
                        scenario_setup(code, sizeof(code));
                        start_ins = ins;
                        exec1(100000);
                        per[k] = 100000.0 / (ins - start_ins);
                }
                cpu_s = saved;
                is8086 = cpu_s->cpu_type == CPU_8086;
                printf("MOV AX,imm16: %.1f clocks on the 80186, %.1f on the 80188 (datasheet: 4)\n", per[0], per[1]);
                CHECK(per[0] >= 4 && per[0] < 8);
                CHECK(per[1] >= 11 && per[1] < 14);
        }
}

/* ---- Fuzz: random code for a long time, with timer interrupts and NMIs;
   the core must never fail ---- */

static void run_fuzz(int seeds) {
        uint32_t x = 12345;
        int seed, slice, c;
        long long instructions = 0;

        for (seed = 0; seed < seeds; seed++) {
#define RND() (x ^= x << 13, x ^= x >> 17, x ^= x << 5, x)
                for (c = 0; c < 0x100000; c++)
                        ram[c] = RND();
                memset(&cpu_state, 0, sizeof(cpu_state));
                for (c = 0; c < 8; c++)
                        cpu_state.regs[c].w = RND();
                loadcs(RND());
                loadseg(RND(), &cpu_state.seg_ds);
                loadseg(RND(), &cpu_state.seg_es);
                loadseg(RND(), &cpu_state.seg_ss);
                cpu_state.pc = RND() & 0xffff;
                cpu_state.flags = (RND() & 0x0ed5) | 2;
                cpu808x_reset_internal();
                pic.pend = 0;
                pic.mask = RND() & 0xff;
                nmi = 0;
                nmi_enable = 1;
                nmi_mask = seed & 1;
                tsc = 0;
                timer_target = 64;
                test_env.rng = RND() | 1;
                test_env.allow_nmi = seed & 1;
                hasfpu = 0;
                cycles = 0;
                c = ins;
                for (slice = 0; slice < 2000; slice++)
                        exec1(1 + RND() % 500);
                instructions += ins - c;
                if (cpu_state.pc > 0xffff) {
                        printf("fuzz seed %d: IP %08X out of range\n", seed, cpu_state.pc);
                        scenario_failures++;
                }
        }
        printf("fuzz on %s: %d programs, %lld instructions, no core failure\n", cpu_s->name, seeds, instructions);
}

/* ---- Bench: one fixed program, in slices of 1/100 s of the model's clock,
   to compare the speed of cores (as the 808x and 186 cores on the same
   code) ---- */

static void run_bench(int slices) {
        /* An outer loop of loads, stores, ALU work, a CALL, PUSH/POP and a
           conditional jump, 100 times, then a REP MOVSB of 16 bytes. */
        static const uint8_t code[] = {
                0xb9, 0x64, 0x00,       /* 00 mov cx,100 */
                0xbe, 0x00, 0x01,       /* 03 mov si,100h */
                0xbf, 0x00, 0x02,       /* 06 mov di,200h */
                0x8b, 0x04,             /* 09 mov ax,[si] */
                0x03, 0x40, 0x04,       /* 0B add ax,[bx+si+4] */
                0x89, 0x05,             /* 0E mov [di],ax */
                0x46,                   /* 10 inc si */
                0x31, 0xd2,             /* 11 xor dx,dx */
                0xe8, 0x10, 0x00,       /* 13 call 26h */
                0x50,                   /* 16 push ax */
                0x5b,                   /* 17 pop bx */
                0x3c, 0x05,             /* 18 cmp al,5 */
                0x74, 0x01,             /* 1A jz 1Dh */
                0x90,                   /* 1C nop */
                0xe2, 0xe4,             /* 1D loop 03h */
                0xb9, 0x10, 0x00,       /* 1F mov cx,16 */
                0xf3, 0xa4,             /* 22 rep movsb */
                0xeb, 0xda,             /* 24 jmp 00h */
                0xd1, 0xe0,             /* 26 shl ax,1 */
                0x25, 0xff, 0x7f,       /* 28 and ax,7FFFh */
                0xc3                    /* 2B ret */
        };
        int slice, slice_cycs = cpu_s->rspeed / 100, start_ins;
        clock_t start;
        double secs;

        /* BENCH_IO: a loop on IN AL,DX (as a wait for the vertical retrace) */
        static const uint8_t io_code[] = {0xba, 0xda, 0x03, 0xec, 0xa8, 0x08, 0x74, 0xfb, 0xeb, 0xf6};

        if (getenv("BENCH_IO"))
                scenario_setup(io_code, sizeof(io_code));
        else
                scenario_setup(code, sizeof(code));
        if (getenv("BENCH_IRQ")) { /* timer interrupts, as the fuzz test makes them */
                timer_target = 64;
                test_env.rng = 12345;
                cpu_state.flags |= 0x200;
        }
        start_ins = ins;
        start = clock();
        for (slice = 0; slice < slices; slice++)
                exec1(slice_cycs);
        secs = (double)(clock() - start) / CLOCKS_PER_SEC;
        printf("%s: %d slices of %d clocks in %.2f s: %.0f%% of real time, %.2f MIPS\n", cpu_s->name, slices,
               slice_cycs, secs, slices / 100.0 / secs * 100.0, (ins - start_ins) / secs / 1e6);
}

static CPU *find_model(const char *table, const char *name) {
        CPU *cpus = cpu_table_get(table);
        int c;
        for (c = 0; cpus && cpus[c].cpu_type != -1; c++)
                if (!strcmp(cpus[c].name, name))
                        return &cpus[c];
        return NULL;
}

int main(int argc, char **argv) {
        const char *plugin = TEST_186_PLUGIN, *only = NULL, *cpu_name = NULL, *data = NULL;
        CPU *cpus[2];
        int c, ncpus = 0, scenarios = 0, fuzz = 0, bench = 0;
        const char *bench_table = NULL, *bench_model = NULL;

        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "scenarios"))
                        scenarios = 1;
                else if (!strcmp(argv[c], "fuzz") && c + 1 < argc)
                        fuzz = atoi(argv[++c]);
                else if (!strcmp(argv[c], "bench") && c + 3 < argc) {
                        /* test-186 bench SLICES TABLE MODEL [--plugin FILE] */
                        bench = atoi(argv[++c]);
                        bench_table = argv[++c];
                        bench_model = argv[++c];
                }
                else if (!strcmp(argv[c], "--plugin") && c + 1 < argc)
                        plugin = argv[++c];
                else if (!strcmp(argv[c], "--only") && c + 1 < argc)
                        only = argv[++c];
                else if (!strcmp(argv[c], "--cpu") && c + 1 < argc)
                        cpu_name = argv[++c];
                else if (!strcmp(argv[c], "-v"))
                        verbose = 1;
                else
                        data = argv[c];
        }
        if (!data && !scenarios && !fuzz && !bench) {
                fprintf(stderr, "usage: test-186 DATA_DIR [--plugin FILE] [--cpu 80186|80188] [--only NAME] [-v]\n"
                                "       test-186 scenarios [--plugin FILE] [--cpu 80186|80188]\n"
                                "       test-186 fuzz PROGRAMS [--plugin FILE] [--cpu 80186|80188]\n");
                return 2;
        }

        test_env.verbose = 1; /* show why loading fails, if it does */
        if (lua_cpu_load_file(plugin)) {
                fprintf(stderr, "cannot load the 80186 core from %s\n", plugin);
                return 2;
        }
        test_env.verbose = 0;
        test_env.io_ff = 1; /* the tests' port reads return FFh */

        if (bench) {
                cpu_s = find_model(bench_table, bench_model);
                if (!cpu_s) {
                        fprintf(stderr, "no model %s in table %s\n", bench_model, bench_table);
                        return 2;
                }
                is8086 = cpu_s->cpu_type == CPU_8086;
                test_mem_init();
                run_bench(bench);
                return 0;
        }

        if (!cpu_name || !strcmp(cpu_name, "80186"))
                cpus[ncpus++] = find_model("8086", "80186/8");
        if (!cpu_name || !strcmp(cpu_name, "80188"))
                cpus[ncpus++] = find_model("8088", "80188/8");
        for (c = 0; c < ncpus; c++) {
                if (!cpus[c]) {
                        fprintf(stderr, "the plugin did not add the 80186/8 and 80188/8 models\n");
                        return 2;
                }
        }

        test_mem_init();
        memset(ram, 0x90, RAM_ALLOC);

        if (scenarios || fuzz) {
                for (c = 0; c < ncpus; c++) {
                        cpu_s = cpus[c];
                        is8086 = cpu_s->cpu_type == CPU_8086;
                        if (scenarios)
                                run_scenarios();
                        else
                                run_fuzz(fuzz);
                }
                printf("%s: %d failure(s)\n", scenario_failures ? "FAILED" : "passed", scenario_failures);
                return scenario_failures ? 1 : 0;
        }

        for (c = 0; c < ncpus; c++) {
                cpu_s = cpus[c];
                is8086 = cpu_s->cpu_type == CPU_8086;
                run_dir(data, "8086", only);
                run_dir(data, "v20", only);
        }
        printf("%llu of %llu tests passed\n", (unsigned long long)(total_tests - total_failed),
               (unsigned long long)total_tests);
        return (total_failed || !total_tests) ? 1 : 0;
}
