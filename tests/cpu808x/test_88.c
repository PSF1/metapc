/*
  Tests for the 8088/8086 CPU core, the C core (src/cpu/808x.c) and its C
  plugin (plugins/cpu/808x), on tests captured from a real 8088: the
  SingleStepTests 8088 suite (singlestep/data/8088, see singlestep/README.md).

  Each test gives the registers and the memory before one instruction and
  what changed after it; every register, the flags the instruction defines
  and every memory byte the test lists are compared (cpu186/singlestep.c).
  Cycle counts are not. The suite's author ran the same tests on an 8086, with
  the same results, so they run on the 8086 model too.

  Usage:
    test-88 DATA_DIR|hlt [--core c|plugin] [--cpu 8088|8086] [--only NAME] [-v]

  DATA_DIR holds the folder 8088/ with the test files. Both CPUs run them
  unless --cpu picks one; --only runs the files whose name starts with NAME
  (as "8088/F6"), and -v prints every failing test rather than the first few
  of each file.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "nmi.h"
#include "pic.h"
#include "c-plugins.h"

#include "test_808x.h"
#include "moo.h"
#include "singlestep.h"

extern int is8086;
void resetx86();
void makeznptable();
void makemod1table();

/* An interrupt ends HLT, an NMI too: the handler returns to the instruction
   after it. */
static int check_hlt(void) {
        static const uint8_t code[] = {0xfb, 0xf4, 0x43, 0xeb, 0xfe}; /* sti; hlt; inc bx; jmp . */
        static const uint8_t handler[] = {0x41, 0xcf};                /* inc cx; iret */
        int c, i, failed = 0;

        for (c = 0; c < 2; c++) {
                resetx86();
                memcpy(&ram[0x10100], code, sizeof(code));
                memcpy(&ram[0x7f00], handler, sizeof(handler));
                memcpy(&ram[2 * 4], "\x00\x7f\x00\x00", 4);
                memcpy(&ram[9 * 4], "\x00\x7f\x00\x00", 4);
                loadcs(0x1000);
                cpu_state.pc = 0x0100;
                loadseg(0x3000, &cpu_state.seg_ss);
                SP = 0x1000;
                BX = CX = 0;
                cpu_state.flags = 0;
                pic.mask = pic.pend = 0;
                timer_target = (uint32_t)tsc + 0x40000000;
                nmi = 0;
                nmi_enable = nmi_mask = 1;
                ss_exec(200);
                if (BX || CX) {
                        printf("HLT did not wait\n");
                        failed = 1;
                }
                if (c)
                        nmi = 1;
                else
                        pic.pend = 2;
                /* the NMI line goes back once the handler ran */
                for (i = 0; i < 400 && !CX; i++)
                        ss_exec(1);
                nmi = 0;
                ss_exec(200);
                if (BX != 1 || CX != 1) {
                        printf("%s: the handler ran %d times and the instruction after HLT %d, should be once each\n",
                               c ? "an NMI" : "an interrupt", CX, BX);
                        failed = 1;
                }
                nmi = nmi_mask = 0;
        }
        if (!failed)
                printf("ok\n");
        return failed;
}

int main(int argc, char **argv) {
        static const char *const names[2] = {"8088", "8086"};
        const char *data = NULL, *core = "c", *only = NULL, *cpu_name = NULL, *known = NULL;
        int c;

        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "--core") && c + 1 < argc)
                        core = argv[++c];
                else if (!strcmp(argv[c], "--cpu") && c + 1 < argc)
                        cpu_name = argv[++c];
                else if (!strcmp(argv[c], "--only") && c + 1 < argc)
                        only = argv[++c];
                else if (!strcmp(argv[c], "--known") && c + 1 < argc)
                        known = argv[++c];
                else if (!strcmp(argv[c], "--list-failures"))
                        known_list_failures = 1;
                else if (!strcmp(argv[c], "-v"))
                        ss_verbose = 1;
                else
                        data = argv[c];
        }
        if (!data || (strcmp(core, "c") && strcmp(core, "plugin"))) {
                fprintf(stderr, "usage: test-88 DATA_DIR|hlt [--core c|plugin] [--cpu 8088|8086] [--only NAME] [--known FILE] [-v]\n");
                return 2;
        }

        /* Tables MetaPC builds when it resets the CPU */
        makeznptable();
        makemod1table();
        test_env.io_ff = 1; /* the tests' port reads return FFh */
        if (!strcmp(core, "c"))
                ss_exec = execx86;
        else {
                test_env.verbose = 1; /* show why loading fails, if it does */
                c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
                c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
                if (c_plugins_load_dir(TEST_C_PLUGIN_DIR "/808x")) {
                        fprintf(stderr, "cannot load the 808x C plugin\n");
                        return 2;
                }
                test_env.verbose = 0;
        }

        test_mem_init();
        memset(ram, 0x90, RAM_ALLOC);
        if (!strcmp(data, "hlt")) {
                cpu_s = find_model("8088", "8088/4.77");
                is8086 = 0;
                return check_hlt();
        }
        for (c = 0; c < 2; c++) {
                if (cpu_name && strcmp(cpu_name, names[c]))
                        continue;
                cpu_s = find_model(names[c], c ? "8086/8" : "8088/4.77");
                if (!cpu_s) {
                        fprintf(stderr, "no %s model\n", names[c]);
                        return 2;
                }
                is8086 = c;
                if (known_list_failures)
                        printf("# on the %s\n", names[c]);
                if (known && known_load(known, names[c]))
                        return 2;
                ss_run_dir(data, "8088", only);
        }
        printf("%llu of %llu tests as expected, %llu of them known failures\n",
               (unsigned long long)(ss_total_tests - ss_total_failed), (unsigned long long)ss_total_tests,
               (unsigned long long)known_failed);
        return (ss_total_failed || !ss_total_tests) ? 1 : 0;
}
