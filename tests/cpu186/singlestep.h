/*
  Running SingleStepTests files (the MOO format, https://github.com/dbalsom/moo)
  on an 808x-class CPU core: the 80186/80188 tests (test_186.c), the NEC V20/V30
  tests (cpunec/test_nec.c) and the 8088/8086 tests (cpu808x/test_88.c).

  Each test gives the registers and the memory before one instruction and
  what changed after it. The core runs the instruction (a REP string
  instruction may take more than one call to the core: it stops at the end of
  each slice and starts again), and everything the test lists is compared:
  every register, the flags (less the ones the instruction leaves undefined)
  and every memory byte.
*/
#ifndef SINGLESTEP_H
#define SINGLESTEP_H

#include <stdint.h>
#include <stdio.h>

#include "cpu.h"

/* The core that runs the tests: the C plugin that has the CPU, unless a test
   sets another. */
extern void (*ss_exec)(int cycs);
/* Print every failing test, not only the first few of each file. */
extern int ss_verbose;
/* Bits of cpu_state.flags that are no flag (a core's own state) and are left
   out of the comparison. */
extern uint16_t ss_flags_ignore;
extern uint64_t ss_total_tests, ss_total_failed;

/* Run the test files DATA/SUB/NAME.MOO.gz (those whose label "SUB/NAME"
   starts with only, if given) on the current CPU model (cpu_s). */
void ss_run_dir(const char *data, const char *sub, const char *only);

/* ---- Scenarios: short programs, for what single tests cannot show ---- */

/* CHECK(cond) counts a failure of the scenario named by the variable
   "scenario" in the caller. */
extern int scenario_failures;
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
void exec1(int cycs);
/* A machine with the code at CODE_CS:0, every interrupt vector pointing at
   an IRET at HANDLER_CS:0, and no interrupt pending. */
void scenario_setup(const uint8_t *code, int len);
/* The word n words above SS:SP */
uint16_t stack_word(int n);

/* Random code for a long time, with timer interrupts and NMIs: the core must
   never fail. */
void run_fuzz(int seeds);
/* One fixed program, in slices of 1/100 s of the model's clock: the speed. */
void run_bench(int slices);
/* The model called name in CPU table "table", or NULL */
CPU *find_model(const char *table, const char *name);

#endif
