/*
  The Lua core against the C interpreter, on random programs (test_gen.c).

  The program runs twice from the same state. First on the Lua core, which
  calls a hook after every block it runs (lua_x86_test_hook): the test notes
  the number of instructions run so far and a hash of the architectural
  state (registers, EIP, flags, segments). Then on the C interpreter, one
  instruction at a time exactly as exec386() runs them, comparing the state
  whenever it reaches one of the noted instruction counts. At the end the
  whole RAM is compared.

  Only the architecture is compared, not cycle counts: the Lua core may
  count time differently, and the programs never look at the time.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_ops.h"
#include "mem.h"
#include "386_common.h"
#include "x86_flags.h"

#include "test_386.h"
#include "lua-cpu.h"
#include "lua-x86.h"

void softresetx86();
void cpu_set_edx();

#define MAX_CHECKPOINTS 400000

typedef struct state_t {
        uint32_t regs[8];
        uint32_t pc;
        uint16_t flags, eflags;
        uint16_t seg[6];
        uint32_t base[6];
        uint32_t control0;
} state_t;

typedef struct checkpoint_t {
        int ins;
        state_t state;
} checkpoint_t;

static checkpoint_t *checkpoints;
static int checkpoint_count;
static int lua_ins;

static void get_state(state_t *s) {
        x86seg *segs[6] = {&cpu_state.seg_es, &cpu_state.seg_cs, &cpu_state.seg_ss,
                           &cpu_state.seg_ds, &cpu_state.seg_fs, &cpu_state.seg_gs};
        int c;

        flags_rebuild();
        memset(s, 0, sizeof(*s));
        for (c = 0; c < 8; c++)
                s->regs[c] = cpu_state.regs[c].l;
        s->pc = cpu_state.pc;
        s->flags = cpu_state.flags;
        s->eflags = cpu_state.eflags;
        for (c = 0; c < 6; c++) {
                s->seg[c] = segs[c]->seg;
                s->base[c] = segs[c]->base;
        }
        s->control0 = cr0;
}

static void print_state(const char *who, const state_t *s) {
        printf("  %-4s EIP=%08x EAX=%08x ECX=%08x EDX=%08x EBX=%08x ESP=%08x EBP=%08x ESI=%08x EDI=%08x\n"
               "       FLAGS=%04x EFLAGS=%04x CS=%04x DS=%04x ES=%04x SS=%04x FS=%04x GS=%04x CR0=%08x\n",
               who, s->pc, s->regs[0], s->regs[1], s->regs[2], s->regs[3], s->regs[4], s->regs[5], s->regs[6],
               s->regs[7], s->flags, s->eflags, s->seg[1], s->seg[3], s->seg[0], s->seg[2], s->seg[4], s->seg[5], s->control0);
}

static void lua_hook(int ins) {
        lua_ins += ins;
        if (checkpoint_count < MAX_CHECKPOINTS) {
                checkpoints[checkpoint_count].ins = lua_ins;
                get_state(&checkpoints[checkpoint_count].state);
                checkpoint_count++;
        }
}

/* One instruction of the C interpreter, as exec386() runs it (there are no
   interrupts, NMIs or SMIs in these programs). */
static void oracle_step(void) {
        int tempi;

        x86_was_reset = 0; /* exec386() clears it before every run of instructions */

        cpu_state.oldpc = cpu_state.pc;
        cpu_state.op32 = use32;
        cpu_state.ea_seg = &cpu_state.seg_ds;
        cpu_state.ssegs = 0;
        fetchdat = fastreadl(cs + cpu_state.pc);
        if (!cpu_state.abrt) {
                uint8_t opcode = fetchdat & 0xff;
                fetchdat >>= 8;
                trap = cpu_state.flags & T_FLAG;
                cpu_state.pc++;
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
        }
        if (cpu_state.abrt) {
                flags_rebuild();
                tempi = cpu_state.abrt & ABRT_MASK;
                cpu_state.abrt = 0;
                x86_doabrt(tempi);
                if (cpu_state.abrt) {
                        cpu_state.abrt = 0;
                        cpu_state.pc = cpu_state.oldpc;
                        pmodeint(8, 0);
                        if (cpu_state.abrt) {
                                cpu_state.abrt = 0;
                                softresetx86();
                                cpu_set_edx();
                        }
                }
        }
        if (trap) {
                flags_rebuild();
                if (msw & 1)
                        pmodeint(1, 0);
        }
}

static uint8_t *lua_ram;

/* Run the program on the Lua core until it has run at least budget
   instructions. Returns 0, or -1 if the core failed. */
static int run_lua(uint32_t seed, int budget) {
        int slice = cpu_s->rspeed / 100000; /* small slices: stop close to the budget */

        test_boot(TEST_PROGRAM_ENTRY);
        test_gen_program(ram, seed, 200);
        checkpoint_count = 0;
        lua_ins = 0;
        lua_x86_test_hook = lua_hook;
        while (lua_ins < budget && checkpoint_count < MAX_CHECKPOINTS) {
                if (!lua_cpu_ready() || lua_cpu_exec(slice)) {
                        lua_x86_test_hook = NULL;
                        return -1;
                }
        }
        lua_x86_test_hook = NULL;
        memcpy(lua_ram, ram, mem_size * 1024);
        return 0;
}

/* Run the program on the C interpreter up to the Lua core's last
   checkpoint, comparing at each one. Returns the index of the first
   checkpoint that differs, or -1 if all match. */
static int run_oracle(uint32_t seed, state_t *got) {
        int ins = 0, cp;

        test_boot(TEST_PROGRAM_ENTRY);
        test_gen_program(ram, seed, 200);
        for (cp = 0; cp < checkpoint_count; cp++) {
                while (ins < checkpoints[cp].ins) {
                        oracle_step();
                        ins++;
                }
                get_state(got);
                if (memcmp(got, &checkpoints[cp].state, sizeof(state_t)))
                        return cp;
        }
        return -1;
}

static int check_seed(uint32_t seed, int budget, int verbose) {
        state_t got;
        int cp, c;

        if (run_lua(seed, budget)) {
                printf("seed %u: the Lua core raised an error\n", seed);
                return 1;
        }
        cp = run_oracle(seed, &got);
        if (cp >= 0) {
                printf("seed %u: differs after instruction %d (block %d of %d)\n", seed, checkpoints[cp].ins, cp,
                       checkpoint_count);
                if (cp > 0)
                        print_state("was", &checkpoints[cp - 1].state);
                print_state("lua", &checkpoints[cp].state);
                print_state("c", &got);
                return 1;
        }
        for (c = 0; c < mem_size * 1024; c++) {
                if (ram[c] != lua_ram[c]) {
                        printf("seed %u: RAM differs at %06x (lua %02x, c %02x) after %d instructions\n", seed, c,
                               lua_ram[c], ram[c], checkpoints[checkpoint_count - 1].ins);
                        return 1;
                }
        }
        if (verbose)
                printf("seed %u: %d instructions in %d blocks match\n", seed, checkpoints[checkpoint_count - 1].ins,
                       checkpoint_count);
        return 0;
}

int test_diff(int first, int count, int budget) {
        int c, failed = 0;

        checkpoints = malloc(MAX_CHECKPOINTS * sizeof(checkpoint_t));
        lua_ram = malloc(mem_size * 1024);
        for (c = first; c < first + count; c++)
                failed += check_seed(c, budget, test_verbose);
        printf("%d of %d programs match\n", count - failed, count);
        return failed ? 1 : 0;
}

/* Print the instructions of one program as the C interpreter runs them,
   with the state after each, and the Lua core's checkpoints. */
int test_trace(int seed, int budget) {
        state_t s;
        int ins = 0, cp = 0;

        checkpoints = malloc(MAX_CHECKPOINTS * sizeof(checkpoint_t));
        lua_ram = malloc(mem_size * 1024);
        if (run_lua(seed, budget)) {
                printf("the Lua core raised an error\n");
                return 1;
        }
        test_boot(TEST_PROGRAM_ENTRY);
        test_gen_program(ram, seed, 200);
        while (cp < checkpoint_count) {
                uint32_t pc = cs + cpu_state.pc;
                printf("%6d %08x: %02x %02x %02x %02x %02x %02x\n", ins, pc, ram[pc], ram[pc + 1], ram[pc + 2],
                       ram[pc + 3], ram[pc + 4], ram[pc + 5]);
                oracle_step();
                ins++;
                get_state(&s);
                print_state("c", &s);
                if (ins == checkpoints[cp].ins) {
                        print_state("lua", &checkpoints[cp].state);
                        if (memcmp(&s, &checkpoints[cp].state, sizeof(state_t))) {
                                printf("differs here\n");
                                return 1;
                        }
                        cp++;
                }
        }
        return 0;
}
