/*
  What the floppy of tests/chip brought back from a real PC (see its README.md):

    test-386 chip IMAGE [--core CORE] [--cpu NAME] [--manufacturer N]    what the chip is, how long
        its instructions take, and the integer, MMX and 3DNow! tests and the
        opcodes on a core, compared with what the chip did; N is 0 for an Intel
        CPU and 1 for another
    test-386 chip-x87 IMAGE FILE    its x87 tests, in the format of
        data/x87.txt.gz, for "test-386 x87 FILE"

  The cases are made again here, as the floppy's program made them.

  Copyright (C) 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "x87.h"
#include "mem.h"
#include "timer.h"

#include "test_386.h"
#include "x87_cases.h"
#include "../chip/cases.h"

#define GDT_AT 0x3000
#define IDT_AT 0x3800
#define HANDLERS 0x4000
#define PIT_HZ 1193182.0

static uint8_t image[1474560];
static chip_status_t status;
static const uint8_t *next, *end;

static const char *const group_names[GROUPS] = {"CPU", "Integer", "MMX and 3DNow!", "x87", "Time", "Opcodes"};
static const char *const state_names[] = {"not run", "started and not ended", "done", "not in this CPU", "hung, left out"};

static int load(const char *file) {
        FILE *f = fopen(file, "rb");
        size_t n = f ? fread(image, 1, sizeof(image), f) : 0;

        if (f)
                fclose(f);
        memcpy(&status, &image[CHIP_STATUS_TRACK * CHIP_TRACK_BYTES], sizeof(status));
        if (n != sizeof(image) || memcmp(&image[2], "METACHIP", 8)) {
                printf("%s is not an image of the chip test's floppy\n", file);
                return 1;
        }
        if (status.magic != CHIP_MAGIC) {
                printf("%s has not been run\n", file);
                return 1;
        }
        if (status.version != CASES_VERSION) {
                printf("%s has version %u of the tests, and this is %d\n", file, status.version, CASES_VERSION);
                return 1;
        }
        return 0;
}
static int open_group(int g) {
        if (status.group[g].state != DONE || status.group[g].track >= CHIP_TRACKS ||
            status.group[g].bytes > (CHIP_TRACKS - status.group[g].track) * CHIP_TRACK_BYTES)
                return 0;
        next = &image[status.group[g].track * CHIP_TRACK_BYTES];
        end = next + status.group[g].bytes;
        return 1;
}
static void get(void *p, int n) {
        if (end - next < n) {
                printf("the results end before the tests\n");
                exit(1);
        }
        memcpy(p, next, n);
        next += n;
}
static uint32_t get_number(int bytes) {
        uint32_t v = 0;

        get(&v, bytes); /* little endian, as every host MetaPC has */
        return v;
}

/* ---- On a core ---- */

typedef struct {
        uint32_t regs[8], flags, vector, error, eip;
        uint8_t mem[CHIP_MEM_SIZE];
        uint64_t mm;
} result_t;

static void (*core)(int cycs);
static int core_dynarec, failures, shown, show_all;
static struct {
        const char *name;
        int total, failed;
        uint32_t flags;
} seen[200];
static int names;

static void start(void) {
        /* the same as the program's in chip.S: LAR and LSL look */
        static const uint64_t gdt_is[5] = {0, 0x00cf9b000000ffffull, 0x00cf93000000ffffull, 0x00009b010000ffffull, 0x000093010000ffffull};
        static const uint8_t here[] = {0xeb, 0xfe};
        int c;

        test_boot(TEST_PROGRAM_ENTRY);
        memcpy(&ram[TEST_PROGRAM_ENTRY], here, 2);
        for (c = 0; c < 3; c++) {
                timer_target = (uint32_t)tsc + 20000;
                cycles = 0;
                core(20000);
        }
        cr0 &= ~0xe;
        cr0 |= 0x20;
        memcpy(&ram[GDT_AT], gdt_is, sizeof(gdt_is));
        gdt.base = GDT_AT;
        gdt.limit = sizeof(gdt_is) - 1;
        for (c = 0; c < 32; c++) {
                uint32_t at = HANDLERS + 16 * c;
                uint64_t gate = at | 0x80000 | 0x8e00ull << 32;

                memcpy(&ram[IDT_AT + 8 * c], &gate, 8);
                memcpy(&ram[at], here, 2);
        }
        idt.base = IDT_AT;
        idt.limit = 32 * 8 - 1;
        loadseg(0x10, &cpu_state.seg_ds);
        loadseg(0x10, &cpu_state.seg_es);
        loadseg(0x10, &cpu_state.seg_fs);
        loadseg(0x10, &cpu_state.seg_gs);
        loadseg(0x10, &cpu_state.seg_ss);
        flushmmucache();
}

static void run(const chip_case_t *t, result_t *r) {
        uint32_t stop = CHIP_CODE + t->len;
        int pass, c;

        for (c = 0; c < 20; c++) {
                uint8_t v = c < t->len ? t->code[c] : c == t->len ? 0xeb : c == t->len + 1 ? 0xfe : 0x90;

                mem_write_ramb_page(CHIP_CODE + c, v, &pages[CHIP_CODE >> 12]);
        }
        for (pass = 0; pass < (core_dynarec ? 3 : 1); pass++) { /* the third one runs recompiled */
                cpu_state.abrt = 0;
                cpu_state.pc = CHIP_CODE;
                for (c = 0; c < 8; c++)
                        cpu_state.regs[c].l = t->regs[c];
                cpu_state.flags = t->flags;
                cpu_state.eflags = t->flags >> 16;
                flags_extract();
                memcpy(&ram[CHIP_MEM], t->mem, CHIP_MEM_SIZE);
                cpu_state.TOP = 0;
                cpu_state.ismmx = 0;
                for (c = 0; c < 8; c++) {
                        cpu_state.tag[c] = TAG_VALID;
                        cpu_state.MM[c].q = c < 2 ? t->mm[c] : 0;
                }
                for (c = 0; c < 200 && cpu_state.pc != stop && !(cpu_state.pc >= HANDLERS && cpu_state.pc < HANDLERS + 512); c++) {
                        cycles = 0;
                        if (core_dynarec) {
                                cycles_main = 1 - 2000;
                                core(2000);
                        } else {
                                timer_target = (uint32_t)tsc;
                                core(1);
                        }
                }
        }
        flags_rebuild();
        memset(r, 0, sizeof(*r));
        r->vector = 0xff;
        for (c = 0; c < 8; c++)
                r->regs[c] = cpu_state.regs[c].l;
        r->flags = cpu_state.flags | (uint32_t)cpu_state.eflags << 16;
        if (cpu_state.pc >= HANDLERS && cpu_state.pc < HANDLERS + 512) {
                uint32_t frame[4];

                r->vector = (cpu_state.pc - HANDLERS) >> 4;
                if (0x00027d00 >> r->vector & 1) {
                        memcpy(&r->error, &ram[ESP & 0xffffff], 4);
                        r->regs[4] += 4;
                }
                memcpy(frame, &ram[r->regs[4] & 0xffffff], 12);
                r->regs[4] += 12;
                r->error &= 0xffff;
                r->eip = (frame[0] - CHIP_CODE) & 0xff;
                r->flags = frame[2];
        }
        memcpy(r->mem, &ram[CHIP_MEM], CHIP_MEM_SIZE);
        r->mm = cpu_state.MM[0].q;
}

static void compare(const chip_case_t *t) {
        static const char *const regs[8] = {"EAX", "ECX", "EDX", "EBX", "ESP", "EBP", "ESI", "EDI"};
        result_t want, got;
        char why[600] = "", code[40] = "";
        uint32_t what = get_number(2), flags;
        int c, n;

        memset(&want, 0, sizeof(want));
        memcpy(want.regs, t->regs, 32);
        memcpy(want.mem, t->mem, CHIP_MEM_SIZE);
        want.flags = t->flags;
        want.vector = 0xff;
        want.mm = t->mm[0];
        for (c = 0; c < 8; c++)
                if (what & (1 << c))
                        want.regs[c] = get_number(4);
        if (what & R_FLAGS)
                want.flags = get_number(4);
        if (what & R_MEM) {
                uint64_t changed;

                get(&changed, 8);
                for (c = 0; c < CHIP_MEM_SIZE; c++)
                        if (changed >> c & 1)
                                want.mem[c] = get_number(1);
        }
        if (what & R_VECTOR) {
                want.vector = get_number(1);
                want.error = get_number(2);
                want.eip = get_number(1);
                if (!(0x00027d00 >> want.vector & 1))
                        want.error = 0;
        }
        if (what & R_MM)
                get(&want.mm, 8);

        run(t, &got);
#define BAD(...) snprintf(why + strlen(why), sizeof(why) - strlen(why), __VA_ARGS__)
        if (got.vector != want.vector)
                BAD(" exception %d, the chip's %d;", got.vector == 0xff ? -1 : (int)got.vector, want.vector == 0xff ? -1 : (int)want.vector);
        else if (got.error != want.error || got.eip != want.eip)
                BAD(" error code %x at +%u, the chip's %x at +%u;", got.error, got.eip, want.error, want.eip);
        for (c = 0; c < 8; c++)
                if (got.regs[c] != want.regs[c])
                        BAD(" %s %08x, the chip's %08x;", regs[c], got.regs[c], want.regs[c]);
        /* RF in what an exception pushes is not the instruction's */
        flags = (got.flags ^ want.flags) & ~(want.vector == 0xff ? 0 : 0x10000);
        if (flags)
                BAD(" flags %x, the chip's %x;", got.flags, want.flags);
        for (c = 0; c < CHIP_MEM_SIZE; c++)
                if (got.mem[c] != want.mem[c]) {
                        BAD(" memory +%d %02x, the chip's %02x;", c, got.mem[c], want.mem[c]);
                        break;
                }
        if ((t->mmx == 1 || (t->mmx && cpu_has_feature(CPU_FEATURE_MMX))) && got.mm != want.mm)
                BAD(" MM0 %016llx, the chip's %016llx;", (unsigned long long)got.mm, (unsigned long long)want.mm);
        for (n = 0; n < names && strcmp(seen[n].name, t->name); n++)
                ;
        if (n == names && names < (int)(sizeof(seen) / sizeof(seen[0])) - 1)
                seen[names++].name = t->name;
        seen[n].total++;
        if (!why[0])
                return;
        failures++;
        seen[n].flags |= flags;
        if (seen[n].failed++ >= 2 && !show_all)
                return;
        for (c = 0; c < t->len; c++)
                sprintf(code + 2 * c, "%02x", t->code[c]);
        printf("%s %s, EAX %08x ECX %08x EDX %08x EBX %08x flags %x", t->name, code, t->regs[0], t->regs[1], t->regs[2], t->regs[3],
               t->flags);
        if (t->mmx)
                printf(" MM0 %016llx MM1 %016llx", (unsigned long long)t->mm[0], (unsigned long long)t->mm[1]);
        printf(":%s\n", why);
        shown++;
}

/* ---- What it says of the chip ---- */

static void show_info(void) {
        while (next < end) {
                uint32_t v[6];
                int c, i;

                get(v, 24);
                if (v[0] == 1)
                        printf("CR0 %08x, %s, %s, %u KB\n", v[2], v[3] ? "an x87" : "no x87", v[4] ? "CPUID" : "no CPUID", v[5]);
                else if (v[0] == 2) {
                        printf("CPUID %08x: %08x %08x %08x %08x  ", v[1], v[2], v[3], v[4], v[5]);
                        for (c = 2; c < 6; c++)
                                for (i = 0; i < 32; i += 8)
                                        putchar((v[c] >> i & 0xff) >= 32 && (v[c] >> i & 0xff) < 127 ? (int)(v[c] >> i & 0xff) : '.');
                        putchar('\n');
                } else if (v[4] == 0xff)
                        printf("MSR %08x: %08x%08x\n", v[1], v[3], v[2]);
                else
                        printf("MSR %08x: exception %u\n", v[1], v[4]);
        }
}
static void show_times(void) {
        double nop = 0, loop = 0;

        while (next < end) {
                uint32_t v[4];
                double ns, clocks;

                get(v, 16);
                if (v[0] >= (uint32_t)CHIP_TIMED)
                        return;
                ns = v[2] / PIT_HZ * 1e9 / v[1];
                if (v[0] == 0)
                        loop = ns;
                ns = v[0] ? (ns - loop) / CHIP_UNROLL : ns;
                if (v[0] == 1)
                        nop = ns;
                printf("%-32s %8.2f ns", chip_timed[v[0]].name, ns);
                clocks = v[3] ? ns * (v[3] / (v[2] / PIT_HZ * 1e9)) : nop > 0 ? ns / nop : 0;
                if (clocks)
                        printf("  %7.2f %s", clocks, v[3] ? "clocks" : "NOPs");
                printf("\n");
        }
}

int test_chip(void (*exec)(int cycs), int dynarec, const char *file, int manufacturer, int all) {
        static const int compared[] = {GROUP_INT, GROUP_MMX, GROUP_OPCODES};
        int g, c, total = 0;

        if (load(file))
                return 1;
        for (g = 0; g < GROUPS; g++)
                printf("%s: %s, %u tests\n", group_names[g], state_names[status.group[g].state > HUNG ? 0 : status.group[g].state],
                       status.group[g].cases);
        if (open_group(GROUP_INFO))
                show_info();
        if (open_group(GROUP_TIME))
                show_times();
        core = exec;
        core_dynarec = dynarec;
        show_all = all;
        start();
        /* AAM and AAD look at it. What else does (CPUID, MSRs) is not run here,
           and the one CPU table of the tests is number 0. */
        cpu_manufacturer = manufacturer;
        for (c = 0; c < 3; c++) {
                g = compared[c];
                if (!open_group(g))
                        continue;
                (g == GROUP_INT ? chip_int_cases : g == GROUP_MMX ? chip_mmx_cases : chip_opcode_cases)(compare);
                if (next != end) {
                        printf("%s: %d bytes of results are left\n", group_names[g], (int)(end - next));
                        failures++;
                }
                total += status.group[g].cases;
        }
        cpu_manufacturer = 0;
        for (c = 0; c < names; c++)
                if (seen[c].failed)
                        printf("%-10s %4d of %4d differ, in the flags %x\n", seen[c].name, seen[c].failed, seen[c].total, seen[c].flags);
        printf("%d of %d tests differ from the chip on %s\n", failures, total, cpu_s->name);
        return failures != 0;
}

/* ---- The x87's tests ---- */

static FILE *out;
static int written, left_out;
static void hex(const uint8_t *p, int n) {
        int c;

        if (!n)
                fputc('-', out);
        for (c = 0; c < n; c++)
                fprintf(out, "%02x", p[c]);
}
static void write_x87(const x87_test_t *t) {
        uint32_t what = get_number(1), sw = get_number(2), full = get_number(1), cw = t->cw, ax = 0, vector = 0xff;
        uint8_t mem[OPERAND_MAX], how[8];
        int c, n = 0;

        memcpy(mem, t->mem, sizeof(mem));
        if (what & 1)
                cw = get_number(2);
        if (what & 2)
                ax = get_number(2);
        if (what & 4)
                get(mem, t->mem_len);
        if (what & 8)
                vector = get_number(1);
        for (c = 0; c < 8; c++)
                n += full >> c & 1;
        for (c = 0; c < n; c += 2) {
                how[c] = get_number(1);
                if (c + 1 < n)
                        how[c + 1] = how[c] >> 4;
                how[c] &= 15;
        }
        if (vector != 0xff) {
                printf("%s %03x: exception %u, left out\n", t->name, t->cw, vector);
                left_out++;
        } else {
                fprintf(out, "%s ", t->name);
                hex(t->code, t->code_len);
                fprintf(out, " %03x %04x %d %d", t->cw, t->sw_mask, t->ulps, t->regs);
                for (c = 0; c < t->regs; c++)
                        fprintf(out, " %016llx", (unsigned long long)bits_of(t->st[c]));
                fputc(' ', out);
                hex(t->mem, t->mem_len);
                fprintf(out, " > %03x %04x %04x %02x", cw, sw, ax, full);
        }
        for (c = 0; c < n; c++) {
                x87_reg_t r;

                memset(&r, 0, sizeof(r));
                if (how[c] == 15) {
                        get(&r.man, 8);
                        get(&r.se, 2);
                } else
                        r = extended(t->st[how[c]]);
                if (vector == 0xff)
                        fprintf(out, " %04x:%016llx", r.se, (unsigned long long)r.man);
        }
        if (vector == 0xff) {
                fputc(' ', out);
                hex(mem, t->mem_len);
                fputc('\n', out);
                written++;
        }
}
int test_chip_x87(const char *file, const char *to) {
        if (load(file))
                return 1;
        if (!open_group(GROUP_X87)) {
                printf("x87: %s\n", state_names[status.group[GROUP_X87].state > HUNG ? 0 : status.group[GROUP_X87].state]);
                return 1;
        }
        out = fopen(to, "wb");
        if (!out) {
                printf("cannot write %s\n", to);
                return 1;
        }
        x87_cases(write_x87);
        fclose(out);
        printf("%d tests, %d left out\n", written, left_out);
        return next != end;
}
