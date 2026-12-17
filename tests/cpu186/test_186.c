/*
  Tests for the 80186/80188 CPU core (plugins/cpu/186) on tests taken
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
    test-186 DATA_DIR [--plugin DIR] [--cpu 80186|80188] [--only NAME] [-v]
    test-186 scenarios [--plugin DIR] [--cpu 80186|80188]
    test-186 fuzz PROGRAMS [--plugin DIR] [--cpu 80186|80188]
    test-186 bench SLICES TABLE MODEL [--plugin DIR]

  --plugin loads another C plugin (a directory) in place of plugins/cpu/186.

  DATA_DIR holds the folders of test files (8086/, v20/). Every file runs on
  the 80186 and on the 80188 (the 16-bit and the 8-bit bus) unless --cpu
  picks one; --only runs the files whose name starts with NAME (as "8086/F6"),
  and -v prints every failing test rather than the first few of each file.

  bench runs a fixed program on MODEL of CPU table TABLE for SLICES slices
  of 1/100 s of its clock and prints the speed, to compare cores: as
  "bench 300 8088 8088/16 --plugin plugins/cpu/808x" and "bench 300 8088
  80188/16".
  BENCH_IO=1 runs a loop on IN AL,DX instead, BENCH_IRQ=1 adds timer
  interrupts.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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

/* ---- Scenarios: what one instruction at a time cannot show ---- */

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

int main(int argc, char **argv) {
        const char *plugin = TEST_C_PLUGIN_DIR "/186", *only = NULL, *cpu_name = NULL, *data = NULL;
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
                        ss_verbose = 1;
                else
                        data = argv[c];
        }
        if (!data && !scenarios && !fuzz && !bench) {
                fprintf(stderr, "usage: test-186 DATA_DIR [--plugin DIR] [--cpu 80186|80188] [--only NAME] [-v]\n"
                                "       test-186 scenarios [--plugin DIR] [--cpu 80186|80188]\n"
                                "       test-186 fuzz PROGRAMS [--plugin DIR] [--cpu 80186|80188]\n"
                                "       test-186 bench SLICES TABLE MODEL [--plugin DIR]\n");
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
                fprintf(stderr, "cannot load the %s C plugin from %s\n", "80186", plugin);
                return 2;
        }
        /* compile it now, so that its messages show */
        cpu_s = find_model(bench ? bench_table : "8086", bench ? bench_model : "80186/8");
        if (!cpu_s || !c_cpu_ready()) {
                fprintf(stderr, "the C plugin in %s does not compile or does not run the CPU\n", plugin);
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
                ss_run_dir(data, "8086", only);
                ss_run_dir(data, "v20", only);
        }
        printf("%llu of %llu tests passed\n", (unsigned long long)(ss_total_tests - ss_total_failed),
               (unsigned long long)ss_total_tests);
        return (ss_total_failed || !ss_total_tests) ? 1 : 0;
}
