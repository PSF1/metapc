/*
  Tests for the NEC V20/V30 CPU core (plugins/c/nec).

  The core runs a CPU PCem has no C core for, so it is checked against tests
  captured from a real chip: the SingleStepTests suite for the NEC V20 (see
  README.md and make-tests.py, which built data/ from it), run on the V20 and
  on the V30 (the 8-bit and the 16-bit bus). The scenarios check what single
  instructions cannot show, and the 8080 emulation mode, which the suite does
  not cover yet.

  Usage:
    test-nec DATA_DIR [--plugin DIR] [--cpu V20|V30] [--only NAME] [-v]
    test-nec scenarios [--plugin DIR] [--cpu V20|V30]
    test-nec fuzz PROGRAMS [--plugin DIR] [--cpu V20|V30]
    test-nec bench SLICES TABLE MODEL [--plugin DIR]
    test-nec cpm FILE.COM [--plugin DIR] [--cpu V20|V30]

  --plugin loads another C plugin (a directory) in place of plugins/c/nec.

  DATA_DIR holds the folder of test files (v20/); --only runs the files whose
  name starts with NAME (as "v20/0F20"), and -v prints every failing test
  rather than the first few of each file.

  cpm runs a CP/M program for the 8080 in emulation mode (BDOS functions 2
  and 9 print, a jump to 0 ends it): 8080 test programs such as the 8080
  instruction exercisers, which are not part of MetaPC.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "cpu_plugins.h"
#include "c-plugins.h"

#include "test_808x.h"
#include "cpu808x.h"
#include "singlestep.h"

extern int is8086;
extern int nmi;
extern int ins;
void makeznptable();
void makemod1table();

/* The core's own state in cpu_state.flags (see plugins/c/nec/nec.c) */
#define EM_BIT 0x8000
#define MDW_BIT 0x0020

static void put(uint32_t a, const uint8_t *p, int len) { memcpy(&ram[a], p, len); }
static void set_vector(int v, uint16_t seg, uint16_t off) {
        ram[v * 4] = off & 0xff;
        ram[v * 4 + 1] = off >> 8;
        ram[v * 4 + 2] = seg & 0xff;
        ram[v * 4 + 3] = seg >> 8;
}
static int in_emulation(void) { return (cpu_state.flags & EM_BIT) != 0; }

/* Run until CS:IP is seg:off (at most limit instructions); 1 if it got there */
static int run_to(uint16_t seg, uint16_t off, int limit) {
        while (limit-- > 0) {
                if (CS == seg && cpu_state.pc == off)
                        return 1;
                exec1(1);
        }
        return CS == seg && cpu_state.pc == off;
}

#define EMU_CS 0x3000 /* the 8080 program's segment (CS = DS) */

static int verbose_scenarios;

static void run_scenarios(void) {
        const char *scenario;
        int c;

        scenario = "MUL leaves ZF alone (the NEC test: xor al,al; mov al,40h; mul al; jz nec)";
        {
                static const uint8_t code[] = {0x30, 0xc0, 0xb0, 0x40, 0xf6, 0xe0};
                scenario_setup(code, sizeof(code));
                for (c = 0; c < 3; c++)
                        exec1(1);
                CHECK(AX == 0x1000 && (cpu_state.flags & Z_FLAG));
        }

        scenario = "AAM 0 sets AH to FFh, no interrupt; D6 is XLAT; 0F is no POP CS";
        {
                static const uint8_t code[] = {
                        0xb8, 0x05, 0x12, /* MOV AX,1205 */
                        0xd4, 0x00,       /* AAM 0 */
                        0xbb, 0x00, 0x01, /* MOV BX,100 */
                        0xb0, 0x03,       /* MOV AL,3 */
                        0xd6,             /* XLAT (DS:103) */
                        0x0f, 0x10, 0xc0, /* TEST1 AL,CL */
                };
                scenario_setup(code, sizeof(code));
                ram[(0x3000 << 4) + 0x103] = 0x5a;
                exec1(1);
                exec1(1);
                CHECK(AX == 0xff05 && CS == CODE_CS);
                exec1(1);
                exec1(1);
                exec1(1);
                CHECK((AX & 0xff) == 0x5a);
                exec1(1);
                CHECK(CS == CODE_CS && cpu_state.pc == sizeof(code) && SP == STACK_SP);
        }

        scenario = "divide error returns after the instruction";
        {
                static const uint8_t code[] = {0xf6, 0xf3, 0x90}; /* DIV BL */
                scenario_setup(code, sizeof(code));
                BX = 0;
                AX = 1234;
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 2);
                CHECK(stack_word(2) == 0xf002); /* MD = 1 and bits 12-14 set */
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
                exec1(40);
                CHECK(CX > 0 && CX < 100 && cpu_state.pc == 0);
                pic.pend = 1;
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 0 && stack_word(1) == CODE_CS);
                pic.pend = 0;
                for (c = 0; c < 200 && !(CS == CODE_CS && cpu_state.pc == 3); c++)
                        exec1(1);
                CHECK(CX == 0 && SI == 0x164 && DI == 0x64);
                for (c = 0; c < 100; c++)
                        if (ram[(0x4000 << 4) + c] != c + 1)
                                break;
                CHECK(c == 100);
        }

        scenario = "REPC ends CMPS/SCAS when the carry is clear; on MOVS it is a plain REP";
        {
                static const uint8_t code[] = {0x65, 0xae, 0x65, 0xa4, 0x90}; /* REPC SCASB; REPC MOVSB */
                scenario_setup(code, sizeof(code));
                AX = 0xff; /* FFh - 90h: no borrow, CF clear after the first element */
                CX = 10;
                exec1(1);
                CHECK(CX == 9 && cpu_state.pc == 2);
                CX = 10;
                CHECK(run_to(CODE_CS, 4, 100) && CX == 0);
        }

        scenario = "HLT waits for an interrupt; with IF clear a request still ends it, untaken";
        {
                static const uint8_t code[] = {0xf4, 0x90, 0x90};
                scenario_setup(code, sizeof(code));
                cpu_state.flags = 2 | I_FLAG;
                exec1(200);
                CHECK(CS == CODE_CS && cpu_state.pc == 1);
                pic.pend = 1;
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 1);
                pic.pend = 0;
                scenario_setup(code, sizeof(code));
                exec1(200);
                CHECK(CS == CODE_CS && cpu_state.pc == 1);
                pic.pend = 1;
                exec1(1);
                exec1(1);
                CHECK(CS == CODE_CS && cpu_state.pc == 2 && SP == STACK_SP);
        }

        scenario = "STI and MOV SS hold interrupts off for one instruction";
        {
                static const uint8_t code[] = {0xfb, 0x90, 0x90};
                static const uint8_t code2[] = {0x8e, 0xd0, 0x90, 0x90}; /* MOV SS,AX */
                scenario_setup(code, sizeof(code));
                pic.pend = 1;
                exec1(1);
                exec1(1);
                CHECK(CS == CODE_CS && cpu_state.pc == 2);
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 2);
                scenario_setup(code2, sizeof(code2));
                AX = STACK_SS;
                cpu_state.flags = 2 | I_FLAG;
                exec1(1);
                pic.pend = 1;
                exec1(1);
                CHECK(CS == CODE_CS && cpu_state.pc == 3);
        }

        scenario = "TF traps after each instruction";
        {
                static const uint8_t code[] = {0x90, 0x90};
                scenario_setup(code, sizeof(code));
                cpu_state.flags = 2 | T_FLAG;
                exec1(1);
                exec1(1);
                CHECK(CS == HANDLER_CS && stack_word(0) == 1 && (stack_word(2) & T_FLAG));
        }

        scenario = "POPF cannot clear MD (enter emulation mode) before BRKEM";
        {
                static const uint8_t code[] = {
                        0x6a, 0x02, /* PUSH 2 */
                        0x9d,       /* POPF: MD = 0 asked */
                        0x40,       /* INC AX (MOV B,B in 8080 mode) */
                        0x9c,       /* PUSHF */
                };
                scenario_setup(code, sizeof(code));
                AX = 0;
                for (c = 0; c < 5; c++)
                        exec1(1);
                CHECK(!in_emulation() && AX == 1 && stack_word(0) == 0xf002);
        }

        scenario = "BRKEM runs 8080 code, RETEM comes back";
        {
                static const uint8_t code[] = {
                        0xb8, 0x00, 0x30, /* MOV AX,3000 */
                        0x8e, 0xd8,       /* MOV DS,AX */
                        0xbd, 0x00, 0x20, /* MOV BP,2000: the 8080 stack */
                        0x0f, 0xff, 0x40, /* BRKEM 40h */
                        0x90,             /* back here */
                        0x9c,             /* PUSHF */
                };
                static const uint8_t prog[] = {
                        0x3e, 0x12,       /* 00 MVI A,12h */
                        0x06, 0x34,       /* 02 MVI B,34h */
                        0x80,             /* 04 ADD B: A = 46h */
                        0x32, 0x00, 0x01, /* 05 STA 0100h */
                        0x21, 0x00, 0x02, /* 08 LXI H,0200h */
                        0x77,             /* 0B MOV M,A */
                        0x11, 0x11, 0x22, /* 0C LXI D,2211h */
                        0xd5,             /* 0F PUSH D (BP = 1FFE) */
                        0xc1,             /* 10 POP B: BC = 2211 */
                        0x29,             /* 11 DAD H: HL = 0400 */
                        0xeb,             /* 12 XCHG: DE = 0400, HL = 2211 */
                        0xcd, 0x20, 0x00, /* 13 CALL 0020h */
                        0xf5,             /* 16 PUSH PSW */
                        0xd1,             /* 17 POP D: D = A, E = flags */
                        0xed, 0xfd,       /* 18 RETEM */
                };
                static const uint8_t sub[] = {
                        0x3c,             /* 20 INR A: 47h */
                        0xc9,             /* 21 RET */
                };
                scenario_setup(code, sizeof(code));
                set_vector(0x40, EMU_CS, 0);
                put(EMU_CS << 4, prog, sizeof(prog));
                put((EMU_CS << 4) + 0x20, sub, sizeof(sub));
                cpu_state.flags = 2 | I_FLAG;
                for (c = 0; c < 4; c++)
                        exec1(1);
                CHECK(in_emulation() && CS == EMU_CS && cpu_state.pc == 0);
                CHECK(stack_word(0) == 11 && stack_word(1) == CODE_CS && stack_word(2) == 0xf202);
                CHECK(run_to(CODE_CS, 11, 100));
                CHECK(!in_emulation() && !(cpu_state.flags & MDW_BIT));
                CHECK(ram[(EMU_CS << 4) + 0x100] == 0x46 && ram[(EMU_CS << 4) + 0x200] == 0x46);
                CHECK(CX == 0x2211 && BX == 0x2211 && (AX & 0xff) == 0x47 && DX == 0x4706); /* F: PF (47h) and bit 1 */
                if (verbose_scenarios)
                        printf("  AX=%04X BX=%04X CX=%04X DX=%04X BP=%04X\n", AX, BX, CX, DX, BP);
                CHECK(BP == 0x2000 && SP == STACK_SP);
                exec1(1);
                exec1(1);
                CHECK(stack_word(0) == 0xf202);
        }

        scenario = "CALLN runs a native routine, IRET goes back to emulation mode";
        {
                static const uint8_t code[] = {0x0f, 0xff, 0x40, 0x90}; /* BRKEM 40h */
                static const uint8_t prog[] = {
                        0xed, 0xed, 0x41, /* 00 CALLN 41h */
                        0x3c,             /* 03 INR A */
                        0xed, 0xfd,       /* 04 RETEM */
                };
                static const uint8_t native[] = {0x40, 0xcf}; /* INC AX; IRET */
                scenario_setup(code, sizeof(code));
                set_vector(0x40, EMU_CS, 0);
                set_vector(0x41, EMU_CS, 0x80);
                put(EMU_CS << 4, prog, sizeof(prog));
                put((EMU_CS << 4) + 0x80, native, sizeof(native));
                AX = 0x10;
                exec1(1); /* BRKEM */
                exec1(1); /* CALLN */
                CHECK(!in_emulation() && CS == EMU_CS && cpu_state.pc == 0x80);
                CHECK(stack_word(0) == 3 && (stack_word(2) & 0x8000) == 0);
                exec1(1); /* INC AX, native */
                exec1(1); /* IRET */
                CHECK(in_emulation() && cpu_state.pc == 3 && AX == 0x11);
                exec1(1); /* INR A */
                exec1(1); /* RETEM */
                CHECK(!in_emulation() && CS == CODE_CS && cpu_state.pc == 3 && AX == 0x12);
        }

        scenario = "an interrupt in emulation mode runs its handler in native mode";
        {
                static const uint8_t code[] = {0x0f, 0xff, 0x40, 0x90};
                static const uint8_t prog[] = {
                        0xfb,       /* 00 EI */
                        0x00,       /* 01 NOP */
                        0x00,       /* 02 NOP */
                        0xed, 0xfd, /* 03 RETEM */
                };
                static const uint8_t native[] = {0x42, 0xcf}; /* INC DX; IRET */
                scenario_setup(code, sizeof(code));
                set_vector(0x40, EMU_CS, 0);
                set_vector(8, EMU_CS, 0x80); /* IRQ 0 */
                put(EMU_CS << 4, prog, sizeof(prog));
                put((EMU_CS << 4) + 0x80, native, sizeof(native));
                DX = 0;
                exec1(1); /* BRKEM */
                exec1(1); /* EI */
                pic.pend = 1;
                exec1(1); /* NOP (EI holds the interrupt off) */
                exec1(1); /* the interrupt */
                pic.pend = 0;
                CHECK(!in_emulation() && cpu_state.pc == 0x80 && stack_word(0) == 2);
                exec1(1); /* INC DX */
                exec1(1); /* IRET */
                CHECK(in_emulation() && cpu_state.pc == 2 && DX == 1);
                CHECK(run_to(CODE_CS, 3, 10) && !in_emulation());
        }

        scenario = "8080 conditions, RST, XTHL, SPHL, PCHL, rotates and DAA";
        {
                static const uint8_t code[] = {0x0f, 0xff, 0x40, 0x90};
                static const uint8_t prog[] = {
                        0x31, 0x00, 0x30, /* 00 LXI SP,3000h */
                        0xaf,             /* 03 XRA A: Z, P, A = 0 */
                        0xca, 0x0a, 0x00, /* 04 JZ 000A */
                        0x76,             /* 07 HLT (not reached) */
                        0x00, 0x00,
                        0xc2, 0x40, 0x00, /* 0A JNZ 0040 (not taken) */
                        0x3e, 0x99,       /* 0D MVI A,99h */
                        0xc6, 0x01,       /* 0F ADI 1: 9Ah */
                        0x27,             /* 11 DAA: 00, CY */
                        0xda, 0x18, 0x00, /* 12 JC 0018 */
                        0x76, 0x00, 0x00, /* 15 */
                        0x3e, 0x81,       /* 18 MVI A,81h */
                        0x07,             /* 1A RLC: 03, CY */
                        0x1f,             /* 1B RAR: 81, CY */
                        0x17,             /* 1C RAL: 03, CY */
                        0x0f,             /* 1D RRC: 81, CY */
                        0x47,             /* 1E MOV B,A */
                        0xef,             /* 1F RST 5 (0028) */
                        0x21, 0x34, 0x12, /* 20 LXI H,1234h */
                        0xe3,             /* 23 XTHL */
                        0xed, 0xfd,       /* 24 RETEM */
                        0x00, 0x00,
                        0x0e, 0x55,       /* 28 MVI C,55h */
                        0xc9,             /* 2A RET */
                };
                scenario_setup(code, sizeof(code));
                set_vector(0x40, EMU_CS, 0);
                put(EMU_CS << 4, prog, sizeof(prog));
                ram[(EMU_CS << 4) + 0x3000] = 0x78; /* (SP) for XTHL */
                ram[(EMU_CS << 4) + 0x3001] = 0x56;
                exec1(1);
                CHECK(run_to(CODE_CS, 3, 100) && !in_emulation());
                CHECK(CX == 0x8155 && BX == 0x5678 && (AX & 0xff) == 0x81);
                if (verbose_scenarios)
                        printf("  AX=%04X BX=%04X CX=%04X DX=%04X BP=%04X\n", AX, BX, CX, DX, BP);
                CHECK(ram[(EMU_CS << 4) + 0x3000] == 0x34 && ram[(EMU_CS << 4) + 0x3001] == 0x12);
                CHECK(BP == 0x3000);
        }

        scenario = "the V20 is slower than the V30 on word moves";
        {
                /* MOV [BX],AX x 1000 then a jump back: bus-bound on the V20 */
                static uint8_t code[2003];
                double per[2];
                int k, start_ins;
                CPU *saved = cpu_s;
                for (c = 0; c < 1000; c++) {
                        code[c * 2] = 0x89;
                        code[c * 2 + 1] = 0x07;
                }
                code[2000] = 0xe9; /* JMP 0 */
                code[2001] = (uint8_t)(-2003);
                code[2002] = (uint8_t)((-2003) >> 8);
                for (k = 0; k < 2; k++) {
                        cpu_s = find_model(k ? "8088" : "8086", k ? "V20/8" : "V30/8");
                        is8086 = !k;
                        scenario_setup(code, sizeof(code));
                        start_ins = ins;
                        exec1(100000);
                        per[k] = 100000.0 / (ins - start_ins);
                }
                cpu_s = saved;
                is8086 = cpu_s->cpu_type == CPU_8086;
                printf("MOV [BX],AX: %.1f clocks on the V30, %.1f on the V20 (bus-bound: 16)\n", per[0], per[1]);
                CHECK(per[0] < per[1]);
                CHECK(per[1] >= 15 && per[1] < 18);
        }
}

/* ---- A CP/M program for the 8080, in emulation mode ---- */

#define CPM_SEG 0x4000 /* away from the native stack (STACK_SS) */
#define BDOS_8080 0xfe00   /* the BDOS entry of the 8080 program */
#define BDOS_NATIVE 0xff00 /* the native routine its CALLN goes to, in CPM_SEG */

static int run_cpm(const char *path) {
        FILE *f = fopen(path, "rb");
        long len;
        uint32_t base = CPM_SEG << 4;
        long long steps = 0;
        static const uint8_t code[] = {0x0f, 0xff, 0x40, 0xf4}; /* BRKEM 40h; HLT */

        if (!f) {
                fprintf(stderr, "cannot open %s\n", path);
                return 2;
        }
        scenario_setup(code, sizeof(code));
        memset(&ram[base], 0, 0x10000);
        len = (long)fread(&ram[base + 0x100], 1, BDOS_8080 - 0x100, f);
        fclose(f);
        ram[base + 0] = 0x76;                 /* 0000: HLT (warm boot: the end) */
        ram[base + 5] = 0xc3;                 /* 0005: JMP BDOS (and 0006: the top of the TPA) */
        ram[base + 6] = BDOS_8080 & 0xff;
        ram[base + 7] = BDOS_8080 >> 8;
        ram[base + BDOS_8080] = 0xed;         /* CALLN 41h */
        ram[base + BDOS_8080 + 1] = 0xed;
        ram[base + BDOS_8080 + 2] = 0x41;
        ram[base + BDOS_8080 + 3] = 0xc9;     /* RET */
        ram[base + BDOS_NATIVE] = 0xf4;       /* native: HLT (the harness prints), */
        ram[base + BDOS_NATIVE + 1] = 0xcf;   /*         IRET */
        set_vector(0x40, CPM_SEG, 0x100);
        set_vector(0x41, CPM_SEG, BDOS_NATIVE);
        loadseg(CPM_SEG, &cpu_state.seg_ds);
        BP = BDOS_8080;
        printf("%s: %ld bytes\n", path, len);
        exec1(1); /* BRKEM */
        /* Run in slices; both the BDOS routine and the end (a jump to 0000)
           stop the CPU on a HLT. */
        /* NEC_TRACE=N: print the 8080 state before each of the first N 8080
           instructions (the BDOS glue left out), one instruction at a time,
           to compare with another 8080 emulator */
        const char *tr = getenv("NEC_TRACE");
        long long trace = tr ? atoll(tr) : 0;
        for (;;) {
                int start = ins;
                if (trace) {
                        uint16_t pc = cpu_state.pc;
                        if (in_emulation() && pc != 5 && pc < BDOS_8080) {
                                printf("PC=%04X A=%02X F=%02X B=%02X C=%02X D=%02X E=%02X H=%02X L=%02X SP=%04X\n",
                                       pc, AX & 0xff, cpu_state.flags & 0xd7, CX >> 8, CX & 0xff, DX >> 8, DX & 0xff,
                                       BX >> 8, BX & 0xff, BP);
                                if (--trace == 0)
                                        return 0;
                        }
                        exec1(1);
                } else
                        exec1(10000);
                steps += ins - start;
                if (!x808x.inhlt)
                        continue;
                if (CS == CPM_SEG && cpu_state.pc == BDOS_NATIVE + 1 && !in_emulation()) {
                        int fn = CX & 0xff;
                        if (fn == 2)
                                putchar(DX & 0xff);
                        else if (fn == 9) {
                                uint16_t a = DX;
                                while (ram[base + a] != '$')
                                        putchar(ram[base + a++]);
                        }
                        fflush(stdout);
                        x808x.inhlt = 0;
                } else if (CS == CPM_SEG && cpu_state.pc == 1 && in_emulation()) {
                        break;
                } else {
                        printf("\nstopped at %04X:%04X\n", CS, cpu_state.pc);
                        return 1;
                }
        }
        printf("\n%s: ended after %lld instructions\n", path, steps);
        return 0;
}

int main(int argc, char **argv) {
        const char *plugin = TEST_C_PLUGIN_DIR "/nec", *only = NULL, *cpu_name = NULL, *data = NULL, *cpm = NULL;
        CPU *cpus[2];
        int c, ncpus = 0, scenarios = 0, fuzz = 0, bench = 0;
        const char *bench_table = NULL, *bench_model = NULL;

        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "scenarios"))
                        scenarios = 1;
                else if (!strcmp(argv[c], "fuzz") && c + 1 < argc)
                        fuzz = atoi(argv[++c]);
                else if (!strcmp(argv[c], "cpm") && c + 1 < argc)
                        cpm = argv[++c];
                else if (!strcmp(argv[c], "bench") && c + 3 < argc) {
                        bench = atoi(argv[++c]);
                        bench_table = argv[++c];
                        bench_model = argv[++c];
                } else if (!strcmp(argv[c], "--plugin") && c + 1 < argc)
                        plugin = argv[++c];
                else if (!strcmp(argv[c], "--only") && c + 1 < argc)
                        only = argv[++c];
                else if (!strcmp(argv[c], "--cpu") && c + 1 < argc)
                        cpu_name = argv[++c];
                else if (!strcmp(argv[c], "-v"))
                        ss_verbose = verbose_scenarios = 1;
                else
                        data = argv[c];
        }
        if (!data && !scenarios && !fuzz && !bench && !cpm) {
                fprintf(stderr, "usage: test-nec DATA_DIR [--plugin DIR] [--cpu V20|V30] [--only NAME] [-v]\n"
                                "       test-nec scenarios [--plugin DIR] [--cpu V20|V30]\n"
                                "       test-nec fuzz PROGRAMS [--plugin DIR] [--cpu V20|V30]\n"
                                "       test-nec bench SLICES TABLE MODEL [--plugin DIR]\n"
                                "       test-nec cpm FILE.COM [--plugin DIR] [--cpu V20|V30]\n");
                return 2;
        }

        /* Tables MetaPC builds when it resets the CPU (the 808x plugin, which
           bench can run, uses them). */
        makeznptable();
        makemod1table();

        test_env.verbose = 1; /* show why loading fails, if it does */
        c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
        c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
        if (c_plugins_load_dir(plugin)) {
                fprintf(stderr, "cannot load the %s C plugin from %s\n", "V20/V30", plugin);
                return 2;
        }
        /* compile it now, so that its messages show */
        cpu_s = find_model(bench ? bench_table : "8088", bench ? bench_model : "V20/8");
        if (!cpu_s || !c_cpu_ready()) {
                fprintf(stderr, "the C plugin in %s does not compile or does not run the CPU\n", plugin);
                return 2;
        }
        test_env.verbose = 0;
        test_env.io_ff = 1;          /* the tests' port reads return FFh */
        ss_flags_ignore = MDW_BIT;   /* not a flag: MD write-enabled */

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

        if (!cpu_name || !strcmp(cpu_name, "V30"))
                cpus[ncpus++] = find_model("8086", "V30/8");
        if (!cpu_name || !strcmp(cpu_name, "V20"))
                cpus[ncpus++] = find_model("8088", "V20/8");
        for (c = 0; c < ncpus; c++) {
                if (!cpus[c]) {
                        fprintf(stderr, "the plugin did not add the V20/8 and V30/8 models\n");
                        return 2;
                }
        }

        test_mem_init();
        memset(ram, 0x90, RAM_ALLOC);

        if (cpm) {
                cpu_s = cpus[ncpus - 1];
                is8086 = cpu_s->cpu_type == CPU_8086;
                return run_cpm(cpm);
        }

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
                ss_run_dir(data, "v20", only);
        }
        printf("%llu of %llu tests passed\n", (unsigned long long)(ss_total_tests - ss_total_failed),
               (unsigned long long)ss_total_tests);
        return (ss_total_failed || !ss_total_tests) ? 1 : 0;
}
