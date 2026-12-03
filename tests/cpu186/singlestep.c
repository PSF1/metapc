/*
  Running SingleStepTests files on a Lua CPU core: see singlestep.h.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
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
#include "singlestep.h"

extern int is8086;
extern int nmi;
extern int ins;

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

int ss_verbose;
uint16_t ss_flags_ignore;
uint64_t ss_total_tests, ss_total_failed;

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
                return (cpu_state.flags & ~ss_flags_ignore) | 0xf000;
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
                /* F2 F3 (and REPNC, REPC on the NEC chips) */
                if (bytes[i] == 0xf2 || bytes[i] == 0xf3 || bytes[i] == 0x64 || bytes[i] == 0x65)
                        has_rep = 1;
                else if (bytes[i] != 0x26 && bytes[i] != 0x2e && bytes[i] != 0x36 && bytes[i] != 0x3e && bytes[i] != 0xf0 &&
                         bytes[i] != 0xf1)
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
                        if (!run_test(label, p + 8, l, ss_verbose || failed < 3))
                                failed++;
                }
                p += 8 + l;
        }
        free(b.p);
        ss_total_tests += count;
        ss_total_failed += failed;
        if (failed)
                printf("%s on %s: %d of %d tests failed\n", label, cpu_s->name, failed, count);
        return failed;
}

static int name_compare(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

void ss_run_dir(const char *data, const char *sub, const char *only) {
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
                ss_total_failed++;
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
                ss_total_failed++;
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

/* ---- Scenarios ---- */

int scenario_failures;

/* Run for cycs clocks from an instruction boundary (with cycs = 1, one
   instruction or interrupt). */
void exec1(int cycs) {
        cycles = 0;
        if (!lua_cpu_ready() || lua_cpu_exec(cycs)) {
                fprintf(stderr, "no Lua core runs %s, or it raised an error and was dropped\n", cpu_s->name);
                exit(2);
        }
}

/* A machine with the code at CODE_CS:0, every interrupt vector pointing at
   an IRET at HANDLER_CS:0, and no interrupt pending. */
void scenario_setup(const uint8_t *code, int len) {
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

uint16_t stack_word(int n) {
        uint32_t a = (STACK_SS << 4) + ((SP + n * 2) & 0xffff);
        return ram[a] | (ram[a + 1] << 8);
}

/* ---- Fuzz: random code for a long time, with timer interrupts and NMIs;
   the core must never fail ---- */

void run_fuzz(int seeds) {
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

void run_bench(int slices) {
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

CPU *find_model(const char *table, const char *name) {
        CPU *cpus = cpu_table_get(table);
        int c;
        for (c = 0; cpus && cpus[c].cpu_type != -1; c++)
                if (!strcmp(cpus[c].name, name))
                        return &cpus[c];
        return NULL;
}
