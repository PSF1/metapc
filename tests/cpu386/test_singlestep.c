/*
  SingleStepTests suites captured from a real 80286 and a real 80386EX
  (singlestep/data/80286 and 80386: see singlestep/README.md), run on any of
  the cores that test-386 runs.

  Each test gives the registers and the memory before one instruction, and
  what the chip left after it and after the HLT that follows (the author's
  way to see where it ended). The interpreter runs each test once. The
  dynarec interprets a block the first time and compiles it the second, so
  there each test runs three times from the same state and the third run is
  the one compared.

  Not compared: clock counts, the control and debug registers, and what the
  suite says is undefined (its RMSK or RM32 masks).

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "mem.h"
#include "timer.h"
#include "codegen.h"

#include "moo.h"
#include "test_386.h"

int loadseg(uint16_t seg, x86seg *s);
void loadcs(uint16_t seg);

/* The registers, in the order of the suites' 32-bit files (RG32) */
enum {
        R_CR0, R_CR3, R_EAX, R_EBX, R_ECX, R_EDX, R_ESI, R_EDI, R_EBP, R_ESP, R_CS, R_DS, R_ES, R_FS, R_GS, R_SS, R_EIP, R_FLAGS,
        R_DR6, R_DR7, R_COUNT
};
static const char *const names[R_COUNT] = {"cr0", "cr3", "eax", "ebx", "ecx", "edx", "esi", "edi", "ebp", "esp",
                                           "cs", "ds", "es", "fs", "gs", "ss", "eip", "flags", "dr6", "dr7"};
/* and in the order of the 16-bit ones (REGS) */
static const uint8_t order16[14] = {R_EAX, R_EBX, R_ECX, R_EDX, R_CS, R_SS, R_DS, R_ES, R_ESP, R_EBP, R_ESI, R_EDI, R_EIP, R_FLAGS};

typedef struct regs_t {
        uint32_t r[R_COUNT];
} regs_t;

static struct {
        const uint8_t *p;
        uint32_t len;
        regs_t init, want, mask;
        const uint8_t *ram_init, *ram_final;
        uint32_t ram_init_count, ram_final_count;
        int is_32;
        uint32_t flags_addr; /* where an exception pushed the flags, or -1 */
} t;

static void (*core_exec)(int cycs);
static int core_dynarec, verbose;
static regs_t file_mask;
static int total, failed_total, recompiled_total;

/* Read the registers in a chunk of either size, if [p, end) has one; those it does not give stay. */
static void read_regs(const uint8_t *p, const uint8_t *end, const char *name16, const char *name32, regs_t *to) {
        const uint8_t *c;
        uint32_t l, given;
        int n;

        if ((c = find_chunk(p, end, name16, &l))) {
                given = u16(c);
                c += 2;
                for (n = 0; n < 14; n++) {
                        if (given & (1 << n)) {
                                to->r[order16[n]] = u16(c);
                                c += 2;
                        }
                }
        } else if ((c = find_chunk(p, end, name32, &l))) {
                given = u32(c);
                c += 4;
                for (n = 0; n < R_COUNT; n++) {
                        if (given & (1u << n)) {
                                to->r[n] = u32(c);
                                c += 4;
                        }
                }
        }
}

static const uint8_t *read_ram(const uint8_t *p, const uint8_t *end, uint32_t *count) {
        uint32_t l;
        const uint8_t *c = find_chunk(p, end, "RAM ", &l);

        *count = c ? u32(c) : 0;
        return c ? c + 4 : NULL;
}

static void parse(const uint8_t *p, uint32_t len) {
        const uint8_t *end = p + len, *c;
        uint32_t l, reg_len;

        p += 4; /* the index */
        t.p = p;
        t.len = len - 4;
        t.flags_addr = -1;
        if ((c = find_chunk(p, end, "EXCP", &l)))
                t.flags_addr = u32(c + 1);
        c = find_chunk(p, end, "INIT", &l);
        memset(&t.init, 0, sizeof(t.init));
        read_regs(c, c + l, "REGS", "RG32", &t.init);
        t.ram_init = read_ram(c, c + l, &t.ram_init_count);
        c = find_chunk(p, end, "FINA", &l);
        t.want = t.init;
        t.is_32 = find_chunk(c, c + l, "RG32", &reg_len) != NULL;
        t.mask = file_mask;
        read_regs(c, c + l, "REGS", "RG32", &t.want);
        read_regs(c, c + l, "RMSK", "RM32", &t.mask);
        t.ram_final = read_ram(c, c + l, &t.ram_final_count);
}

/* A byte of memory, written as the CPU does: the dynarec sees that code there changed. */
static void poke(uint32_t addr, uint8_t val) { mem_write_ramb_page(addr, val, &pages[addr >> 12]); }

static void clear_memory(void) {
        memset(ram, 0x90, mem_size * 1024);
        codegen_reset();
        flushmmucache();
}

static void set_state(void) {
        const uint32_t *r = t.init.r;
        uint32_t c;

        cpu_state.abrt = 0;
        cr0 = 0;
        use32 = 0;
        stack32 = 0;
        EAX = r[R_EAX];
        EBX = r[R_EBX];
        ECX = r[R_ECX];
        EDX = r[R_EDX];
        ESI = r[R_ESI];
        EDI = r[R_EDI];
        EBP = r[R_EBP];
        ESP = r[R_ESP];
        loadseg(r[R_DS], &cpu_state.seg_ds);
        loadseg(r[R_ES], &cpu_state.seg_es);
        loadseg(r[R_FS], &cpu_state.seg_fs);
        loadseg(r[R_GS], &cpu_state.seg_gs);
        loadseg(r[R_SS], &cpu_state.seg_ss);
        loadcs(r[R_CS]);
        cpu_state.pc = r[R_EIP];
        cpu_state.eaaddr = 0x87654321; /* of the instruction before: nothing may depend on it */
        cpu_state.flags = r[R_FLAGS];
        cpu_state.eflags = 0;
        flags_extract();
        for (c = 0; c < t.ram_init_count; c++)
                poke(u32(t.ram_init + c * 5), t.ram_init[c * 5 + 4]);
}

/* Run the instruction and the HLT after it: 0, or -1 if it does not get there. */
static int run(void) {
        int steps;

        cpu_halted = 0;
        cpu_end_block_after_ins = 0;
        for (steps = 0; steps < 2000 && !cpu_halted; steps++) {
                cycles = 0;
                if (core_dynarec) {
                        cycles_main = 1 - 2000; /* one block, as in test_ops.c */
                        core_exec(2000);
                } else {
                        timer_target = (uint32_t)tsc;
                        core_exec(1);
                }
        }
        flags_rebuild();
        return cpu_halted ? 0 : -1;
}

static void got_regs(regs_t *g) {
        *g = t.want; /* those not compared */
        g->r[R_EAX] = EAX;
        g->r[R_EBX] = EBX;
        g->r[R_ECX] = ECX;
        g->r[R_EDX] = EDX;
        g->r[R_ESI] = ESI;
        g->r[R_EDI] = EDI;
        g->r[R_EBP] = EBP;
        g->r[R_ESP] = ESP;
        g->r[R_CS] = CS;
        g->r[R_DS] = DS;
        g->r[R_ES] = ES;
        g->r[R_FS] = FS;
        g->r[R_GS] = GS;
        g->r[R_SS] = SS;
        g->r[R_EIP] = cpu_state.pc + 1; /* the suite's is after the HLT */
        g->r[R_FLAGS] = cpu_state.flags;
}

static uint8_t mem_mask(uint32_t addr) {
        if (addr == t.flags_addr)
                return t.mask.r[R_FLAGS] & 0xff;
        if (addr == t.flags_addr + 1)
                return (t.mask.r[R_FLAGS] >> 8) & 0xff;
        return 0xff;
}

static void show_test(const char *label, uint32_t index) {
        uint32_t l, n;
        const uint8_t *c = find_chunk(t.p, t.p + t.len, "NAME", &l);

        printf("%s test %u \"%.*s\" (", label, index, c ? (int)u32(c) : 0, c ? (const char *)c + 4 : "");
        if ((c = find_chunk(t.p, t.p + t.len, "BYTS", &l)))
                for (n = 0; n < u32(c); n++)
                        printf("%s%02X", n ? " " : "", c[4 + n]);
        printf(")");
        if ((c = find_chunk(t.p, t.p + t.len, "EXCP", &l)))
                printf(", exception %u,", c[0]);
        printf(" failed:\n");
}

/* Compare the state with the chip's; with label set, print what differs. */
static int compare(int ended, const char *label, uint32_t index) {
        regs_t got;
        uint32_t c;
        int same = !ended, n;

        got_regs(&got);
        if (label) {
                show_test(label, index);
                if (ended)
                        printf("  it does not get to the HLT\n");
        }
        for (n = 0; n < R_COUNT; n++) {
                uint32_t m = t.mask.r[n];

                if (n == R_FLAGS || (n >= R_CS && n <= R_SS))
                        m &= 0xffff;
                if (n == R_EIP && !t.is_32) /* the HLT was at FFFFh */
                        m &= 0xffff;
                if ((got.r[n] ^ t.want.r[n]) & m) {
                        same = 0;
                        if (label)
                                printf("  %s: %X, expected %X (compared %X)\n", names[n], got.r[n], t.want.r[n], m);
                }
        }
        for (c = 0; c < t.ram_final_count; c++) {
                uint32_t a = u32(t.ram_final + c * 5);
                uint8_t w = t.ram_final[c * 5 + 4];

                if ((ram[a] ^ w) & mem_mask(a)) {
                        same = 0;
                        if (label)
                                printf("  [%06X]: %02X, expected %02X\n", a, ram[a], w);
                }
        }
        if (label) {
                printf("  before:");
                for (n = R_EAX; n <= R_FLAGS; n++)
                        printf(" %s=%X", names[n], t.init.r[n]);
                printf("\n");
        }
        return same;
}

static void run_file(const char *path, const char *label) {
        buf_t b;
        const uint8_t *p, *end;
        int count = 0, failed = 0;

        if (read_gz(path, &b)) {
                printf("cannot read %s\n", path);
                failed_total++;
                return;
        }
        memset(&file_mask, 0xff, sizeof(file_mask));
        end = b.p + b.len;
        read_regs(b.p, end, "RMSK", "RM32", &file_mask);
        for (p = b.p; p + 8 <= end; p += 8 + u32(p + 4)) {
                int ended = 0, pass, blocks = 0, ok;
                uint32_t c;

                if (memcmp(p, "TEST", 4))
                        continue;
                parse(p + 8, u32(p + 4));
                for (pass = 0; pass < (core_dynarec ? 3 : 1); pass++) {
                        set_state();
                        blocks = cpu_recomp_blocks;
                        ended = run();
                }
                recompiled_total += cpu_recomp_blocks != blocks;
                count++;
                ok = compare(ended, NULL, 0);
                if (!known_result(label, u32(p + 8), ok)) {
                        if (!ok && !known_list_failures && (verbose || failed < 3))
                                compare(ended, label, u32(p + 8));
                        failed++;
                }
                for (c = 0; c < t.ram_init_count; c++)
                        poke(u32(t.ram_init + c * 5), 0x90);
                for (c = 0; c < t.ram_final_count; c++)
                        poke(u32(t.ram_final + c * 5), 0x90);
                if (!ok) /* it may have written anywhere: the next test must not see it */
                        clear_memory();
        }
        free(b.p);
        total += count;
        failed_total += failed;
        if (failed && !known_list_failures)
                printf("%s: %d of %d tests failed\n", label, failed, count);
}

int test_singlestep(void (*exec)(int cycs), int dynarec, const char *data, const char *suite, const char *only, int all) {
        core_exec = exec;
        core_dynarec = dynarec;
        verbose = all;
        test_boot(0);
        /* the suites have 16 MB of RAM with no hole for the video and the BIOS */
        mem_set_mem_state(0xa0000, 0x60000, MEM_READ_INTERNAL | MEM_WRITE_INTERNAL);
        clear_memory();
        test_io_ff = 1;
        if (moo_run_dir(data, suite, only, run_file) < 0)
                return 1;
        printf("%d of %d tests as expected on %s, %llu of them known failures", total - failed_total, total, cpu_s->name,
               (unsigned long long)known_failed);
        if (dynarec)
                printf("; %d ran recompiled", recompiled_total);
        printf("\n");
        return failed_total || !total;
}
