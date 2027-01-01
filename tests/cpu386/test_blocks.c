/*
  From a recompiled block to the next (test-386 check blocks), and the flags
  the blocks work out (check flag-use): MetaPC, Copyright 2026, 2027 Pedro A.
  Pelaez, GPL v2.

  The dynarec runs ready blocks one after another in code of its own, and
  works the flags out in it too (codegen_backend_x86-64_routines.c). Here that
  code meets everything that has to make it stop, or choose another block;
  the interpreter, or what the CPU's manual says, is the reference.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "codegen.h"
#include "cpu_irq.h"
#include "nmi.h"
#include "x86_flags.h"

#include "test_386.h"
#include "blocks.h"

typedef void (*exec_fn_t)(int cycs);

extern int cpu_use_dynarec, cycles_main;
void exec386(int cycs);

#define IDT 0x4000
#define GDT 0x4800
#define PAGE_TABLE 0x5000
#define PAGE_DIR 0x6000
#define HANDLER 0x7000 /* jmp . */

static uint32_t r = 1;
static uint32_t rnd(void) {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;
        return r;
}

/* The interpreter runs on until the next timer, whatever its cycles. */
static void run_for(exec_fn_t exec, int cycs) {
        timer_target = (uint32_t)tsc + cycs;
        exec(cycs);
}

static void put32(uint32_t addr, uint32_t v) { memcpy(&ram[addr], &v, 4); }

/* One of the programs, in 32-bit flat protected mode, with more segments and an IDT whose every
   handler is HANDLER. */
static void boot(exec_fn_t exec, uint32_t program) {
        static const uint32_t descriptors[][2] = {
                {0, 0},
                {0x0000ffff, 0x00cf9a00}, /* 0x08: code */
                {0x0000ffff, 0x00cf9200}, /* 0x10: data */
                {0x0100ffff, 0x00cf9200}, /* 0x18: data, base 0x100 */
                {0x0100ffff, 0x00cf9a00}, /* 0x20: code, base 0x100 */
                {0x0000ffff, 0x008f9a00}, /* 0x28: 16-bit code */
        };
        int c;

        test_boot(BLOCKS_ADDR + BLOCKS_STOP);
        memcpy(&ram[BLOCKS_ADDR], blocks_bin, sizeof(blocks_bin));
        memcpy(&ram[GDT], descriptors, sizeof(descriptors));
        for (c = 0; c < 256; c++) {
                put32(IDT + c * 8, 0x00080000 | HANDLER);
                put32(IDT + c * 8 + 4, 0x00008e00);
        }
        ram[HANDLER] = 0xeb;
        ram[HANDLER + 1] = 0xfe;
        put32(PAGE_DIR, PAGE_TABLE | 7);
        for (c = 0; c < 1024; c++)
                put32(PAGE_TABLE + c * 4, (c << 12) | 7);
        cycles = cycles_main = 0;
        run_for(exec, 3000); /* the boot code */
        gdt.base = GDT;
        gdt.limit = sizeof(descriptors) - 1;
        idt.base = IDT;
        idt.limit = 0x7ff;
        EAX = EBX = EDX = ESI = EDI = ECX = EBP = 0;
        cpu_state.flags = 2;
        cpu_state.flags_op = FLAGS_UNKNOWN;
        cpu_state.pc = BLOCKS_ADDR + program;
}

/* ---- What makes it stop ---- */

enum {
        IRQ,
        IRQ_OFF,
        IRQ_APIC,
        IRQ_APIC_PIN,
        NMI_PIN,
        NMI_MASKED,
        NMI_BLOCKED,
        NMI_APIC,
        NMI_APIC_PIN,
        SMI,
        STEP,
        CACHE_OFF,
        FAULT,
        EVENTS
};
static const char *const event_names[] = {"an interrupt", "an interrupt with IF clear", "an interrupt of the APIC",
                                          "an interrupt of the 8259 through the APIC", "an NMI", "an NMI the board masks",
                                          "an NMI inside another's handler", "an NMI of the APIC",
                                          "an NMI of the board through the APIC", "an SMI", "single step", "the cache turned off",
                                          "a fault"};
#define ON_APIC(e) ((e) == IRQ_APIC || (e) == IRQ_APIC_PIN || (e) == NMI_APIC || (e) == NMI_APIC_PIN)
#define EVENT_AT 1000 /* the write to 0xe0000000 it comes with */

static int event, writes, taken, blocks_at, early;

/* What the APIC answers; early counts the questions before it has said (cpu_apic_waiting[]), or a pin,
   that there may be something. */
static int apic_irq(void) {
        early += writes < EVENT_AT;
        return (event == IRQ_APIC || event == IRQ_APIC_PIN) && writes >= EVENT_AT && !taken;
}
static uint8_t apic_ack(void) {
        taken = 1;
        pic_intpending = cpu_apic_waiting[0] = 0;
        return 0x40;
}
static int apic_nmi(void) {
        early += writes < EVENT_AT;
        return (event == NMI_APIC || event == NMI_APIC_PIN) && writes >= EVENT_AT && !taken;
}
static void apic_nmi_ack(void) {
        taken = 1;
        nmi = cpu_apic_waiting[0] = 0;
}

static void event_write(uint32_t addr, uint8_t val, void *p) {
        if (++writes != EVENT_AT)
                return;
        blocks_at = cpu_recomp_blocks;
        switch (event) {
        case IRQ:
        case IRQ_OFF:
                test_irq_vector = 0x40;
                pic_intpending = 1;
                break;
        case IRQ_APIC:
        case NMI_APIC:
                cpu_apic_waiting[0] = 1;
                break;
        case IRQ_APIC_PIN:
                pic_intpending = 1;
                break;
        case NMI_APIC_PIN:
        case NMI_PIN:
        case NMI_MASKED:
        case NMI_BLOCKED:
                nmi = 1;
                break;
        case SMI:
                cpu_state.smi_pending = 1;
                break;
        case STEP:
                cpu_state.flags |= T_FLAG;
                break;
        case CACHE_OFF:
                cr0 |= 1 << 30;
                break;
        case FAULT:
                cpu_state.abrt = ABRT_GPF;
                abrt_error = 0;
                break;
        }
}

static int check_events(exec_fn_t exec, int dynarec) {
        static mem_mapping_t mapping;
        int failed = 0;

        for (event = 0; event < EVENTS; event++) {
                int stops = event != IRQ_OFF && event != NMI_MASKED && event != NMI_BLOCKED && event != CACHE_OFF;
                int at_handler;

                /* the interpreters, for machines with one CPU, do not ask the APIC */
                if (ON_APIC(event) && !dynarec)
                        continue;
                boot(exec, event == IRQ_OFF ? BLOCKS_EVENT_NO_IF : BLOCKS_EVENT);
                mem_mapping_add(&mapping, 0xe0000000, 0x10000, NULL, NULL, NULL, event_write, NULL, NULL, NULL,
                                MEM_MAPPING_EXTERNAL, NULL);
                put32(0x38000, 0xfeeb); /* the SMI's handler, jmp . */
                writes = taken = early = 0;
                nmi = nmi_auto_clear = 0;
                nmi_mask = event != NMI_MASKED;
                nmi_enable = event != NMI_BLOCKED;
                cpu_apic_irq_pending = apic_irq;
                cpu_apic_irq_ack = apic_ack;
                cpu_apic_nmi_pending = apic_nmi;
                cpu_apic_nmi_ack = apic_nmi_ack;
                cpu_apic_active = ON_APIC(event);
                cpu_apic_waiting[0] = 0;
                run_for(exec, cpu_s->rspeed / 100);
                at_handler = event == SMI ? cs + cpu_state.pc == 0x38000 : cpu_state.pc == HANDLER;
                /* taken before the next block; a step comes after one instruction of it */
                if (writes < EVENT_AT || at_handler != stops ||
                    (stops && EBX != EVENT_AT - 1 && !(event == STEP && EBX == EVENT_AT))) {
                        printf("%s: %d writes, EBX %u, EIP %08x, %s in the handler\n", event_names[event], writes, EBX,
                               cpu_state.pc, at_handler ? "" : "not");
                        failed = 1;
                }
                if (early) {
                        printf("%s: the APIC, with nothing waiting, was asked %d times\n", event_names[event], early);
                        failed = 1;
                }
                if (event == CACHE_OFF && dynarec && cpu_recomp_blocks - blocks_at > 1) {
                        printf("%d blocks ran with the cache off\n", cpu_recomp_blocks - blocks_at);
                        failed = 1;
                }
                cpu_apic_active = nmi = nmi_mask = pic_intpending = 0;
                cpu_apic_waiting[0] = 1;
                test_irq_vector = -1;
                nmi_enable = 1;
                cr0 &= ~(1 << 30);
                mem_mapping_disable(&mapping);
        }
        return failed;
}

/* The blocks stop when their time is over, and it goes on from there. */
static int check_time(exec_fn_t exec) {
        uint64_t start;
        int c;

        boot(exec, BLOCKS_PAGES);
        start = tsc;
        for (c = 1; c <= 20; c++) {
                exec(20000);
                if (tsc - start < c * 20000ull - 2000 || tsc - start > c * 20000ull + 2000) {
                        printf("%d cycles have taken %llu\n", c * 20000, (unsigned long long)(tsc - start));
                        return 1;
                }
        }
        return 0;
}

/* ---- Which block comes ---- */

static int check_programs(exec_fn_t exec, int dynarec) {
        static const struct {
                const char *name;
                uint32_t program;
                int paging;
                uint32_t ebp;
        } programs[] = {{"code written to", BLOCKS_SMC, 0},       {"code of other pages written to", BLOCKS_SMC_PAGES, 0},
                        {"a page mapped twice", BLOCKS_ALIAS, 1},
                        {"a page mapped elsewhere", BLOCKS_REMAP, 1, 0x1000},
                        /* blocks with the same place in codeblock_hash[] */
                        {"a page mapped 128 KB away", BLOCKS_REMAP, 1, 0x20000},
                        {"a page that goes away", BLOCKS_FAULT, 1},
                        {"other segments", BLOCKS_SEGMENTS, 0},   {"16 and 32-bit code", BLOCKS_16BIT, 0},
                        {"the top of the FPU stack", BLOCKS_FPU_TOP, 0}, {"over the end of a page", BLOCKS_PAGES, 0},
                        {"the same with paging", BLOCKS_PAGES, 1}};
        static const uint8_t remapped[2][12] = {
                {0x83, 0xc3, 0x01, 0xe8, 0x00, 0x00, 0x00, 0x00, 0x5f, 0x01, 0xfb, 0xc3}, /* addl $1, %ebx; call .+5; popl %edi; addl %edi, %ebx; ret */
                {0x83, 0xc2, 0x07, 0xeb, 0x00, 0x01, 0xd3, 0xd1, 0xc3, 0xc3}};            /* addl $7, %edx; jmp .+2; addl %edx, %ebx; roll %ebx; ret */
        int c, run, failed = 0;

        for (c = 0; c < (int)(sizeof(programs) / sizeof(programs[0])); c++) {
                uint32_t seen[2][10];

                for (run = 0; run < 2; run++) {
                        int s;

                        cpu_use_dynarec = run && dynarec;
                        boot(run ? exec : exec386, programs[c].program);
                        EBP = programs[c].ebp;
                        put32(PAGE_TABLE + 0xa0 * 4, 0x20007);
                        memcpy(&ram[0x20000], remapped[0], sizeof(remapped[0]));
                        memcpy(&ram[0x21000], remapped[1], sizeof(remapped[1]));
                        memcpy(&ram[0x0], remapped[1], sizeof(remapped[1])); /* 0x20000 ^ 0x20000 */
                        if (programs[c].paging) {
                                cr3 = PAGE_DIR;
                                cr0 |= 0x80000000;
                                flushmmucache();
                        }
                        for (s = 0; s < 100; s++)
                                run_for(run ? exec : exec386, cpu_s->rspeed / 1000);
                        flags_rebuild();
                        for (s = 0; s < 8; s++)
                                seen[run][s] = cpu_state.regs[s].l;
                        seen[run][8] = cpu_state.pc;
                        memcpy(&seen[run][9], &ram[0], 4);
                        cr0 &= 0x7fffffff;
                        flushmmucache();
                }
                cpu_use_dynarec = dynarec;
                if (ram[seen[0][8]] != 0xeb || ram[seen[0][8] + 1] != 0xfe || ECX) {
                        printf("%s: the program did not end, EIP %08x ECX %u\n", programs[c].name, seen[0][8], ECX);
                        failed = 1;
                } else if (memcmp(seen[0], seen[1], sizeof(seen[0]))) {
                        printf("%s: EAX %08x EBX %08x EDX %08x EDI %08x EIP %08x, should be %08x %08x %08x %08x %08x\n",
                               programs[c].name, seen[1][0], seen[1][3], seen[1][2], seen[1][7], seen[1][8], seen[0][0],
                               seen[0][3], seen[0][2], seen[0][7], seen[0][8]);
                        failed = 1;
                }
        }
        return failed;
}

int test_blocks(void (*exec)(int cycs)) {
        int dynarec = cpu_use_dynarec;
        int failed = check_events(exec, dynarec);

        if (dynarec)
                failed |= check_time(exec);
        failed |= check_programs(exec, dynarec);
        if (!failed)
                printf("ok\n");
        return failed;
}

/* ---- The flags ---- */

#define PROGRAMS 6000
#define PROGRAM_SIZE 48

/* An operation that sets flags, on random operands, then something that needs them: in the same
   block, where the recompiler knows what set them, or in the next one, where it does not. */
static int make_program(uint8_t *p) {
        static const uint8_t arith[] = {0x01, 0x11, 0x19, 0x29, 0x21, 0x39, 0x85}; /* add adc sbb sub and cmp test: %ecx, %eax */
        uint32_t op = rnd() % 19;
        int size = rnd() % 3, n = 0, use;

        p[n++] = 0x68; /* pushl, popfl: the flags before */
        put32((uint32_t)(p - ram) + n, (rnd() & 0x8d5) | 2);
        n += 4;
        p[n++] = 0x9d;
        if (rnd() & 1) { /* jmp to the next instruction: a block of its own */
                p[n++] = 0xeb;
                p[n++] = 0;
        }

        if (size == 1)
                p[n++] = 0x66;
        if (op < 7) {
                p[n++] = arith[op] - (size == 0);
                p[n++] = 0xc8;
        } else if (op < 9) { /* inc, dec %eax */
                p[n++] = 0xfe + (size > 0);
                p[n++] = 0xc0 | ((op - 7) << 3);
        } else if (op < 17) { /* rol to sar %eax, but for rcl and rcr, by an immediate or by %cl */
                static const uint8_t kinds[] = {0, 1, 4, 5, 7, 4, 5, 7};
                int by_cl = rnd() & 1;

                p[n++] = (by_cl ? 0xd2 : 0xc0) + (size > 0);
                p[n++] = 0xc0 | (kinds[op - 9] << 3);
                if (!by_cl)
                        p[n++] = (rnd() & 3) ? 1 + rnd() % 31 : 1;
        } else { /* shld, shrd %ecx, %eax */
                if (!size)
                        p[n++] = 0x66;
                p[n++] = 0x0f;
                p[n++] = op == 17 ? 0xa4 : 0xac;
                p[n++] = 0xc8;
                p[n++] = 1 + rnd() % 15;
        }

        if (rnd() & 1) {
                p[n++] = 0xeb;
                p[n++] = 0;
        }
        use = rnd() % 23;
        if (use < 16) { /* a conditional jump over an instruction */
                p[n++] = 0x70 | use;
                p[n++] = 1;
                p[n++] = 0x46; /* incl %esi */
        } else {
                static const uint8_t uses[7][4] = {
                        {2, 0x43},                         /* incl %ebx */
                        {2, 0x4b},                         /* decl %ebx */
                        {2, 0xd1, 0xc3},                   /* roll $1, %ebx */
                        {2, 0x66, 0xd1, 0xcb},             /* rorw $1, %bx */
                        {2, 0x11, 0xd3},                   /* adcl %edx, %ebx */
                        {2, 0x19, 0xd3},                   /* sbbl %edx, %ebx */
                        {2, 0x80, 0xd3, 0x35}};            /* adcb $0x35, %bl */
                static const uint8_t lengths[7] = {1, 1, 2, 3, 2, 2, 3};

                memcpy(&p[n], &uses[use - 16][1], lengths[use - 16]);
                n += lengths[use - 16];
        }
        p[n++] = 0x9c; /* pushfl; popl %edi */
        p[n++] = 0x5f;
        p[n++] = 0xeb; /* jmp . */
        p[n++] = 0xfe;
        return n;
}

int test_flag_use(void (*exec)(int cycs)) {
        const uint32_t at = 0x100000;
        int dynarec = cpu_use_dynarec, c, run, n;

        boot(exec, BLOCKS_STOP);
        for (c = 0; c < PROGRAMS; c++) {
                static const uint32_t edges[] = {0, 1, 0x7f, 0x80, 0xff, 0x7fff, 0x8000, 0xffff, 0x7fffffff, 0x80000000, 0xffffffff, 0x40};
                uint32_t in[6], seen[2][10];
                uint32_t entry = at + c * PROGRAM_SIZE;
                int d;

                n = make_program(&ram[entry]);
                for (d = 0; d < 6; d++)
                        in[d] = (rnd() & 0x30000) ? rnd() : edges[rnd() % 12];
                /* the interpreter, then the core three times: it marks the blocks, translates them, runs them */
                for (run = 0; run < 4; run++) {
                        uint32_t *to = seen[run > 0];
                        int s;

                        EAX = in[0];
                        ECX = in[1];
                        EDX = in[2];
                        EBX = in[3];
                        ESI = in[4];
                        EDI = in[5];
                        cpu_state.pc = entry;
                        cpu_state.flags_op = FLAGS_UNKNOWN;
                        cycles = cycles_main = 0;
                        cpu_use_dynarec = run && dynarec;
                        for (s = 0; s < 50 && cpu_state.pc != entry + n - 2; s++)
                                run_for(run ? exec : exec386, 2000);
                        for (s = 0; s < 8; s++)
                                to[s] = cpu_state.regs[s].l;
                        to[8] = cpu_state.pc;
                        if (run && memcmp(seen[0], seen[1], 9 * sizeof(uint32_t))) {
                                printf("program %d, run %d:", c, run);
                                for (s = 0; s < n; s++)
                                        printf(" %02x", ram[entry + s]);
                                printf("\n EAX %08x ECX %08x EDX %08x EBX %08x: flags %04x ESI %08x EBX %08x EIP %08x, should be %04x "
                                       "%08x %08x %08x\n",
                                       in[0], in[1], in[2], in[3], seen[1][7], seen[1][6], seen[1][3], seen[1][8], seen[0][7],
                                       seen[0][6], seen[0][3], seen[0][8]);
                                return 1;
                        }
                }
        }
        printf("ok\n");
        return 0;
}
