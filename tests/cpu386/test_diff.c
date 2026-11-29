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

  Interrupts: now and then, after a block, the test raises an interrupt
  request with a random vector, and the Lua core takes it as it would one
  from the PIC, when and where it decides to. The oracle then checks that
  the core took it at an instruction boundary where it could (IF set, not
  in the shadow of STI, not part way through a REP string instruction,
  which the test never lets it interrupt as the passes differ between the
  cores) and at the first such boundary that ended a block, and delivers it
  there the same way. So the programs, the handlers they go to and the
  checks all stay deterministic.

  DMA: now and then, after a block, the test also writes a random byte at
  most 256 bytes past EIP through the physical memory path that DMA takes
  (mem_writeb_phys()), on both cores at the same point, so translated code
  the write makes stale shows up as a difference.
*/
#define NO_DMA 0xffffffffu
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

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
extern int cpu_use_dynarec;

#define MAX_CHECKPOINTS 400000

typedef struct state_t {
        uint32_t regs[8];
        uint32_t pc;
        uint16_t flags, eflags;
        uint16_t seg[6];
        uint32_t base[6];
        uint32_t control0;
        uint32_t stack_hash; /* of the 4 KB below the stack top, where most writes outside the data go */
        uint32_t fpu_hash;   /* of the FPU and MMX state: TOP, status, control, tags, registers */
        uint32_t low_hash;   /* debugging (TEST_LOWHASH): of the first 64 KB of RAM */
} state_t;

typedef struct checkpoint_t {
        int ins;
        int irq_taken;  /* the vector the Lua core took after the block, or -1 */
        int irq_raised; /* the vector the test raised after the block, or -1 */
        uint32_t dma_addr; /* a byte the test wrote after the block, as DMA would, or NO_DMA */
        uint8_t dma_val;
        state_t state;
} checkpoint_t;

static checkpoint_t *checkpoints;
static int checkpoint_count;
static int lua_ins;
static int lua_last_recorded; /* the last block the Lua core ran left a checkpoint */
static int lua_irq_in_rep;    /* an interrupt came part way through a REP (see lua_hook()) */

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
        {
                uint32_t h = 2166136261u;
                for (c = 0x9e000 - 0x1000; c < 0x9e000; c++)
                        h = (h ^ ram[c]) * 16777619u;
                s->stack_hash = h;
                if (getenv("TEST_LOWHASH")) {
                        h = 2166136261u;
                        for (c = 0; c < 0x10000; c++)
                                h = (h ^ ram[c]) * 16777619u;
                        s->low_hash = h;
                }
                h = 2166136261u;
#define HASH_BYTES(p, n) for (c = 0; c < (int)(n); c++) h = (h ^ ((const uint8_t *)(p))[c]) * 16777619u
                HASH_BYTES(&cpu_state.TOP, sizeof(cpu_state.TOP));
                HASH_BYTES(&cpu_state.npxs, sizeof(cpu_state.npxs));
                HASH_BYTES(&cpu_state.npxc, sizeof(cpu_state.npxc));
                HASH_BYTES(cpu_state.tag, sizeof(cpu_state.tag));
                HASH_BYTES(cpu_state.ST, sizeof(cpu_state.ST));
                HASH_BYTES(cpu_state.MM, sizeof(cpu_state.MM));
#undef HASH_BYTES
                s->fpu_hash = h;
        }
}

static void print_state(const char *who, const state_t *s) {
        printf("  %-4s EIP=%08x EAX=%08x ECX=%08x EDX=%08x EBX=%08x ESP=%08x EBP=%08x ESI=%08x EDI=%08x\n"
               "       FLAGS=%04x EFLAGS=%04x CS=%04x DS=%04x ES=%04x SS=%04x FS=%04x GS=%04x CR0=%08x\n",
               who, s->pc, s->regs[0], s->regs[1], s->regs[2], s->regs[3], s->regs[4], s->regs[5], s->regs[6],
               s->regs[7], s->flags, s->eflags, s->seg[1], s->seg[3], s->seg[0], s->seg[2], s->seg[4], s->seg[5], s->control0);
        printf("       fpu hash %08x (now TOP=%d SW=%04x), stack hash %08x, [ESP] = %02x %02x %02x %02x %02x %02x %02x %02x\n",
               s->fpu_hash, cpu_state.TOP & 7, cpu_state.npxs, s->stack_hash,
               ram[s->regs[4] & 0xffffff], ram[(s->regs[4] + 1) & 0xffffff], ram[(s->regs[4] + 2) & 0xffffff],
               ram[(s->regs[4] + 3) & 0xffffff], ram[(s->regs[4] + 4) & 0xffffff], ram[(s->regs[4] + 5) & 0xffffff],
               ram[(s->regs[4] + 6) & 0xffffff], ram[(s->regs[4] + 7) & 0xffffff]);
}

/* A REP string instruction that has run part of its iterations: the C core
   leaves EIP on it to run the rest later, in chunks that depend on cycle
   counts (TLB fills, misaligned accesses), which the two cores need not
   agree on. Such a pass is not an instruction boundary: it is not counted
   and the state is not compared until the instruction finishes. Both sides
   tell it from what they ran: the Lua core says so through the hook, and
   the oracle looks at the instruction's bytes before it runs it (a REP may
   write over its own code). */
static int rep_string_at(uint32_t a) {
        int c, rep = 0;

        for (c = 0; c < 15; c++) {
                uint8_t b = ram[(a + c) & 0xffffff];
                if (b == 0xf2 || b == 0xf3)
                        rep = 1;
                else if (b == 0x66 || b == 0x67 || b == 0xf0 || b == 0x26 || b == 0x2e || b == 0x36 || b == 0x3e ||
                         b == 0x64 || b == 0x65)
                        continue;
                else
                        return rep && ((b >= 0xa4 && b <= 0xa7) || (b >= 0xaa && b <= 0xaf));
        }
        return 0;
}

static uint32_t irq_rng;

static uint32_t irq_next(void) {
        irq_rng ^= irq_rng << 13;
        irq_rng ^= irq_rng >> 17;
        irq_rng ^= irq_rng << 5;
        return irq_rng;
}

/* No interrupt part way through a REP string instruction (see above) */
static int irq_refuse(void) { return rep_string_at(cs + cpu_state.pc); }

/* Debugging: TEST_DUMP_CP=n writes the 4 KB under the stack top as each core
   has it at checkpoint n to stack.lua.bin and stack.c.bin */
static void dump_stack(int cp, const char *who) {
        const char *want = getenv("TEST_DUMP_CP");
        char name[32];
        FILE *f;

        if (!want || atoi(want) != cp)
                return;
        snprintf(name, sizeof(name), "stack.%s.bin", who);
        f = fopen(name, "wb");
        if (f) {
                fwrite(&ram[0x9e000 - 0x1000], 1, 0x1000, f);
                fclose(f);
        }
}

static double time_hook;
static double now_seconds(void);
static void lua_hook_body(int ins, int partial);
static void lua_hook(int ins, int partial) {
        double t0 = now_seconds();
        lua_hook_body(ins, partial);
        time_hook += now_seconds() - t0;
}
static void lua_hook_body(int ins, int partial) {
        lua_ins += ins;
        if (lua_irq_in_rep)
                return;
        if (partial) {
                /* the block ended with a partial REP pass, which is not counted
                   (and is not interrupted: irq_refuse()) */
                lua_last_recorded = 0;
                if (test_irq_taken >= 0) {
                        /* ... unless the REP wrote over its own bytes, so they no
                           longer read as one: the oracle cannot follow an
                           interrupted pass, so the comparison ends here */
                        lua_irq_in_rep = 1;
                }
                return;
        }
        if (checkpoint_count < MAX_CHECKPOINTS) {
                checkpoint_t *c = &checkpoints[checkpoint_count];
                c->ins = lua_ins;
                get_state(&c->state);
                c->irq_taken = test_irq_taken;
                test_irq_taken = -1;
                c->irq_raised = -1;
                if (test_irq_vector < 0 && irq_next() % 12 == 0) {
                        c->irq_raised = irq_next() % 0xff; /* 0xff from picinterrupt() means none */
                        test_irq_vector = c->irq_raised;
                        pic_intpending = 1;
                }
                c->dma_addr = NO_DMA;
                if (irq_next() % 40 == 0) {
                        c->dma_addr = (cs + cpu_state.pc + irq_next() % 256) & 0xffffff;
                        c->dma_val = irq_next();
                        mem_writeb_phys(c->dma_addr, c->dma_val);
                }
                dump_stack(checkpoint_count, "lua");
                checkpoint_count++;
                lua_last_recorded = 1;
        }
}

/* One instruction of the C interpreter, as exec386() runs it (there are no
   interrupts, NMIs or SMIs in these programs). Returns 0 for a partial pass
   of a REP instruction (see rep_string_at()), 1 otherwise. */
/* Set when the program does something whose outcome the C core itself
   leaves undefined (see where it is set): the comparison ends there, as a
   match up to that point. */
static const char *oracle_stop;

static int oracle_step(void) {
        int tempi, rep = 0, partial = 0;

        x86_was_reset = 0; /* exec386() clears it before every run of instructions */

        cpu_state.oldpc = cpu_state.pc;
        cpu_state.op32 = use32;
        cpu_state.ea_seg = &cpu_state.seg_ds;
        cpu_state.ssegs = 0;
        fetchdat = fastreadl(cs + cpu_state.pc);
        if (!cpu_state.abrt) {
                uint8_t opcode = fetchdat & 0xff;
                uint32_t at = cs + cpu_state.pc;
                uint8_t before[15];
                int c;

                rep = rep_string_at(at);
                for (c = 0; rep && c < 15; c++)
                        before[c] = ram[(at + c) & 0xffffff];
                fetchdat >>= 8;
                trap = cpu_state.flags & T_FLAG;
                cpu_state.pc++;
                x86_opcodes[(opcode | cpu_state.op32) & 0x3ff](fetchdat);
                partial = rep && !cpu_state.abrt && cpu_state.pc == cpu_state.oldpc;
                for (c = 0; rep && c < 15; c++) {
                        if (ram[(at + c) & 0xffffff] != before[c]) {
                                oracle_stop = "a REP string instruction wrote over its own bytes: what runs next depends "
                                              "on where its passes end, which the C dynarec and interpreter do not agree on";
                                break;
                        }
                }
        }
        /* the STI shadow: set to 2 by STI, the boundary after the next
           instruction is the first that can take an interrupt (an exception
           ends the block, and the shadow with it) */
        if (cpu_end_block_after_ins)
                cpu_end_block_after_ins--;
        if (cpu_state.abrt)
                cpu_end_block_after_ins = 0;
        if (trap && !cpu_state.abrt) {
                /* as exec_interpreter() in 386_dynarec.c, the path the K6 runs:
                   the trap first, then (in exec386_dynarec()) any exception,
                   including one the trap itself raised */
                trap = 0;
                cpu_state.oldpc = cpu_state.pc;
                x86_int(1);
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
        return !partial;
}

static uint8_t *lua_ram;
static int lua_ram_valid; /* lua_ram holds the state at the last checkpoint */

static int irq_pending; /* oracle: the vector raised and not taken yet, or -1 */

/* Oracle, at checkpoint cp: the interrupt the Lua core took there, if it
   could take it there and had to; then the one the test raised after it.
   Returns NULL, or what went wrong. */
static const char *oracle_irq(int cp) {
        const checkpoint_t *c = &checkpoints[cp];
        int can = irq_pending >= 0 && (cpu_state.flags & I_FLAG) && !cpu_end_block_after_ins &&
                  !rep_string_at(cs + cpu_state.pc);

        if (c->irq_taken >= 0) {
                if (!can || c->irq_taken != irq_pending)
                        return "the Lua core took an interrupt where it could not";
                cpu_state.oldpc = cpu_state.pc;
                pic_intpending = 0;
                x86_int(c->irq_taken);
                irq_pending = -1;
        } else if (can)
                return "the Lua core did not take an interrupt it could take";
        if (c->irq_raised >= 0) {
                /* pending as for the Lua core (HLT goes on when one is) */
                irq_pending = c->irq_raised;
                pic_intpending = 1;
        }
        return NULL;
}

/* RDTSC reads the time, which the cores may count differently. Random bytes
   (DMA writes, code overwritten by a program) can make one, so in the tests
   it returns a value from how many have run, the same on both cores. */
static int rdtsc_count;
static OpFn test_ops_0f[1024];

static int opRDTSC_test(uint32_t fetchdat) {
        EAX = 0x10000 * rdtsc_count + 0x1234;
        EDX = rdtsc_count;
        rdtsc_count++;
        return 0;
}

/* A clean machine with the program of seed in RAM, about to run it */
static void boot_program(uint32_t seed) {
        cpu_end_block_after_ins = 0;
        test_irq_vector = test_irq_taken = irq_pending = -1;
        pic_intpending = 0;
        test_irq_refuse = irq_refuse;
        irq_rng = seed * 2654435761u + 12345;
        if (!irq_rng)
                irq_rng = 1;
        rdtsc_count = 0;
        if (test_gen_real_mode(seed))
                test_boot_real();
        else if (test_gen_v86(seed) || test_gen_pm16(seed))
                test_boot_v86();
        else
                test_boot(TEST_PROGRAM_ENTRY);
        if (x86_opcodes_0f != test_ops_0f) {
                int c;
                memcpy(test_ops_0f, x86_opcodes_0f, sizeof(test_ops_0f));
                for (c = 0; c < 4; c++)
                        test_ops_0f[0x31 | (c << 8)] = opRDTSC_test;
                x86_opcodes_0f = test_ops_0f;
        }
}

/* Run the program on the Lua core until it has run at least budget
   instructions. Returns 0, or -1 if the core failed. */
static int run_lua(uint32_t seed, int budget) {
        int slice = cpu_s->rspeed / 100000; /* small slices: stop close to the budget */
        int slices = 0;

        boot_program(seed);
        test_gen_program(ram, seed, 200);
        checkpoint_count = 0;
        lua_ins = 0;
        lua_x86_test_hook = lua_hook;
        /* the RAM is taken at the end, so the run must end on a checkpoint */
        lua_ram_valid = 1;
        lua_irq_in_rep = 0;
        while ((lua_ins < budget || !lua_last_recorded) && checkpoint_count < MAX_CHECKPOINTS) {
                if (lua_irq_in_rep) {
                        lua_ram_valid = 0;
                        break;
                }
                /* a REP with a huge count runs on and on in passes that are not
                   checkpoints: stop after a while, and leave the RAM out of the
                   comparison, as it is in the middle of the REP */
                if (++slices > 5000) {
                        lua_ram_valid = 0;
                        break;
                }
                if (!lua_cpu_ready() || lua_cpu_exec(slice)) {
                        lua_x86_test_hook = NULL;
                        return -1;
                }
        }
        lua_x86_test_hook = NULL;
        memcpy(lua_ram, ram, mem_size * 1024);
        return 0;
}

/* The page tables of the programs that turn paging on (test_gen.c: PD_ADDR,
   then 4 page tables) */
#define PT_AREA 0x700000
#define PT_AREA_SIZE 0x5000
static uint8_t pt_copy[PT_AREA_SIZE];

/* Run the program on the C interpreter up to the Lua core's last
   checkpoint, comparing at each one. Returns the index of the first
   checkpoint that differs, -1 if all match, or -2 if the comparison ended
   early as a match (oracle_stop says why). */
static int run_oracle(uint32_t seed, state_t *got) {
        int ins = 0, cp;

        boot_program(seed);
        test_gen_program(ram, seed, 200);
        oracle_stop = NULL;
        memcpy(pt_copy, &ram[PT_AREA], PT_AREA_SIZE);
        for (cp = 0; cp < checkpoint_count; cp++) {
                const char *irq;
                while (ins < checkpoints[cp].ins && !oracle_stop) {
                        ins += oracle_step();
                }
                /* Page tables written by the program (stray addresses) with no TLB
                   flush after: a real CPU may go on with the old translations or
                   not, and so do the C dynarec (get_phys() keeps the last code
                   page) and the C interpreter in different ways */
                if (!oracle_stop && memcmp(pt_copy, &ram[PT_AREA], PT_AREA_SIZE))
                        oracle_stop = "the program wrote to its page tables, and what the TLB holds then is undefined";
                if (oracle_stop)
                        return -2;
                irq = oracle_irq(cp);
                if (irq) {
                        printf("%s\n", irq);
                        get_state(got);
                        return cp;
                }
                get_state(got);
                dump_stack(cp, "c");
                if (memcmp(got, &checkpoints[cp].state, sizeof(state_t)))
                        return cp;
                if (checkpoints[cp].dma_addr != NO_DMA)
                        mem_writeb_phys(checkpoints[cp].dma_addr, checkpoints[cp].dma_val);
        }
        return -1;
}

/* Crashes. Random code can reach cases where the C core itself crashes the
   process (an opcode table slot left NULL, page tables that point outside
   RAM, an IDIV whose quotient overflows the host's division). The Lua core
   runs the same C functions there and crashes the same way, which is the
   same behaviour. So when the Lua core crashes, the handler runs the C core
   over the same checkpoints up to there and a bit past: if it crashes too,
   the program ends as a match, with exit code 3, so a test driver can go on
   with the next seed in a new process; if it does not, that is a
   difference. A crash of the C core alone is a difference too. */
static volatile int crash_phase; /* 1: the Lua core runs; 2: the C core runs after the Lua core crashed */
static int diff_done, diff_failed; /* seeds checked so far by test_diff(), and the ones that differed */

/* A crash that is the same behaviour ends the process: the summary first */
static void exit_same_crash(void) {
        printf("%d of %d programs match\n", diff_done + 1 - diff_failed, diff_done + 1);
        fflush(stdout);
        _exit(3);
}
static uint32_t crash_seed;

static void crash_handler(int sig) {
        signal(SIGSEGV, crash_handler);
        signal(SIGFPE, crash_handler);
        signal(SIGILL, crash_handler);
        if (crash_phase == 1) {
                state_t got;
                int cp, c;

                crash_phase = 2;
                lua_x86_test_hook = NULL;
                printf("seed %u: the Lua core crashed (signal %d) after instruction %d; running the C core to there\n",
                       crash_seed, sig, lua_ins);
                fflush(stdout);
                cp = run_oracle(crash_seed, &got);
                if (cp == -2) {
                        printf("seed %u: matches until %s\n", crash_seed, oracle_stop);
                        exit_same_crash();
                }
                if (cp >= 0) {
                        printf("seed %u: differs before the crash, after instruction %d\n", crash_seed, checkpoints[cp].ins);
                        print_state("lua", &checkpoints[cp].state);
                        print_state("c", &got);
                        fflush(stdout);
                        _exit(1);
                }
                for (c = 0; c < 1000000 && !oracle_stop; c++)
                        oracle_step();
                printf("seed %u: the C core does not crash there\n", crash_seed);
                fflush(stdout);
                _exit(1);
        }
        if (crash_phase == 2) {
                printf("seed %u: the C core crashes there too (signal %d): the same behaviour\n", crash_seed, sig);
                exit_same_crash();
        }
        printf("seed %u: the C core crashed (signal %d), the Lua core did not\n", crash_seed, sig);
        fflush(stdout);
        _exit(1);
}

#ifdef _WIN32
/* On Windows a fault in code LuaJIT has compiled meets LuaJIT's own
   structured exception handlers before the C runtime turns it into a
   signal, and the process just ends. A vectored handler sees it first. */
static LONG WINAPI crash_veh(EXCEPTION_POINTERS *e) {
        switch (e->ExceptionRecord->ExceptionCode) {
        case EXCEPTION_ACCESS_VIOLATION:
                crash_handler(SIGSEGV);
                break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_INT_OVERFLOW:
                crash_handler(SIGFPE);
                break;
        case EXCEPTION_ILLEGAL_INSTRUCTION:
                crash_handler(SIGILL);
                break;
        }
        return EXCEPTION_CONTINUE_SEARCH;
}
#endif

/* host time spent on each core, for the summary */
static double time_lua, time_oracle;
static int tot_cp;

static double now_seconds(void) {
        struct timespec ts;
        timespec_get(&ts, TIME_UTC);
        return ts.tv_sec + ts.tv_nsec / 1e9;
}

static int check_seed(uint32_t seed, int budget, int verbose) {
        state_t got;
        int cp, c, err;
        double t0;

        crash_seed = seed;
        crash_phase = 1;
        t0 = now_seconds();
        err = run_lua(seed, budget);
        time_lua += now_seconds() - t0;
        if (err) {
                crash_phase = 0;
                printf("seed %u: the Lua core raised an error\n", seed);
                return 1;
        }
        crash_phase = 0;
        tot_cp += checkpoint_count;
        t0 = now_seconds();
        cp = run_oracle(seed, &got);
        time_oracle += now_seconds() - t0;
        if (cp == -2) {
                if (verbose)
                        printf("seed %u: matches until %s\n", seed, oracle_stop);
                return 0;
        }
        if (cp >= 0) {
                printf("seed %u: differs after instruction %d (block %d of %d, interrupt taken %d, raised %d)\n", seed,
                       checkpoints[cp].ins, cp, checkpoint_count, checkpoints[cp].irq_taken, checkpoints[cp].irq_raised);
                if (cp > 0)
                        print_state("was", &checkpoints[cp - 1].state);
                print_state("lua", &checkpoints[cp].state);
                print_state("c", &got);
                return 1;
        }
        for (c = 0; lua_ram_valid && c < mem_size * 1024; c++) {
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

        /* As in the emulator for a CPU with a dynarec: REP instructions then run
           in chunks of 1000 cycles, so the short ones in these programs always
           finish in one go on both cores, whatever the cycle counts. */
        cpu_use_dynarec = 1;
        checkpoints = malloc(MAX_CHECKPOINTS * sizeof(checkpoint_t));
        lua_ram = malloc(mem_size * 1024);
        signal(SIGSEGV, crash_handler);
        signal(SIGFPE, crash_handler);
        signal(SIGILL, crash_handler);
#ifdef _WIN32
        AddVectoredExceptionHandler(1, crash_veh);
#endif
        for (c = first; c < first + count; c++) {
                failed += check_seed(c, budget, test_verbose);
                diff_done++;
                diff_failed = failed;
        }
        printf("%d of %d programs match\n", count - failed, count);
        printf("time: %.2f s on the Lua core, %.2f s on the C interpreter; hook %.2f s, %d blocks\n", time_lua, time_oracle, time_hook, tot_cp);
        return failed ? 1 : 0;
}

/* Print the instructions of one program as the C interpreter runs them,
   with the state after each, and the Lua core's checkpoints. */
int test_trace(int seed, int budget) {
        state_t s;
        int ins = 0, cp = 0;

        cpu_use_dynarec = 1; /* see test_diff() */

        checkpoints = malloc(MAX_CHECKPOINTS * sizeof(checkpoint_t));
        lua_ram = malloc(mem_size * 1024);
        if (run_lua(seed, budget)) {
                printf("the Lua core raised an error\n");
                return 1;
        }
        boot_program(seed);
        test_gen_program(ram, seed, 200);
        while (cp < checkpoint_count) {
                uint32_t pc = cs + cpu_state.pc;
                printf("%6d %08x: %02x %02x %02x %02x %02x %02x\n", ins, pc, ram[pc & 0xffffff], ram[(pc + 1) & 0xffffff], ram[(pc + 2) & 0xffffff],
                       ram[(pc + 3) & 0xffffff], ram[(pc + 4) & 0xffffff], ram[(pc + 5) & 0xffffff]);
                if (!oracle_step())
                        continue;
                ins++;
                get_state(&s);
                print_state("c", &s);
                if (ins == checkpoints[cp].ins) {
                        const char *irq = oracle_irq(cp);
                        if (irq) {
                                printf("%s\n", irq);
                                return 1;
                        }
                        if (checkpoints[cp].irq_taken >= 0) {
                                printf("       interrupt %02x\n", checkpoints[cp].irq_taken);
                                get_state(&s);
                                print_state("c", &s);
                        }
                        print_state("lua", &checkpoints[cp].state);
                        if (memcmp(&s, &checkpoints[cp].state, sizeof(state_t))) {
                                printf("differs here\n");
                                return 1;
                        }
                        if (checkpoints[cp].dma_addr != NO_DMA) {
                                printf("       DMA write of %02x at %06x\n", checkpoints[cp].dma_val, checkpoints[cp].dma_addr);
                                mem_writeb_phys(checkpoints[cp].dma_addr, checkpoints[cp].dma_val);
                        }
                        cp++;
                }
        }
        return 0;
}
