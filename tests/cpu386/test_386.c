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

#include "test_386.h"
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

void test_machine_init(const char *cpu_name) {
        static int mem_ready;

        test_model.cpu[0].cpus = cpus_K6_SS7;
        models[0] = &test_model;
        model = 0;
        cpu_manufacturer = 0;
        cpu = find_cpu(cpus_K6_SS7, cpu_name);
        mem_size = 16384;
        if (!mem_ready) {
                mem_init();
                mem_ready = 1;
        }
        mem_alloc();
        cpu_set();
        codegen_init();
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
static void load_c_plugin(const char *dir) {
        test_verbose = 1; /* show why loading fails, if it does */
        c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
        c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
        if (!dir || c_plugins_load_dir(dir)) {
                fprintf(stderr, "cannot load the C plugin (give its directory with --cplugin DIR)\n");
                exit(2);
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
#endif
        if (!strcmp(name, "dynarec")) {
                cpu_use_dynarec = 1;
                return exec386_dynarec;
        }
        if (!strcmp(name, "interp")) {
                cpu_use_dynarec = 0;
                return exec386;
        }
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

static void usage(void) {
        fprintf(stderr, "usage: test-386 bench WORKLOAD [--core dynarec|interp|c] [--cpu NAME] [--seconds S]\n"
                        "       test-386 hash WORKLOAD [--core dynarec|interp|c] [--cpu NAME] [--slices N]\n"
                        "       test-386 check outside-ram [--core dynarec|interp|c]\n"
                        "       test-386 cdiff-run SEED FILE [--core dynarec|c] [--slices N]\n"
                        "       test-386 cdiff-compare FILE1 FILE2\n"
                        "--core c runs the C plugin in --cplugin DIR (or TEST_386_CPLUGIN). cdiff-run\n"
                        "runs one random\n"
                        "program and writes the state after every slice to FILE; cdiff-compare compares\n"
                        "two runs (the C plugin's core against the C dynarec, see test_cdiff.c).\n"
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

int main(int argc, char **argv) {
        exec_fn_t exec;
        int slice, slices, c;

        if (argc < 3)
                usage();
        test_verbose = getenv("TEST_VERBOSE") != NULL;
        /*Unbuffered: what was printed before a crash is not lost*/
        setvbuf(stdout, NULL, _IONBF, 0);
        test_machine_init(arg(argc, argv, "--cpu", "K6-2+/550"));
#ifdef TEST_WITH_TINYCC
        if (!strcmp(arg(argc, argv, "--core", "dynarec"), "c"))
                load_c_plugin(arg(argc, argv, "--cplugin", getenv("TEST_386_CPLUGIN")));
        if (!strcmp(argv[1], "cdiff-run") && argc >= 4)
                return test_cdiff_run(atoi(argv[2]), atoi(arg(argc, argv, "--slices", "300")),
                                      !strcmp(arg(argc, argv, "--core", "dynarec"), "c"), argv[3]);
        if (!strcmp(argv[1], "cdiff-compare") && argc >= 4)
                return test_cdiff_compare(argv[2], argv[3]);
#endif
        exec = core_by_name(arg(argc, argv, "--core", "dynarec"));
        /* As runpc() does: 1/100 of a second of emulated time per call. */
        slice = cpu_s->rspeed / 100;
        if (!strcmp(argv[1], "check") && !strcmp(argv[2], "outside-ram"))
                return outside_ram(exec, slice);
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
