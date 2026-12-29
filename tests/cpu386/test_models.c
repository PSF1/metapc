/*
  Every CPU model from the 386 up, as software sees it: the signature in DX
  after a reset, whether EFLAGS.ID can be changed and CPUID runs, what CPUID
  says, and whether the instructions it announces run and those it does not
  are invalid (#UD). One real mode program asks everything; the #UD handler
  notes it and goes on at the address in SI.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "timer.h"
#include "cpu_plugins.h"

#include "test_386.h"

#define SEG (TEST_RM_CS << 4)
#define HANDLER 0x0700
#define RESULTS 0x0800 /* a dword each */
#define SCRATCH 0x0900

static uint32_t pos, results;

static void bytes(const uint8_t *b, int n) {
        while (n--)
                ram[SEG + pos++] = *b++;
}
#define CODE(...)                                                                                                                \
        do {                                                                                                                     \
                static const uint8_t code_[] = {__VA_ARGS__};                                                                    \
                bytes(code_, sizeof(code_));                                                                                     \
        } while (0)

/* movl %reg, %cs:the next result; returns its number */
static int store(int reg) {
        uint8_t code[] = {0x2e, 0x66, 0x89, 0x06 | (reg << 3), 0, 0};

        code[4] = (RESULTS + results * 4) & 0xff;
        code[5] = (RESULTS + results * 4) >> 8;
        bytes(code, sizeof(code));
        return results++;
}
static uint32_t result(int n) {
        uint32_t v;

        memcpy(&v, &ram[SEG + RESULTS + n * 4], 4);
        return v;
}

/* Run an instruction; EBP is 1 if it was invalid */
static int invalid(const uint8_t *code, int n) {
        uint32_t next = pos + 3 + 3 + n;
        uint8_t mov_si[] = {0xbe, next & 0xff, next >> 8};

        bytes(mov_si, 3);
        CODE(0x66, 0x31, 0xed); /* xorl %ebp, %ebp */
        bytes(code, n);
        return store(5);
}
#define INVALID(var, ...)                                                                                                        \
        do {                                                                                                                     \
                static const uint8_t insn_[] = {__VA_ARGS__};                                                                    \
                var = invalid(insn_, sizeof(insn_));                                                                             \
        } while (0)

static int failures;

static int check(const char *table, CPU *c, const char *what, uint32_t got, uint32_t want) {
        if (got == want)
                return 0;
        printf("%s, %s: %s is %x, should be %x\n", table, c->name, what, got, want);
        failures++;
        return 1;
}

static const char *vendor(int type) {
        switch (type) {
        case CPU_Am486SX:
        case CPU_Am486DX:
        case CPU_K6:
        case CPU_K6_2:
        case CPU_K6_3:
        case CPU_K6_2P:
        case CPU_K6_3P:
                return "AuthenticAMD";
        case CPU_Cx6x86:
        case CPU_Cx6x86L:
        case CPU_Cx6x86MX:
        case CPU_CxGX1:
                return "CyrixInstead";
        case CPU_WINCHIP:
        case CPU_WINCHIP2:
        case CPU_CYRIX_III:
                return "CentaurHauls";
        }
        return "GenuineIntel";
}

static uint64_t rdmsr(uint32_t n) {
        ECX = n;
        EAX = EDX = 0;
        cpu_RDMSR();
        return EAX | ((uint64_t)EDX << 32);
}
static void wrmsr(uint32_t n, uint64_t v) {
        ECX = n;
        EAX = (uint32_t)v;
        EDX = v >> 32;
        cpu_WRMSR();
}
static uint32_t cpuid_edx(uint32_t leaf) {
        EAX = leaf;
        cpu_CPUID();
        return EDX;
}
static uint8_t cyrix_reg(int reg) {
        cyrix_write(0x22, reg, NULL);
        return cyrix_read(0x23, NULL);
}
static void cyrix_set(int reg, uint8_t v) {
        cyrix_write(0x22, reg, NULL);
        cyrix_write(0x23, v, NULL);
}

/* The registers that are not asked with instructions: MSRs with a value of
   their own and Cyrix's configuration registers (ports 22h and 23h) */
static void registers_test(const char *table, CPU *c) {
        int type = c->cpu_type, n;

        if (cpu_has_feature(CPU_FEATURE_RDTSC) && cpu_has_feature(CPU_FEATURE_MSR)) {
                wrmsr(0x10, 0x123456789aull);
                check(table, c, "the TSC written by WRMSR, high half", rdmsr(0x10) >> 32, 0x12);
                check(table, c, "the TSC written by WRMSR, low half", (uint32_t)rdmsr(0x10), 0x3456789a);
        }
        if (type == CPU_PENTIUMPRO || type == CPU_PENTIUM_2 || type == CPU_CELERON || type == CPU_CELERON_A) {
                for (n = 0x174; n <= 0x176; n++)
                        wrmsr(n, 0x1230 + n);
                for (n = 0x174; n <= 0x176; n++)
                        check(table, c, "a SYSENTER MSR", (uint32_t)rdmsr(n), 0x1230 + n);
        }
        if (type == CPU_WINCHIP || type == CPU_WINCHIP2 || type == CPU_CYRIX_III) {
                uint32_t fcr = (uint32_t)rdmsr(0x107);

                check(table, c, "FCR.EMMX after a reset", (fcr >> 9) & 1, 1);
                check(table, c, "FCR.ECX8 after a reset", (fcr >> 1) & 1, 0);
                wrmsr(0x107, fcr | 2);
                check(table, c, "CPUID's CX8 bit with FCR.ECX8", (cpuid_edx(1) >> 8) & 1, 1);
                wrmsr(0x107, fcr & ~(1 << 9));
                check(table, c, "CPUID's MMX bit without FCR.EMMX", (cpuid_edx(1) >> 23) & 1, 0);
                check(table, c, "MMX without FCR.EMMX", !!cpu_has_feature(CPU_FEATURE_MMX), 0);
                wrmsr(0x107, fcr);
                check(table, c, "CPUID's CX8 bit without FCR.ECX8", (cpuid_edx(1) >> 8) & 1, 0);
                check(table, c, "MMX with FCR.EMMX again", !!cpu_has_feature(CPU_FEATURE_MMX), 1);
        }
        if (cpu_iscyrix) {
                check(table, c, "DIR0", cyrix_reg(0xfe), c->cyrix_id & 0xff);
                check(table, c, "DIR1", cyrix_reg(0xff), c->cyrix_id >> 8);
                cyrix_set(0xc3, 0);
                check(table, c, "CCR4 without MAPEN", cyrix_reg(0xe8), 0xff);
        }
}

static void model_test(const char *table, CPU *c, const char *fpu_name, void (*exec)(int cycs)) {
        static const uint8_t handler[] = {0x66, 0xbd, 1, 0, 0, 0, /* movl $1, %ebp */
                                          0xbc, 0x00, 0xe0,       /* movw $0xe000, %sp */
                                          0xff, 0xe6};            /* jmp *%si */
        int id, no_cpuid, leaf0[4], leaf1[2], ext0, ext1, no_tsc, no_msr, no_cx8, no_cmov, no_emms, no_femms, fpu;
        int no_cr4, vme, pse, r;
        uint32_t edx, ext = 0;
        char name[13], spec[96];

        snprintf(spec, sizeof(spec), "%s:%s", table, c->name);
        test_machine_init(spec, fpu_name);
        test_boot_real();
        cpu_set_edx();
        check(table, c, "DX after a reset", EDX, c->edx_reset);

        if (c->cpu_type == CPU_Cx6x86) {
                /* CPUID is off until CCR4.CPUIDEN is set */
                check(table, c, "CPUID after a reset", CPUID, 0);
                cyrix_set(0xc3, 0x10);
                cyrix_set(0xe8, 0x80);
                cyrix_set(0xc3, 0);
        }

        pos = 0x100;
        results = 0;
        ram[6 * 4] = HANDLER & 0xff;
        ram[6 * 4 + 1] = HANDLER >> 8;
        ram[6 * 4 + 2] = TEST_RM_CS & 0xff;
        ram[6 * 4 + 3] = TEST_RM_CS >> 8;
        memcpy(&ram[SEG + HANDLER], handler, sizeof(handler));
        CODE(0x0e, 0x1f); /* pushw %cs; popw %ds */
        CODE(0x66, 0x9c, 0x66, 0x58, 0x66, 0x89, 0xc1, /* pushfl; popl %eax; movl %eax, %ecx */
             0x66, 0x35, 0x00, 0x00, 0x20, 0x00,       /* xorl $0x200000, %eax */
             0x66, 0x50, 0x66, 0x9d,                   /* pushl %eax; popfl */
             0x66, 0x9c, 0x66, 0x58, 0x66, 0x31, 0xc8);  /* pushfl; popl %eax; xorl %ecx, %eax */
        id = store(0);
        CODE(0x66, 0x31, 0xc0);
        INVALID(no_cpuid, 0x0f, 0xa2);
        CODE(0x66, 0x31, 0xc0);
        INVALID(r, 0x0f, 0xa2);
        for (r = 0; r < 4; r++)
                leaf0[r] = store(r);
        CODE(0x66, 0xb8, 1, 0, 0, 0);
        INVALID(r, 0x0f, 0xa2);
        leaf1[0] = store(0);
        leaf1[1] = store(2);
        CODE(0x66, 0xb8, 0, 0, 0, 0x80);
        INVALID(r, 0x0f, 0xa2);
        ext0 = store(0);
        CODE(0x66, 0xb8, 1, 0, 0, 0x80);
        INVALID(r, 0x0f, 0xa2);
        ext1 = store(2);
        INVALID(no_tsc, 0x0f, 0x31);
        CODE(0x66, 0xb9, 0x10, 0, 0, 0);
        INVALID(no_msr, 0x0f, 0x32);
        INVALID(no_cx8, 0x0f, 0xc7, 0x0e, SCRATCH & 0xff, SCRATCH >> 8);
        INVALID(no_cmov, 0x0f, 0x44, 0xc0);
        INVALID(no_emms, 0x0f, 0x77);
        INVALID(no_femms, 0x0f, 0x0e);
        CODE(0x66, 0x31, 0xc0);
        INVALID(no_cr4, 0x0f, 0x22, 0xe0); /* movl %eax, %cr4 */
        CODE(0x66, 0xb8, 1, 0, 0, 0);
        INVALID(r, 0x0f, 0x22, 0xe0, 0x0f, 0x20, 0xe0);
        vme = store(0);
        CODE(0x66, 0xb8, 0x10, 0, 0, 0);
        INVALID(r, 0x0f, 0x22, 0xe0, 0x0f, 0x20, 0xe0);
        pse = store(0);
        CODE(0x66, 0xb8, 0x5a, 0x5a, 0, 0, 0xdb, 0xe3, 0xdf, 0xe0); /* fninit; fnstsw %ax */
        fpu = store(0);
        CODE(0xeb, 0xfe);
        if (pos >= HANDLER) {
                printf("the program is too long\n");
                failures++;
                return;
        }
        timer_target = (uint32_t)tsc + 40000;
        cycles = 0;
        exec(40000);
        if (check(table, c, "where the program ended", cpu_state.pc, pos - 2))
                return;

        check(table, c, "EFLAGS.ID changes", result(id) != 0, !result(no_cpuid));
        check(table, c, "CPUID runs", !result(no_cpuid), c->cpuid_model != 0);
        check(table, c, "the FPU answers", result(fpu) == 0, fpu_type != FPU_NONE);
        if (result(no_cpuid)) {
                check(table, c, "RDTSC runs", !result(no_tsc), 0);
                check(table, c, "RDMSR runs", !result(no_msr), 0);
                check(table, c, "CMPXCHG8B runs", !result(no_cx8), 0);
                check(table, c, "CMOV runs", !result(no_cmov), 0);
                check(table, c, "EMMS runs", !result(no_emms), 0);
                check(table, c, "FEMMS runs", !result(no_femms), 0);
                check(table, c, "CR4 is there", !result(no_cr4), 0);
                registers_test(table, c);
                return;
        }
        uint32_t text[3] = {result(leaf0[3]), result(leaf0[2]), result(leaf0[1])}; /* EBX, EDX, ECX */
        memcpy(name, text, 12);
        name[12] = 0;
        if (strcmp(name, vendor(c->cpu_type))) {
                printf("%s, %s: the vendor is \"%s\", should be \"%s\"\n", table, c->name, name, vendor(c->cpu_type));
                failures++;
        }
        check(table, c, "CPUID's signature", result(leaf1[0]), c->cpuid_model);
        check(table, c, "DX after a reset (against CPUID's signature)", c->edx_reset, c->cpuid_model);
        edx = result(leaf1[1]);
        if (result(ext0) >= 0x80000001)
                ext = result(ext1);
        check(table, c, "CPUID's FPU bit", edx & 1, fpu_type != FPU_NONE);
        check(table, c, "RDTSC runs (against CPUID)", !result(no_tsc), (edx >> 4) & 1);
        check(table, c, "RDMSR runs (against CPUID)", !result(no_msr), (edx >> 5) & 1);
        /* the WinChips and the Cyrix III have CMPXCHG8B whatever CPUID says:
           it is hidden until software sets a bit of the FCR */
        if (strcmp(name, "CentaurHauls"))
                check(table, c, "CMPXCHG8B runs (against CPUID)", !result(no_cx8), (edx >> 8) & 1);
        check(table, c, "CMOV runs (against CPUID)", !result(no_cmov), (edx >> 15) & 1);
        check(table, c, "EMMS runs (against CPUID)", !result(no_emms), (edx >> 23) & 1);
        check(table, c, "FEMMS runs (against CPUID)", !result(no_femms), ext >> 31);
        check(table, c, "CR4.VME can be set (against CPUID)", !result(no_cr4) && (result(vme) & 1), (edx >> 1) & 1);
        check(table, c, "CR4.PSE can be set (against CPUID)", !result(no_cr4) && ((result(pse) >> 4) & 1), (edx >> 3) & 1);
        registers_test(table, c);
}

int test_models(void (*exec)(int cycs)) {
        const char *name;
        int t, m, f, models_run = 0;

        for (t = 0; (name = cpu_table_name(t)) != NULL; t++) {
                CPU *table = cpu_table_get(name);

                for (m = 0; table[m].cpu_type != -1; m++) {
                        if (table[m].cpu_type < CPU_386SX)
                                continue;
                        for (f = 0; table[m].fpus[f].name; f++)
                                model_test(name, &table[m], table[m].fpus[f].internal_name, exec);
                        models_run++;
                }
        }
        if (failures || !models_run) {
                printf("%d checks failed, %d models\n", failures, models_run);
                return 1;
        }
        printf("ok, %d models\n", models_run);
        return 0;
}
