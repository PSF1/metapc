/*
  Protected mode as software sees it: segment loads, far jumps, calls and
  returns, gates, interrupts, task switches, virtual 8086 mode, paging, who may
  run what, the I/O permission map and single stepping, with the exceptions they
  raise and their error codes. The expected results are those
  of Intel's manuals (80386 Programmer's Reference Manual, and Software
  Developer's Manual volumes 2 and 3), not what one of MetaPC's cores does.

  Each case boots into 32-bit protected mode, loads the tables below, goes to
  its starting ring (or to virtual 8086 mode) with an IRETD and runs a few
  instructions. Every place they can end at (the exception handlers, the
  targets of jumps and calls, the entries of the tasks) is a JMP to itself,
  so that the test finds the CPU there, just as the transfer left it.

  Copyright (C) 2026, 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "mem.h"
#include "timer.h"

#include "test_386.h"
#include "test_hardware.h"

/* ---- Memory ---- */
#define GDT 0x20000
#define LDT 0x21000
#define IDT 0x22000
#define TSS_A 0x23000 /* the task the cases start in */
#define TSS_B 0x24000 /* another 386 task */
#define TSS_C 0x25000 /* a 286 task */
#define TSS_H 0x26000 /* a handler that is a task */
#define HANDLERS 0x28000 /* 16 bytes a vector */
#define CODE 0x30000     /* the case's instructions */
#define TARGET 0x34000   /* where its jumps and calls go */
#define TASK_B 0x35000
#define TASK_C 0x36000
#define STACK_R0 0x4f000 /* of a case that starts at ring 0 */
#define ESP0 0x50000     /* of the TSS */
#define ESP1 0x52000
#define ESP2 0x54000
#define STACK_R3 0x56000 /* of a case that starts at ring 3 or in V86 mode */
#define ESP_B 0x58000
#define ESP_C 0xa000
#define PAGE_DIR 0x60000
#define PAGE_TABLE 0x61000

/* ---- Selectors ---- */
#define CS0 0x08
#define DS0 0x10
#define CS3 0x1b
#define DS3 0x23
#define CS1 0x29
#define DS1 0x31
#define CONF0 0x38 /* conforming, readable code, DPL 0 */
#define SEL_A 0x40
#define SEL_B 0x48
#define SEL_C 0x50
#define SEL_LDT 0x58
#define X 0x60 /* what each case needs */
#define Y 0x68
#define Z 0x70
#define BEYOND 0x80 /* past the GDT's limit */
#define GDT_LIMIT 0x7f
#define LDT_X 0x04 /* in the LDT (TI set) */
#define LDT_BEYOND 0x14
#define LDT_LIMIT 0x0f

/* ---- Descriptor access bytes ---- */
#define P 0x80
#define DPL_(n) ((n) << 5)
#define T_CODE 0x1a
#define T_EXEC_ONLY 0x18
#define T_CONF 0x1e
#define T_DATA 0x12
#define T_RODATA 0x10
#define T_TSS16 0x01
#define T_LDT 0x02
#define T_CALLG16 0x04
#define T_TASKG 0x05
#define T_INTG16 0x06
#define T_TSS32 0x09
#define T_CALLG 0x0c
#define T_INTG 0x0e
#define T_TRAPG 0x0f
#define BUSY 0x02

#define EFL_NT 0x4000
#define EFL_VM 0x20000
#define VEC 0x40 /* the vector of the cases' INT, DPL 3 */

static const char *case_name;
static int case_failed, failures, cases;
static void (*run_exec)(int cycs);

static uint32_t code_pos;
static int start_ring; /* 0, 1, 3, or V86 */
#define V86 4
static uint32_t start_cs, start_eip, start_ss, start_esp;
static uint32_t start_eflags;
static int paging;
static uint16_t gdt_limit, idt_limit;

static uint8_t rd8(uint32_t a) { return ram[a]; }
static uint16_t rd16(uint32_t a) { return ram[a] | (ram[a + 1] << 8); }
static uint32_t rd32(uint32_t a) { return rd16(a) | ((uint32_t)rd16(a + 2) << 16); }
static void wr16(uint32_t a, uint32_t v) {
        ram[a] = v;
        ram[a + 1] = v >> 8;
}
static void wr32(uint32_t a, uint32_t v) {
        wr16(a, v);
        wr16(a + 2, v >> 16);
}

static void bad(const char *format, ...) {
        va_list ap;

#ifdef TEST_WITH_HARDWARE
        if (hw_unsupported) { /* the hypervisor does not do it: nothing to compare */
                if (!case_failed)
                        printf("%s: not run\n", case_name);
                case_failed = 1;
                return;
        }
#endif
        if (!case_failed)
                failures++;
        case_failed = 1;
        printf("%s: ", case_name);
        va_start(ap, format);
        vprintf(format, ap);
        va_end(ap);
        printf("\n");
}

#define EQ(what, got, want)                                                                                                      \
        do {                                                                                                                     \
                uint32_t g_ = (got), w_ = (want);                                                                                \
                if (g_ != w_)                                                                                                    \
                        bad("%s is %x, should be %x", what, g_, w_);                                                             \
        } while (0)

/* ---- Tables ---- */

static uint32_t desc_addr(int sel) { return ((sel & 4) ? LDT : GDT) + (sel & ~7); }

/* flags: 0xc for 32-bit with 4 KB units, 0x4 for 32-bit, 0 for 16-bit */
static void desc(int sel, uint32_t base, uint32_t limit, int access, int flags) {
        uint32_t d = desc_addr(sel);

        wr16(d, limit);
        wr16(d + 2, base);
        ram[d + 4] = base >> 16;
        ram[d + 5] = access;
        ram[d + 6] = (flags << 4) | ((limit >> 16) & 15);
        ram[d + 7] = base >> 24;
}
static void flat(int sel, int access) { desc(sel, 0, 0xfffff, access, 0xc); }

static void gate_at(uint32_t d, int sel, uint32_t offset, int access, int count) {
        wr16(d, offset);
        wr16(d + 2, sel);
        ram[d + 4] = count;
        ram[d + 5] = access;
        wr16(d + 6, offset >> 16);
}
static void gate(int sel, int target, uint32_t offset, int access, int count) {
        gate_at(desc_addr(sel), target, offset, access, count);
}
static void idt_gate(int vec, int target, uint32_t offset, int access) { gate_at(IDT + vec * 8, target, offset, access, 0); }

static void tss32(uint32_t t, uint32_t eip, uint32_t eflags, int code, int stack, uint32_t esp, int data) {
        int c;

        wr32(t + 0x04, ESP0);
        wr32(t + 0x08, DS0);
        wr32(t + 0x0c, ESP1);
        wr32(t + 0x10, DS1);
        wr32(t + 0x1c, PAGE_DIR);
        wr32(t + 0x20, eip);
        wr32(t + 0x24, eflags);
        for (c = 0; c < 8; c++)
                wr32(t + 0x28 + c * 4, 0xb0b00000 | c);
        wr32(t + 0x38, esp);
        wr32(t + 0x48, data);
        wr32(t + 0x4c, code);
        wr32(t + 0x50, stack);
        wr32(t + 0x54, data);
        wr32(t + 0x58, data);
        wr32(t + 0x5c, data);
        wr32(t + 0x60, 0);
        wr32(t + 0x64, 0x00680000);
}
static void tss16(uint32_t t, int ip, int flags, int code, int stack, int sp, int data) {
        int c;

        wr16(t + 0x02, ESP_C);
        wr16(t + 0x04, DS0);
        wr16(t + 0x0e, ip);
        wr16(t + 0x10, flags);
        for (c = 0; c < 8; c++)
                wr16(t + 0x12 + c * 2, 0xc0c0 | c);
        wr16(t + 0x1a, sp);
        wr16(t + 0x22, data);
        wr16(t + 0x24, code);
        wr16(t + 0x26, stack);
        wr16(t + 0x28, data);
        wr16(t + 0x2a, 0);
}

static void halt_at(uint32_t a) { wr16(a, 0xfeeb); } /* jmp . */

/* ---- Code ---- */

static void put(int n, ...) {
        va_list ap;

        va_start(ap, n);
        while (n--)
                ram[code_pos++] = va_arg(ap, int);
        va_end(ap);
}
static void put32(uint32_t v) {
        wr32(code_pos, v);
        code_pos += 4;
}
static void put16(uint32_t v) {
        wr16(code_pos, v);
        code_pos += 2;
}
static uint32_t here(void) { return code_pos; }

static void mov_eax(uint32_t v) {
        put(1, 0xb8);
        put32(v);
}
static void push(uint32_t v) {
        put(1, 0x68);
        put32(v);
}
/* These return the address of the instruction the case is about */
static uint32_t load_seg(int modrm, uint32_t sel) { /* mov sreg, ax */
        uint32_t at;

        mov_eax(sel);
        at = here();
        put(2, 0x8e, modrm);
        return at;
}
#define TO_ES 0xc0
#define TO_SS 0xd0
#define TO_DS 0xd8
#define TO_FS 0xe0
static uint32_t far_op(int op, int sel, uint32_t offset) {
        uint32_t at = here();

        put(1, op);
        put32(offset);
        put16(sel);
        return at;
}
static uint32_t jmp_far(int sel, uint32_t offset) { return far_op(0xea, sel, offset); }
static uint32_t call_far(int sel, uint32_t offset) { return far_op(0x9a, sel, offset); }
static uint32_t op1(int op) {
        uint32_t at = here();

        put(1, op);
        return at;
}
static uint32_t int_n(int vec) {
        uint32_t at = here();

        put(2, 0xcd, vec);
        return at;
}
#define RETF 0xcb
#define IRETD 0xcf

/* ---- A case ---- */

/* The tables, with a ring to start at (or V86) and more EFLAGS bits */
static void begin(const char *name, int ring, uint32_t eflags) {
        int c;

        case_name = name;
        case_failed = 0;
#ifdef TEST_WITH_HARDWARE
        hw_unsupported = 0;
#endif
        cases++;
        paging = 0;
        test_boot(TEST_PROGRAM_ENTRY);
        memset(&ram[0x10000], 0, 0x60000);

        flat(CS0, P | T_CODE);
        flat(DS0, P | T_DATA);
        flat(CS3, P | DPL_(3) | T_CODE);
        flat(DS3, P | DPL_(3) | T_DATA);
        flat(CS1, P | DPL_(1) | T_CODE);
        flat(DS1, P | DPL_(1) | T_DATA);
        flat(CONF0, P | T_CONF);
        desc(SEL_A, TSS_A, 0x67, P | T_TSS32, 0);
        desc(SEL_B, TSS_B, 0x67, P | T_TSS32, 0);
        desc(SEL_C, TSS_C, 0x2b, P | T_TSS16, 0);
        desc(SEL_LDT, LDT, LDT_LIMIT, P | T_LDT, 0);
        flat(LDT_X, P | DPL_(3) | T_DATA);
        gdt_limit = GDT_LIMIT;
        idt_limit = 0x7ff;
        for (c = 0; c < 256; c++) {
                idt_gate(c, CS0, HANDLERS + c * 16, P | T_INTG | (c == 3 || c == 4 || c == VEC ? DPL_(3) : 0));
                halt_at(HANDLERS + c * 16);
        }
        halt_at(TARGET);
        halt_at(TASK_B);
        halt_at(TASK_C);
        tss32(TSS_A, 0, 0, 0, 0, 0, 0);
        tss32(TSS_B, TASK_B, 2, CS0, DS0, ESP_B, DS0);
        /* the 286 task's code and stack are 64 KB segments of their own (Y, Z) */
        desc(Y, 0x30000, 0xffff, P | T_CODE, 0);
        desc(Z, 0x40000, 0xffff, P | T_DATA, 0);
        tss16(TSS_C, TASK_C - 0x30000, 2, Y, Z, ESP_C, DS0);

        start_ring = ring;
        start_eflags = eflags | 2;
        start_eip = CODE;
        start_cs = ring == 3 ? CS3 : ring == 1 ? CS1 : CS0;
        start_ss = ring == 3 ? DS3 : ring == 1 ? DS1 : DS0;
        start_esp = ring ? STACK_R3 : STACK_R0;
        if (ring == V86) {
                start_eflags |= EFL_VM;
                start_cs = CODE >> 4;
                start_eip = 0;
                start_ss = 0x5000;
                start_esp = STACK_R3 - 0x50000;
        }
        code_pos = CODE;
}

/* Pages 0 to 4 MB onto themselves, for user code, except the page of absent */
static void with_paging(uint32_t absent) {
        uint32_t c;

        paging = 1;
        wr32(PAGE_DIR, PAGE_TABLE | 7);
        for (c = 0; c < 1024; c++)
                wr32(PAGE_TABLE + c * 4, (c << 12) | (c == absent >> 12 ? 6 : 7));
}

/* The code that loads the tables and goes to the starting ring; run it all */
static void go(void) {
        int data = start_ring == 3 ? DS3 : start_ring == 1 ? DS1 : DS0, c;

        put(2, 0xeb, 0xfe);
        code_pos = TEST_PROGRAM_ENTRY;
        put(3, 0x0f, 0x01, 0x15); /* lgdt */
        put32(TEST_PROGRAM_ENTRY + 0x200);
        put(3, 0x0f, 0x01, 0x1d); /* lidt */
        put32(TEST_PROGRAM_ENTRY + 0x208);
        wr16(TEST_PROGRAM_ENTRY + 0x200, gdt_limit);
        wr32(TEST_PROGRAM_ENTRY + 0x202, GDT);
        wr16(TEST_PROGRAM_ENTRY + 0x208, idt_limit);
        wr32(TEST_PROGRAM_ENTRY + 0x20a, IDT);
        mov_eax(SEL_LDT);
        put(3, 0x0f, 0x00, 0xd0); /* lldt %ax */
        mov_eax(SEL_A);
        put(3, 0x0f, 0x00, 0xd8); /* ltr %ax */
        if (paging) {
                mov_eax(PAGE_DIR);
                put(3, 0x0f, 0x22, 0xd8);       /* movl %eax, %cr3 */
                put(3, 0x0f, 0x20, 0xc0);       /* movl %cr0, %eax */
                put(1, 0x0d);                   /* orl $0x80000000, %eax */
                put32(0x80000000);
                put(3, 0x0f, 0x22, 0xc0);       /* movl %eax, %cr0 */
                put(2, 0xeb, 0x00);
        }
        put(1, 0xbc); /* movl $STACK_R0, %esp */
        put32(STACK_R0);
        if (start_ring == V86) {
                push(0x5400); /* GS, FS, DS, ES */
                push(0x5300);
                push(0x5200);
                push(0x5100);
        }
        if (start_ring) {
                push(start_ss);
                push(start_esp);
        }
        push(start_eflags);
        push(start_cs);
        push(start_eip);
        mov_eax(data);
        put(2, 0x8e, 0xd8); /* DS, ES, FS, GS */
        put(2, 0x8e, 0xc0);
        put(2, 0x8e, 0xe0);
        put(2, 0x8e, 0xe8);
        put(1, IRETD);
        if (!start_ring)
                start_esp = STACK_R0;
        for (c = 0; c < 3; c++) {
                timer_target = (uint32_t)tsc + 20000; /* the interpreter runs until a timer is due */
                cycles = 0;
                run_exec(20000);
        }
}

/* ---- What it should have come to ---- */

/* At the JMP . at address (CS's base and all) with these CS, SS and ESP */
static void at(uint32_t address, int code, int stack, uint32_t esp) {
        if (cs + cpu_state.pc != address)
                bad("the CPU is at %04x:%08x (linear %x), should be at linear %x", CS, cpu_state.pc, cs + cpu_state.pc,
                    address);
        EQ("CS", CS, code);
        EQ("SS", SS, stack);
        EQ("ESP", ESP, esp);
        if (!(cpu_state.eflags & 2)) /* not in V86 mode */
                EQ("CPL", CPL, code & 3);
}

/* In the handler of vector vec (at ring 0, through a 386 interrupt gate),
   raised by the instruction at eip in the starting ring; error is the error
   code, or -1 for a vector without one. */
static void fault_esp(int vec, int error, uint32_t eip, uint32_t esp) {
        uint32_t sp = start_ring ? ESP0 - 20 : esp - 12, frame;
        int linear_cs = start_ring == V86 ? start_cs << 4 : 0;

        if (start_ring == V86)
                sp -= 16;
        if (error >= 0)
                sp -= 4;
        at(HANDLERS + vec * 16, CS0, DS0, sp);
        if (case_failed)
                return;
        frame = sp;
        if (error >= 0) {
                EQ("the error code", rd32(frame), error);
                frame += 4;
        }
        EQ("the saved EIP", rd32(frame) + linear_cs, eip);
        EQ("the saved CS", rd16(frame + 4), start_cs);
        if (start_ring) {
                EQ("the saved ESP", rd32(frame + 12), esp);
                EQ("the saved SS", rd16(frame + 16), start_ss);
        }
}
static void fault(int vec, int error, uint32_t eip) { fault_esp(vec, error, eip, start_esp); }

enum { DF = 8, TS = 10, NP = 11, SF = 12, GP = 13, PF = 14 };

/* ---- Segment registers ---- */

static void segment_loads(void) {
        static const struct {
                const char *name;
                int ring, access, vec;
        } data[] = {
                {"DS, writable data", 0, P | T_DATA, 0},
                {"DS, read-only data at ring 3", 3, P | DPL_(3) | T_RODATA, 0},
                {"DS, readable code", 0, P | T_CODE, 0},
                {"DS, conforming code of ring 0 at ring 3", 3, P | T_CONF, 0},
                {"DS, data of ring 0 at ring 3", 3, P | T_DATA, GP},
                {"DS, code of ring 0 at ring 3", 3, P | T_CODE, GP},
                {"DS, code that cannot be read", 0, P | T_EXEC_ONLY, GP},
                {"DS, a TSS", 0, P | T_TSS32, GP},
                {"DS, data not present", 0, T_DATA, NP},
        }, stack[] = {
                {"SS, writable data", 0, P | T_DATA, 0},
                {"SS, data of ring 3 at ring 0", 0, P | DPL_(3) | T_DATA, GP},
                {"SS, read-only data", 0, P | T_RODATA, GP},
                {"SS, code", 0, P | T_CODE, GP},
                {"SS, data not present", 0, T_DATA, SF},
        };
        uint32_t i;
        size_t c;

        for (c = 0; c < sizeof(data) / sizeof(data[0]); c++) {
                begin(data[c].name, data[c].ring, 0);
                flat(X, data[c].access);
                i = load_seg(TO_DS, X | data[c].ring);
                go();
                if (data[c].vec)
                        fault(data[c].vec, X, i);
                else {
                        at(i + 2, start_cs, start_ss, start_esp);
                        EQ("DS", DS, X | data[c].ring);
                        EQ("the descriptor's access byte", rd8(desc_addr(X) + 5), data[c].access | 1);
                }
        }
        for (c = 0; c < sizeof(stack) / sizeof(stack[0]); c++) {
                begin(stack[c].name, stack[c].ring, 0);
                flat(X, stack[c].access);
                i = load_seg(TO_SS, X);
                go();
                if (stack[c].vec)
                        fault(stack[c].vec, X, i);
                else
                        at(i + 2, CS0, X, start_esp);
        }

        begin("SS, null", 0, 0);
        i = load_seg(TO_SS, 0);
        go();
        fault(GP, 0, i);

        begin("SS, with another RPL", 0, 0);
        i = load_seg(TO_SS, DS0 | 1);
        go();
        fault(GP, DS0, i);

        begin("DS, past the GDT", 0, 0);
        i = load_seg(TO_DS, BEYOND | 3);
        go();
        fault(GP, BEYOND, i);

        begin("DS, past the LDT", 0, 0);
        i = load_seg(TO_DS, LDT_BEYOND);
        go();
        fault(GP, LDT_BEYOND, i);

        begin("DS, in the LDT", 3, 0);
        i = load_seg(TO_DS, LDT_X | 3);
        go();
        at(i + 2, CS3, DS3, start_esp);
        EQ("DS", DS, LDT_X | 3);

        begin("DS, null, and an access through it", 3, 0);
        load_seg(TO_DS, 0);
        i = here();
        put(1, 0xa1); /* movl 0x1000, %eax */
        put32(0x1000);
        go();
        fault(GP, 0, i);

        /* An operand in a register is in no segment */
        static const struct {
                const char *name;
                int n, code[8];
        } in_register[] = {
                {"DS, null, and movb $1, %bl", 3, {0xc6, 0xc3, 1}},
                {"DS, null, and movw $1, %bx", 5, {0x66, 0xc7, 0xc3, 1, 0}},
                {"DS, null, and movl $1, %ebx", 6, {0xc7, 0xc3, 1, 0, 0, 0}},
                {"DS, null, and bt %cx, %bx", 4, {0x66, 0x0f, 0xa3, 0xcb}},
                {"DS, null, and bt %ecx, %ebx", 3, {0x0f, 0xa3, 0xcb}},
                {"DS, null, and cmpxchg %cl, %bl", 3, {0x0f, 0xb0, 0xcb}},
                {"DS, null, and cmpxchg %cx, %bx", 4, {0x66, 0x0f, 0xb1, 0xcb}},
                {"DS, null, and cmpxchg %ecx, %ebx", 3, {0x0f, 0xb1, 0xcb}},
                {"DS, null, and xadd %cl, %bl", 3, {0x0f, 0xc0, 0xcb}},
                {"DS, null, and xadd %cx, %bx", 4, {0x66, 0x0f, 0xc1, 0xcb}},
                {"DS, null, and xadd %ecx, %ebx", 3, {0x0f, 0xc1, 0xcb}},
        };
        unsigned r;
        int a16, k;

        for (r = 0; r < sizeof(in_register) / sizeof(in_register[0]); r++) {
                for (a16 = 0; a16 < 2; a16++) { /* with 16-bit addresses too */
                        begin(in_register[r].name, 3, 0);
                        load_seg(TO_DS, 0);
                        if (a16)
                                put(1, 0x67);
                        for (k = 0; k < in_register[r].n; k++)
                                put(1, in_register[r].code[k]);
                        i = here();
                        go();
                        at(i, CS3, DS3, start_esp);
                }
        }

        begin("DS, null with RPL 3 keeps its value", 3, 0);
        i = load_seg(TO_DS, 3);
        go();
        at(i + 2, CS3, DS3, start_esp);
        EQ("DS", DS, 3);
}

/* ---- LLDT, LTR, LAR and LSL ---- */

static uint32_t op0f00(int modrm, int sel) {
        uint32_t i;

        mov_eax(sel);
        i = here();
        put(3, 0x0f, 0x00, modrm);
        return i;
}
#define LLDT_AX 0xd0
#define LTR_AX 0xd8

static void system_registers(void) {
        /* the type, and whether LAR and LSL take it */
        static const uint8_t types[16][2] = {{0, 0}, {1, 1}, {1, 1}, {1, 1}, {1, 0}, {1, 0}, {0, 0}, {0, 0},
                                             {0, 0}, {1, 1}, {0, 0}, {1, 1}, {1, 0}, {0, 0}, {0, 0}, {0, 0}};
        char name[64];
        uint32_t i;
        int type, op;

        begin("LLDT, null", 0, 0);
        i = op0f00(LLDT_AX, 0);
        go();
        at(i + 3, CS0, DS0, start_esp);

        begin("LLDT, null, and a selector in it", 0, 0);
        op0f00(LLDT_AX, 0);
        i = load_seg(TO_DS, LDT_X);
        go();
        fault(GP, LDT_X, i);

        begin("LLDT, not an LDT", 0, 0);
        i = op0f00(LLDT_AX, DS0);
        go();
        fault(GP, DS0, i);

        begin("LLDT, not present", 0, 0);
        desc(X, LDT, LDT_LIMIT, T_LDT, 0);
        i = op0f00(LLDT_AX, X);
        go();
        fault(NP, X, i);

        begin("LLDT, past the GDT", 0, 0);
        i = op0f00(LLDT_AX, BEYOND);
        go();
        fault(GP, BEYOND, i);

        begin("LLDT, at ring 3", 3, 0);
        i = op0f00(LLDT_AX, SEL_LDT);
        go();
        fault(GP, 0, i);

        begin("LTR", 0, 0);
        i = op0f00(LTR_AX, SEL_B);
        go();
        at(i + 3, CS0, DS0, start_esp);
        EQ("TR", tr.seg, SEL_B);
        EQ("the TSS's access byte", rd8(desc_addr(SEL_B) + 5), P | T_TSS32 | BUSY);

        begin("LTR, null", 0, 0);
        i = op0f00(LTR_AX, 0);
        go();
        fault(GP, 0, i);

        begin("LTR, busy", 0, 0);
        i = op0f00(LTR_AX, SEL_A);
        go();
        fault(GP, SEL_A, i);

        begin("LTR, not a TSS", 0, 0);
        i = op0f00(LTR_AX, DS0);
        go();
        fault(GP, DS0, i);

        begin("LTR, not present", 0, 0);
        desc(X, TSS_B, 0x67, T_TSS32, 0);
        i = op0f00(LTR_AX, X);
        go();
        fault(NP, X, i);

        begin("LTR, in the LDT", 0, 0);
        desc(LDT_X, TSS_B, 0x67, P | T_TSS32, 0);
        i = op0f00(LTR_AX, LDT_X);
        go();
        fault(GP, LDT_X, i);

        for (op = 0; op < 2; op++) {
                for (type = 0; type < 16; type++) {
                        snprintf(name, sizeof(name), "%s, system descriptor of type %x", op ? "LSL" : "LAR", type);
                        begin(name, 0, 0);
                        desc(X, 0, 0x1234, P | type, 0);
                        put(2, 0x31, 0xc9); /* xorl %ecx, %ecx */
                        mov_eax(X);
                        i = here();
                        put(3, 0x0f, op ? 0x03 : 0x02, 0xc8); /* lar/lsl %eax, %ecx */
                        go();
                        at(i + 3, CS0, DS0, start_esp);
                        flags_rebuild();
                        EQ("ZF", (cpu_state.flags & Z_FLAG) ? 1 : 0, types[type][op]);
                        EQ("the result", ECX, !types[type][op] ? 0 : op ? 0x1234 : (P | type) << 8);
                }
        }
}

/* ---- JMP and CALL ---- */

/* The return address a far CALL left at ESP (32-bit) */
static void return_address(uint32_t next) {
        EQ("the return EIP", rd32(ESP), next);
        EQ("the return CS", rd16(ESP + 4), start_cs);
}

static void jumps_and_calls(void) {
        /* a far JMP and a far CALL straight to a descriptor */
        static const struct {
                const char *name;
                int ring, sel, access, vec, to;
        } direct[] = {
                {"code of the same ring", 0, X, P | T_CODE, 0, X},
                {"code of ring 3 at ring 3, RPL 0", 3, X, P | DPL_(3) | T_CODE, 0, X | 3},
                {"conforming code of ring 0 at ring 3", 3, X, P | T_CONF, 0, X | 3},
                {"code of ring 0 at ring 3", 3, X, P | T_CODE, GP, 0},
                {"code of ring 3 at ring 0", 0, X, P | DPL_(3) | T_CODE, GP, 0},
                {"conforming code of ring 3 at ring 0", 0, X, P | DPL_(3) | T_CONF, GP, 0},
                {"code with RPL above CPL", 0, X | 3, P | T_CODE, GP, 0},
                {"code not present", 0, X, T_CODE, NP, 0},
                {"data", 0, X, P | T_DATA, GP, 0},
                {"an LDT", 0, X, P | T_LDT, GP, 0},
                {"an interrupt gate", 0, X, P | T_INTG, GP, 0},
        };
        /* the same through a call gate (at Y) to code (at X) */
        static const struct {
                const char *name;
                int ring, gate, code, jmp_vec, call_vec, error;
        } gates[] = {
                {"to the same ring", 0, P | T_CALLG, P | T_CODE, 0, 0, 0},
                {"to conforming code of ring 0 from ring 3", 3, P | DPL_(3) | T_CALLG, P | T_CONF, 0, 0, 0},
                {"to code of ring 3 from ring 0", 0, P | T_CALLG, P | DPL_(3) | T_CODE, GP, GP, X},
                {"to code of ring 0 from ring 3", 3, P | DPL_(3) | T_CALLG, P | T_CODE, GP, 0, X},
                {"of ring 0 used at ring 3", 3, P | T_CALLG, P | T_CODE, GP, GP, Y},
                {"not present", 0, T_CALLG, P | T_CODE, NP, NP, Y},
                {"to code not present", 0, P | T_CALLG, T_CODE, NP, NP, X},
                {"to data", 0, P | T_CALLG, P | T_DATA, GP, GP, X},
        };
        static const struct {
                const char *name;
                int sel, access, vec, error;
        } stacks[] = {
                {"null", 0, 0, TS, 0},
                {"past the GDT", BEYOND | 1, 0, TS, BEYOND},
                {"past the LDT", LDT_BEYOND | 1, 0, TS, LDT_BEYOND},
                {"with another RPL", X, P | DPL_(1) | T_DATA, TS, X},
                {"of another ring", X | 1, P | DPL_(3) | T_DATA, TS, X},
                {"read-only", X | 1, P | DPL_(1) | T_RODATA, TS, X},
                {"not present", X | 1, DPL_(1) | T_DATA, SF, X},
        };
        char name[96];
        uint32_t i;
        size_t c;
        int call;

        for (call = 0; call < 2; call++) {
                const char *op = call ? "CALL" : "JMP";

                for (c = 0; c < sizeof(direct) / sizeof(direct[0]); c++) {
                        snprintf(name, sizeof(name), "%s to %s", op, direct[c].name);
                        begin(name, direct[c].ring, 0);
                        flat(X, direct[c].access);
                        i = far_op(call ? 0x9a : 0xea, direct[c].sel, TARGET);
                        go();
                        if (direct[c].vec) {
                                fault(direct[c].vec, X, i);
                                continue;
                        }
                        at(TARGET, direct[c].to, start_ss, start_esp - (call ? 8 : 0));
                        EQ("the descriptor's access byte", rd8(desc_addr(X) + 5), direct[c].access | 1);
                        if (call)
                                return_address(i + 7);
                }
                snprintf(name, sizeof(name), "%s to a null selector", op);
                begin(name, 0, 0);
                i = far_op(call ? 0x9a : 0xea, 0, TARGET);
                go();
                fault(GP, 0, i);

                snprintf(name, sizeof(name), "%s past the GDT", op);
                begin(name, 0, 0);
                i = far_op(call ? 0x9a : 0xea, BEYOND, TARGET);
                go();
                fault(GP, BEYOND, i);

                for (c = 0; c < sizeof(gates) / sizeof(gates[0]); c++) {
                        int vec = call ? gates[c].call_vec : gates[c].jmp_vec;

                        snprintf(name, sizeof(name), "%s through a call gate %s", op, gates[c].name);
                        begin(name, gates[c].ring, 0);
                        flat(X, gates[c].code);
                        gate(Y, X, TARGET, gates[c].gate, 0);
                        i = far_op(call ? 0x9a : 0xea, Y | gates[c].ring, 0x12345678);
                        go();
                        if (vec)
                                fault(vec, gates[c].error, i);
                        else if (call && gates[c].ring == 3 && !(gates[c].code & 4)) {
                                at(TARGET, X, DS0, ESP0 - 16);
                                return_address(i + 7);
                                EQ("the caller's ESP", rd32(ESP + 8), start_esp);
                                EQ("the caller's SS", rd16(ESP + 12), start_ss);
                        } else {
                                at(TARGET, X | gates[c].ring, start_ss, start_esp - (call ? 8 : 0));
                                if (call)
                                        return_address(i + 7);
                        }
                }
        }

        begin("CALL through a call gate with 3 parameters", 3, 0);
        gate(Y, CS0, TARGET, P | DPL_(3) | T_CALLG, 3);
        push(0x11111111);
        push(0x22222222);
        push(0x33333333);
        i = call_far(Y | 3, 0);
        go();
        at(TARGET, CS0, DS0, ESP0 - 28);
        return_address(i + 7);
        EQ("parameter 1", rd32(ESP + 8), 0x33333333);
        EQ("parameter 2", rd32(ESP + 12), 0x22222222);
        EQ("parameter 3", rd32(ESP + 16), 0x11111111);
        EQ("the caller's ESP", rd32(ESP + 20), start_esp - 12);
        EQ("the caller's SS", rd16(ESP + 24), DS3);

        begin("CALL through a 286 call gate with 2 parameters", 3, 0);
        gate(Y, CS0, TARGET - 0x30000, P | DPL_(3) | T_CALLG16, 2);
        halt_at(TARGET - 0x30000);
        push(0x22221111);
        i = call_far(Y | 3, 0);
        go();
        at(TARGET - 0x30000, CS0, DS0, ESP0 - 12);
        EQ("the return IP", rd16(ESP), (i + 7) & 0xffff);
        EQ("the return CS", rd16(ESP + 2), CS3);
        EQ("parameter 1", rd16(ESP + 4), 0x1111);
        EQ("parameter 2", rd16(ESP + 6), 0x2222);
        EQ("the caller's SP", rd16(ESP + 8), (start_esp - 4) & 0xffff);
        EQ("the caller's SS", rd16(ESP + 10), DS3);

        for (c = 0; c < sizeof(stacks) / sizeof(stacks[0]); c++) {
                snprintf(name, sizeof(name), "CALL to ring 1, its stack segment %s", stacks[c].name);
                begin(name, 3, 0);
                flat(X, stacks[c].access);
                wr32(TSS_A + 0x10, stacks[c].sel);
                gate(Y, CS1, TARGET, P | DPL_(3) | T_CALLG, 0);
                i = call_far(Y | 3, 0);
                go();
                fault(stacks[c].vec, stacks[c].error, i);
        }

        /* the ring 1 stack is on a page that is not there: the handler finds
           the CALL not run at all */
        begin("CALL to ring 1, page fault on its stack", 3, 0);
        with_paging(ESP1 - 4);
        gate(Y, CS1, TARGET, P | DPL_(3) | T_CALLG, 0);
        i = call_far(Y | 3, 0);
        go();
        fault(PF, 2, i);
        EQ("CR2", cr2, ESP1 - 4);
}

/* ---- RETF and IRETD ---- */

static void returns(void) {
        static const struct {
                const char *name;
                int sel, access, vec, error;
        } stacks[] = {
                {"null", 0, 0, GP, 0},
                {"past the GDT", BEYOND | 3, 0, GP, BEYOND},
                {"with another RPL", X, P | DPL_(3) | T_DATA, GP, X},
                {"of another ring", X | 3, P | T_DATA, GP, X},
                {"read-only", X | 3, P | DPL_(3) | T_RODATA, GP, X},
                {"not present", X | 3, DPL_(3) | T_DATA, SF, X},
        }, codes[] = {
                {"to a null selector", 0, 0, GP, 0},
                {"past the GDT", BEYOND, 0, GP, BEYOND},
                {"past the LDT", LDT_BEYOND, 0, GP, LDT_BEYOND},
                {"to data", X, P | T_DATA, GP, X},
                {"to code not present", X, T_CODE, NP, X},
                {"to code of ring 1 with RPL 0", X, P | DPL_(1) | T_CODE, GP, X},
        };
        char name[96];
        uint32_t i;
        size_t c;
        int iret;

        for (iret = 0; iret < 2; iret++) {
                const char *op = iret ? "IRETD" : "RETF";
                uint32_t size = iret ? 12 : 8;

                snprintf(name, sizeof(name), "%s to ring 3", op);
                begin(name, 0, 0);
                push(DS3);
                push(STACK_R3);
                if (iret)
                        push(2);
                push(CS3);
                push(TARGET);
                load_seg(TO_ES, DS3);
                op1(iret ? IRETD : RETF);
                go();
                at(TARGET, CS3, DS3, STACK_R3);
                EQ("DS (of ring 0, not for ring 3)", DS, 0);
                EQ("ES (of ring 3)", ES, DS3);

                snprintf(name, sizeof(name), "%s to a more privileged ring", op);
                begin(name, 3, 0);
                if (iret)
                        push(2);
                push(CS0);
                push(TARGET);
                i = op1(iret ? IRETD : RETF);
                go();
                fault_esp(GP, CS0, i, start_esp - size);

                for (c = 0; c < sizeof(codes) / sizeof(codes[0]); c++) {
                        snprintf(name, sizeof(name), "%s %s", op, codes[c].name);
                        begin(name, 0, 0);
                        flat(X, codes[c].access);
                        if (iret)
                                push(2);
                        push(codes[c].sel);
                        push(TARGET);
                        i = op1(iret ? IRETD : RETF);
                        go();
                        fault_esp(codes[c].vec, codes[c].error, i, start_esp - size);
                }
                for (c = 0; c < sizeof(stacks) / sizeof(stacks[0]); c++) {
                        snprintf(name, sizeof(name), "%s to ring 3, its stack segment %s", op, stacks[c].name);
                        begin(name, 0, 0);
                        flat(X, stacks[c].access);
                        push(stacks[c].sel);
                        push(STACK_R3);
                        if (iret)
                                push(2);
                        push(CS3);
                        push(TARGET);
                        i = op1(iret ? IRETD : RETF);
                        go();
                        fault_esp(stacks[c].vec, stacks[c].error, i, start_esp - size - 8);
                }
        }

        begin("RETF 8 to ring 3", 1, 0);
        push(DS3);
        push(STACK_R3 - 0x100);
        push(0);
        push(0);
        push(CS3);
        push(TARGET);
        put(3, 0xca, 8, 0);
        go();
        at(TARGET, CS3, DS3, STACK_R3 - 0x100 + 8);

        begin("IRETD at ring 3 does not change IF or IOPL", 3, 0);
        push(0x3203);
        push(CS3);
        push(TARGET);
        put(1, IRETD);
        go();
        at(TARGET, CS3, DS3, start_esp);
        flags_rebuild();
        EQ("FLAGS", cpu_state.flags, 3);

        /* EFLAGS.VM comes back only at ring 0 */
        begin("IRETD at ring 3 with VM set in the image", 3, 0);
        for (c = 0; c < 6; c++)
                push(DS3);
        push(EFL_VM | 2);
        push(CS3);
        push(TARGET);
        put(1, IRETD);
        go();
        at(TARGET, CS3, DS3, start_esp - 24);
        EQ("EFLAGS.VM", cpu_state.eflags & 2, 0);

        begin("IRETD to virtual 8086 mode", 0, 0);
        push(0x5400);
        push(0x5300);
        push(0x5200);
        push(0x5100);
        push(0x5000);
        push(0x6000);
        push(EFL_VM | 2);
        push(TARGET >> 4);
        push(0);
        put(1, IRETD);
        go();
        at(TARGET, TARGET >> 4, 0x5000, 0x6000);
        EQ("EFLAGS.VM", cpu_state.eflags & 2, 2);
        EQ("CPL", CPL, 3);
        EQ("DS", DS, 0x5200);
        EQ("ES", ES, 0x5100);
        EQ("DS's base", cpu_state.seg_ds.base, 0x52000);
}

/* ---- Interrupts and exceptions ---- */

static void interrupts(void) {
        /* INT 40h; the gate, the code it goes to (at X), the vector and its
           error code (none: the handler runs) */
        static const struct {
                const char *name;
                int ring, gate, code, vec, error;
        } ints[] = {
                {"to the same ring", 0, P | T_INTG, P | T_CODE, 0, 0},
                {"to conforming code from ring 3", 3, P | DPL_(3) | T_INTG, P | T_CONF, 0, 0},
                {"gate of ring 0 at ring 3", 3, P | T_INTG, P | T_CODE, GP, VEC * 8 + 2},
                {"gate not present", 0, T_INTG, P | T_CODE, NP, VEC * 8 + 2},
                {"task gate not present", 0, T_TASKG, P | T_CODE, NP, VEC * 8 + 2},
                {"a call gate", 0, P | T_CALLG, P | T_CODE, GP, VEC * 8 + 2},
                {"an empty gate", 0, 0, P | T_CODE, GP, VEC * 8 + 2},
                {"to data", 0, P | T_INTG, P | T_DATA, GP, X},
                {"to code not present", 0, P | T_INTG, T_CODE, NP, X},
                {"to code of ring 3 from ring 0", 0, P | T_INTG, P | DPL_(3) | T_CODE, GP, X},
        };
        static const struct {
                const char *name;
                int sel, access, vec, error;
        } stacks[] = {
                {"null", 0, 0, TS, 0},
                {"past the GDT", BEYOND | 1, 0, TS, BEYOND},
                {"with another RPL", X, P | DPL_(1) | T_DATA, TS, X},
                {"of another ring", X | 1, P | DPL_(3) | T_DATA, TS, X},
                {"read-only", X | 1, P | DPL_(1) | T_RODATA, TS, X},
                {"not present", X | 1, DPL_(1) | T_DATA, SF, X},
        };
        char name[96];
        uint32_t i;
        size_t c;

        for (c = 0; c < sizeof(ints) / sizeof(ints[0]); c++) {
                snprintf(name, sizeof(name), "INT, %s", ints[c].name);
                begin(name, ints[c].ring, 0);
                flat(X, ints[c].code);
                idt_gate(VEC, X, TARGET, ints[c].gate);
                i = int_n(VEC);
                go();
                if (ints[c].vec) {
                        fault(ints[c].vec, ints[c].error, i);
                        continue;
                }
                at(TARGET, X | ints[c].ring, start_ss, start_esp - 12);
                return_address(i + 2);
        }

        begin("INT, past the IDT", 0, 0);
        idt_limit = VEC * 8 - 1;
        i = int_n(VEC);
        go();
        fault(GP, VEC * 8 + 2, i);

        begin("INT, interrupt gate to ring 0", 3, 0x3200);
        i = int_n(VEC);
        go();
        fault(VEC, -1, i + 2);
        EQ("the saved EFLAGS", rd32(ESP + 8), 0x3202);
        flags_rebuild();
        EQ("FLAGS", cpu_state.flags, 0x3002);

        begin("INT, trap gate to ring 0 with NT set", 3, 0x3200 | EFL_NT);
        idt_gate(VEC, CS0, HANDLERS + VEC * 16, P | DPL_(3) | T_TRAPG);
        i = int_n(VEC);
        go();
        fault(VEC, -1, i + 2);
        flags_rebuild();
        EQ("FLAGS (IF stays, NT goes)", cpu_state.flags, 0x3202);

        begin("INT, 286 gate to ring 0", 3, 0);
        idt_gate(VEC, CS0, 0x4000, P | DPL_(3) | T_INTG16);
        halt_at(0x4000);
        i = int_n(VEC);
        go();
        at(0x4000, CS0, DS0, ESP0 - 10);
        EQ("the saved IP", rd16(ESP), (i + 2) & 0xffff);
        EQ("the saved CS", rd16(ESP + 2), CS3);
        EQ("the saved SP", rd16(ESP + 6), start_esp & 0xffff);
        EQ("the saved SS", rd16(ESP + 8), DS3);

        for (c = 0; c < sizeof(stacks) / sizeof(stacks[0]); c++) {
                snprintf(name, sizeof(name), "INT to ring 1, its stack segment %s", stacks[c].name);
                begin(name, 3, 0);
                flat(X, stacks[c].access);
                wr32(TSS_A + 0x10, stacks[c].sel);
                idt_gate(VEC, CS1, TARGET, P | DPL_(3) | T_INTG);
                i = int_n(VEC);
                go();
                fault(stacks[c].vec, stacks[c].error, i);
        }

        begin("INT to ring 1, page fault on its stack", 3, 0);
        with_paging(ESP1 - 4);
        idt_gate(VEC, CS1, TARGET, P | DPL_(3) | T_INTG);
        i = int_n(VEC);
        go();
        fault(PF, 2, i);
        EQ("CPL checks turned off", cpl_override, 0);

        begin("UD2, an exception without an error code", 3, 0);
        i = here();
        put(2, 0x0f, 0x0b);
        go();
        fault(6, -1, i);

        /* the fault while delivering an exception has EXT (bit 0) set */
        begin("UD2, its gate not present", 0, 0);
        idt_gate(6, CS0, HANDLERS + 6 * 16, T_INTG);
        i = here();
        put(2, 0x0f, 0x0b);
        go();
        fault(NP, 6 * 8 + 2 + 1, i);

        begin("a double fault pushes an error code of 0", 0, 0);
        idt_gate(GP, CS0, HANDLERS + GP * 16, T_INTG);
        i = load_seg(TO_DS, BEYOND);
        go();
        fault(DF, 0, i);

        /* a page fault while delivering a #GP is not a double fault */
        begin("a page fault while a #GP is delivered", 3, 0);
        with_paging(ESP1 - 4);
        idt_gate(GP, CS1, TARGET, P | T_INTG);
        i = load_seg(TO_DS, BEYOND);
        go();
        fault(PF, 2, i);
}

static void v86(void) {
        static const struct {
                const char *name;
                int op, vec;
        } ops[] = {{"INT3", 0xcc, 3}, {"INTO", 0xce, 4}};
        uint32_t i;
        size_t c;
        int iopl;

        /* INT3 and INTO do not look at IOPL; INT n does */
        for (iopl = 0; iopl < 4; iopl += 3) {
                for (c = 0; c < 2; c++) {
                        char name[64];

                        snprintf(name, sizeof(name), "V86 mode: %s with IOPL %d", ops[c].name, iopl);
                        begin(name, V86, (iopl << 12) | V_FLAG);
                        i = op1(ops[c].op);
                        go();
                        fault(ops[c].vec, -1, i + 1);
                        EQ("DS", DS, 0);
                        EQ("the saved ES", rd16(ESP + 20), 0x5100);
                        EQ("the saved DS", rd16(ESP + 24), 0x5200);
                        EQ("the saved FS", rd16(ESP + 28), 0x5300);
                        EQ("the saved GS", rd16(ESP + 32), 0x5400);
                        EQ("EFLAGS.VM", cpu_state.eflags & 2, 0);
                }
        }
        begin("V86 mode: INT with IOPL 0", V86, 0);
        i = int_n(VEC);
        go();
        fault(GP, 0, i);

        begin("V86 mode: INT with IOPL 3", V86, 0x3000);
        i = int_n(VEC);
        go();
        fault(VEC, -1, i + 2);

        begin("V86 mode: INT to code of ring 3", V86, 0x3000);
        idt_gate(VEC, CS3, TARGET, P | DPL_(3) | T_INTG);
        i = int_n(VEC);
        go();
        fault(GP, CS3 & ~3, i);

        begin("V86 mode: INT to code of ring 1", V86, 0x3000);
        idt_gate(VEC, CS1, TARGET, P | DPL_(3) | T_INTG);
        i = int_n(VEC);
        go();
        fault(GP, CS1 & ~3, i);

        begin("V86 mode: INT to conforming code", V86, 0x3000);
        idt_gate(VEC, CONF0, TARGET, P | DPL_(3) | T_INTG);
        i = int_n(VEC);
        go();
        fault(GP, CONF0, i);
}

/* ---- Paging ---- */

/* What the cases touch: linear LIN and the page after it, which the second
   entry of the page directory maps to the page at FRAME and the next one. */
#define PAGE_TABLE2 0x62000
#define FRAME 0x64000
#define LIN 0x400000
#define PTE1 (PAGE_TABLE2)
#define PTE2 (PAGE_TABLE2 + 4)
#define PDE1 (PAGE_DIR + 4)
#define PRESENT 1
#define WRITE 2
#define USER 4
#define ACCESSED 0x20
#define DIRTY 0x40
#define ALL (PRESENT | WRITE | USER)
#define RING0_ONLY (PRESENT | WRITE)
#define READ_ONLY (PRESENT | USER)

static void map_pages(int pde, int pte1, int pte2) {
        with_paging(0xffffffff);
        wr32(PDE1, PAGE_TABLE2 | pde);
        wr32(PTE1, FRAME | pte1);
        wr32(PTE2, (FRAME + 0x1000) | pte2);
}
static void mov_ebx(uint32_t v) {
        put(1, 0xbb);
        put32(v);
}
static void mov_ecx(uint32_t v) {
        put(1, 0xb9);
        put32(v);
}
static void set_wp(void) { /* CR0.WP, at ring 0 */
        put(3, 0x0f, 0x20, 0xc0); /* movl %cr0, %eax */
        put(1, 0x0d);             /* orl $0x10000, %eax */
        put32(0x10000);
        put(3, 0x0f, 0x22, 0xc0); /* movl %eax, %cr0 */
}

static void paged_memory(void) {
        /* An instruction on the doubleword at EBX, LIN + offset, with EAX =
           11223344h. Access rights: 80386 manual 6.4 and SDM volume 3, 4.6;
           accessed and dirty bits: 80386 manual 5.2.4.3; error code and CR2:
           9.8.14 there. Every access of ring 3 is a user's (4 in the code).
           The W/R bit of an instruction that reads what it is to write is
           not checked: it depends on the CPU. */
        static const struct {
                const char *name;
                int op[3], length, ring, wp, pde, pte1, pte2, offset, error;
                uint32_t address;
                int a1, a2; /* the bits set in the entries of the first and the second page (-1: not checked) */
        } t[] = {
#define LOAD {0x8b, 0x03}, 2
#define STORE {0x89, 0x03}, 2
#define ADD_TO {0x01, 0x03}, 2
#define PUSH_IT {0xff, 0x33}, 2
#define XCHG_IT {0x87, 0x03}, 2
#define CMP_IT {0x39, 0x03}, 2
#define A ACCESSED
#define AD (ACCESSED | DIRTY)
                {"a read", LOAD, 0, 0, ALL, ALL, ALL, 0x10, -1, 0, A, 0},
                {"a write", STORE, 0, 0, ALL, ALL, ALL, 0x10, -1, 0, AD, 0},
                {"a read at ring 3", LOAD, 3, 0, ALL, ALL, ALL, 0x10, -1, 0, A, 0},
                {"a write at ring 3", STORE, 3, 0, ALL, ALL, ALL, 0x10, -1, 0, AD, 0},
                {"ADD to memory", ADD_TO, 3, 0, ALL, ALL, ALL, 0x10, -1, 0, AD, 0},
                {"XCHG with memory", XCHG_IT, 3, 0, ALL, ALL, ALL, 0x10, -1, 0, AD, 0},
                {"CMP with memory", CMP_IT, 3, 0, ALL, ALL, ALL, 0x10, -1, 0, A, 0},
                {"PUSH from memory", PUSH_IT, 3, 0, ALL, ALL, ALL, 0x10, -1, 0, A, 0},
                {"a read across two pages", LOAD, 3, 0, ALL, ALL, ALL, 0xffe, -1, 0, A, A},
                {"a write across two pages", STORE, 3, 0, ALL, ALL, ALL, 0xffe, -1, 0, AD, AD},
                {"a read, no page", LOAD, 0, 0, ALL, 0, ALL, 0x10, 0, 0x10, 0, 0},
                {"a write, no page", STORE, 0, 0, ALL, 0, ALL, 0x10, 2, 0x10, 0, 0},
                {"a read at ring 3, no page", LOAD, 3, 0, ALL, WRITE | USER, ALL, 0x10, 4, 0x10, 0, 0},
                {"a write at ring 3, no page", STORE, 3, 0, ALL, WRITE | USER, ALL, 0x10, 6, 0x10, 0, 0},
                {"a read, no page table", LOAD, 0, 0, 0, ALL, ALL, 0x10, 0, 0x10, 0, 0},
                {"a write at ring 3, no page table", STORE, 3, 0, WRITE | USER, ALL, ALL, 0x10, 6, 0x10, 0, 0},
                {"a write at ring 0 to a read-only page", STORE, 0, 0, ALL, READ_ONLY, ALL, 0x10, -1, 0, AD, 0},
                {"a write at ring 0 to a read-only page table", STORE, 0, 0, READ_ONLY, ALL, ALL, 0x10, -1, 0, AD, 0},
                {"a write to a read-only page with WP set", STORE, 0, 1, ALL, READ_ONLY, ALL, 0x10, 3, 0x10, 0, 0},
                {"a write to a read-only page table with WP set", STORE, 0, 1, READ_ONLY, ALL, ALL, 0x10, 3, 0x10, 0, 0},
                {"a read of a read-only page with WP set", LOAD, 0, 1, ALL, READ_ONLY, ALL, 0x10, -1, 0, A, 0},
                {"a write to ring 0's read-only page with WP set", STORE, 0, 1, ALL, PRESENT, ALL, 0x10, 3, 0x10, 0, 0},
                {"a write at ring 3 to a read-only page", STORE, 3, 0, ALL, READ_ONLY, ALL, 0x10, 7, 0x10, 0, 0},
                {"a write at ring 3 to a read-only page table", STORE, 3, 0, READ_ONLY, ALL, ALL, 0x10, 7, 0x10, 0, 0},
                {"a read at ring 3 of a read-only page", LOAD, 3, 0, ALL, READ_ONLY, ALL, 0x10, -1, 0, A, 0},
                {"a read at ring 3 of ring 0's page", LOAD, 3, 0, ALL, RING0_ONLY, ALL, 0x10, 5, 0x10, 0, 0},
                {"a write at ring 3 to ring 0's page", STORE, 3, 0, ALL, RING0_ONLY, ALL, 0x10, 7, 0x10, 0, 0},
                {"a read at ring 3, ring 0's page table", LOAD, 3, 0, RING0_ONLY, ALL, ALL, 0x10, 5, 0x10, 0, 0},
                {"a read at ring 1 of ring 0's page", LOAD, 1, 0, ALL, RING0_ONLY, ALL, 0x10, -1, 0, A, 0},
                {"a read across pages, the second not there", LOAD, 3, 0, ALL, ALL, 0, 0xffe, 4, 0x1000, -1, 0},
                {"a write across pages, the second not there", STORE, 3, 0, ALL, ALL, 0, 0xffe, 6, 0x1000, -1, 0},
                {"a write across pages, the second read-only", STORE, 3, 0, ALL, ALL, READ_ONLY, 0xffe, 7, 0x1000, -1, 0},
                {"a write across pages, the first not there", STORE, 3, 0, ALL, 0, ALL, 0xffe, 6, 0xffe, 0, 0},
                {"a read across pages, the first not there", LOAD, 3, 0, ALL, 0, ALL, 0xffe, 4, 0xffe, 0, 0},
                {"ADD to a read-only page", ADD_TO, 3, 0, ALL, READ_ONLY, ALL, 0x10, 7, 0x10, -1, 0},
                {"ADD to a page not there", ADD_TO, 3, 0, ALL, 0, ALL, 0x10, -2, 0x10, 0, 0},
                {"PUSH from a page not there", PUSH_IT, 3, 0, ALL, 0, ALL, 0x10, 4, 0x10, 0, 0},
#undef A
#undef AD
        };
        char name[96];
        uint32_t i;
        size_t c;

        for (c = 0; c < sizeof(t) / sizeof(t[0]); c++) {
                int k;

                snprintf(name, sizeof(name), "paging: %s", t[c].name);
                begin(name, t[c].ring, 0);
                map_pages(t[c].pde, t[c].pte1, t[c].pte2);
                memset(&ram[FRAME], 0xa5, 0x2000);
                if (t[c].wp)
                        set_wp();
                mov_eax(0x11223344);
                mov_ebx(LIN + t[c].offset);
                i = here();
                for (k = 0; k < t[c].length; k++)
                        put(1, t[c].op[k]);
                go();
                if (t[c].error == -1)
                        at(i + t[c].length, start_cs, start_ss, t[c].op[0] == 0xff ? start_esp - 4 : start_esp);
                else {
                        if (t[c].error == -2) {
                                fault(PF, rd32(ESP), i);
                                EQ("the error code but for W/R", rd32(ESP) & ~2, start_ring ? 4 : 0);
                        } else
                                fault(PF, t[c].error, i);
                        EQ("CR2", cr2, LIN + t[c].address);
                        EQ("EAX", EAX, 0x11223344);
                        EQ("the memory", rd32(FRAME + 0xffc), 0xa5a5a5a5);
                        EQ("the memory", rd32(FRAME + 0x1000), 0xa5a5a5a5);
                }
                if (t[c].a1 >= 0)
                        EQ("the first page's entry", rd32(PTE1), FRAME | t[c].pte1 | t[c].a1);
                EQ("the second page's entry", rd32(PTE2), (FRAME + 0x1000) | t[c].pte2 | t[c].a2);
                if (t[c].error == -1)
                        EQ("the page table's entry", rd32(PDE1) & ~DIRTY, PAGE_TABLE2 | t[c].pde | ACCESSED);
        }

        /* an instruction that faults leaves the registers as they were */
        begin("paging: POP to a page not there", 3, 0);
        map_pages(ALL, 0, 0);
        push(0x1234);
        mov_ebx(LIN);
        i = here();
        put(2, 0x8f, 0x03);
        go();
        fault_esp(PF, 6, i, start_esp - 4);

        begin("paging: CALL with its stack on a page not there", 3, 0);
        map_pages(ALL, 0, 0);
        put(1, 0xbc); /* movl $LIN + 0x1000, %esp */
        put32(LIN + 0x1000);
        i = here();
        put(1, 0xe8);
        put32(0x100);
        go();
        fault_esp(PF, 6, i, LIN + 0x1000);
        EQ("CR2", cr2, LIN + 0xffc);

        begin("paging: PUSHA into a page not there", 3, 0);
        map_pages(ALL, 0, ALL);
        put(1, 0xbc);
        put32(LIN + 0x1010);
        i = here();
        put(1, 0x60);
        go();
        fault_esp(PF, 6, i, LIN + 0x1010);

        begin("paging: POPA from a page not there", 3, 0);
        map_pages(ALL, ALL, 0);
        memset(&ram[FRAME], 0x77, 0x1000);
        put(1, 0xbc);
        put32(LIN + 0xff0);
        i = here();
        put(1, 0x61);
        go();
        fault_esp(PF, 4, i, LIN + 0xff0);
        EQ("CR2", cr2, LIN + 0x1000);

        /* SDM volume 2, ENTER: a page fault "whenever a write using the final value of the stack pointer would do so" */
        for (c = 0; c < 3; c++) {
                static const char *const names[3] = {"paging: ENTER, its local variables from a page not there",
                                                     "paging: ENTER, its local variables from a read-only page",
                                                     "paging: ENTER with 16-bit operands, its local variables from a page not there"};

                begin(names[c], 3, 0);
                map_pages(ALL, c == 1 ? READ_ONLY : 0, ALL);
                put(1, 0xbd); /* movl $FRAME, %ebp */
                put32(FRAME);
                put(1, 0xbc); /* movl $LIN + 1004h, %esp */
                put32(LIN + 0x1004);
                i = here();
                if (c == 2)
                        put(1, 0x66);
                put(4, 0xc8, 0x10, 0, 0); /* enter $16, $0 */
                go();
                fault_esp(PF, c == 1 ? 7 : 6, i, LIN + 0x1004);
                EQ("EBP", EBP, FRAME);
        }

        begin("paging: ENTER with its stack on a page not there", 3, 0);
        map_pages(ALL, 0, ALL);
        put(1, 0xbc);
        put32(LIN + 0x1000);
        put(1, 0xbd); /* movl, %ebp */
        put32(0x12345678);
        i = here();
        put(4, 0xc8, 0x10, 0, 0);
        go();
        fault_esp(PF, 6, i, LIN + 0x1000);
        EQ("EBP", EBP, 0x12345678);

        /* and string instructions stop where the fault is */
        begin("paging: REP MOVSD into a page not there", 3, 0);
        map_pages(ALL, ALL, 0);
        mov_ecx(8);
        put(1, 0xbe); /* movl, %esi */
        put32(CODE);
        put(1, 0xbf); /* movl, %edi */
        put32(LIN + 0xff4);
        i = here();
        put(2, 0xf3, 0xa5);
        go();
        fault(PF, 6, i);
        EQ("CR2", cr2, LIN + 0x1000);
        EQ("ECX", ECX, 5);
        EQ("ESI", ESI, CODE + 12);
        EQ("EDI", EDI, LIN + 0x1000);
        EQ("the last doubleword copied", rd32(FRAME + 0xffc), rd32(CODE + 8));

        begin("paging: REP STOSB down into a page not there", 3, 0);
        map_pages(ALL, 0, ALL);
        mov_eax(0x5a);
        mov_ecx(0x20);
        put(1, 0xbf);
        put32(LIN + 0x1007);
        put(1, 0xfd); /* std */
        i = here();
        put(2, 0xf3, 0xaa);
        go();
        fault(PF, 6, i);
        EQ("CR2", cr2, LIN + 0xfff);
        EQ("ECX", ECX, 0x18);
        EQ("EDI", EDI, LIN + 0xfff);
        EQ("the last byte stored", rd8(FRAME + 0x1000), 0x5a);

        begin("paging: REPE CMPSB runs into a page not there", 3, 0);
        map_pages(ALL, ALL, 0);
        mov_ecx(0x100);
        put(1, 0xbe);
        put32(LIN + 0xff8);
        put(1, 0xbf);
        put32(FRAME + 0xff8);
        i = here();
        put(2, 0xf3, 0xa6);
        go();
        fault(PF, 4, i);
        EQ("ECX", ECX, 0xf8);
        EQ("ESI", ESI, LIN + 0x1000);
        EQ("EDI", EDI, FRAME + 0x1000);

        /* instruction fetches */
        begin("paging: a jump to a page not there", 3, 0);
        map_pages(ALL, 0, 0);
        put(1, 0xe9);
        put32(LIN + 0x123 - (here() + 4));
        go();
        fault(PF, 4, LIN + 0x123);
        EQ("CR2", cr2, LIN + 0x123);

        begin("paging: a jump to ring 0's page at ring 3", 3, 0);
        map_pages(ALL, RING0_ONLY, 0);
        put(1, 0xe9);
        put32(LIN + 0x123 - (here() + 4));
        go();
        fault(PF, 5, LIN + 0x123);
        EQ("CR2", cr2, LIN + 0x123);

        begin("paging: an instruction that goes on in a page not there", 3, 0);
        map_pages(ALL, ALL, 0);
        put(1, 0xe9);
        put32(LIN + 0xffd - (here() + 4));
        ram[FRAME + 0xffd] = 0xb8;
        go();
        fault(PF, 4, LIN + 0xffd);
        EQ("CR2", cr2, LIN + 0x1000);

        /* the CPU's own accesses are ring 0's, whatever the CPL */
        begin("paging: ring 3 loads a segment, the GDT on ring 0's page", 3, 0);
        with_paging(0xffffffff);
        wr32(PAGE_TABLE + (GDT >> 12) * 4, (GDT & ~0xfff) | RING0_ONLY);
        load_seg(TO_ES, DS3);
        i = here();
        go();
        at(i, CS3, DS3, start_esp);
        EQ("ES", ES, DS3);

        begin("paging: an INT from ring 3, the stack on ring 0's page", 3, 0);
        with_paging(0xffffffff);
        wr32(PAGE_TABLE + ((ESP0 - 4) >> 12) * 4, ((ESP0 - 4) & ~0xfff) | RING0_ONLY);
        i = int_n(VEC);
        go();
        fault(VEC, -1, i + 2);

        begin("paging: a segment load, its descriptor on a page not there", 3, 0);
        with_paging(LDT);
        i = load_seg(TO_ES, LDT_X | 3);
        go();
        fault(PF, 0, i);
        EQ("CR2", cr2 & ~7, LDT);

        /* 64-bit operands (AMD 3DNow! Technology Manual, 21928), though the result takes half of them */
        for (c = 0; c < 2 && cpu_has_feature(CPU_FEATURE_3DNOW); c++) {
                begin(c ? "paging: PFRSQRT, half of it on a page not there" : "paging: PFRCP, half of it on a page not there", 3, 0);
                map_pages(ALL, ALL, 0);
                wr32(FRAME + 0xffc, 0x3f800000);
                mov_ebx(LIN + 0xffc);
                i = here();
                put(4, 0x0f, 0x0f, 0x03, c ? 0x97 : 0x96);
                go();
                fault(PF, 4, i);
                EQ("CR2", cr2, LIN + 0x1000);
        }

        /* an entry changed after it was used */
        for (c = 0; c < 2; c++) {
                begin(c ? "paging: CR3 written after changing an entry" : "paging: INVLPG after changing an entry", 0, 0);
                map_pages(ALL, ALL, ALL);
                wr32(FRAME, 0x11111111);
                wr32(FRAME + 0x1000, 0x22222222);
                mov_ebx(LIN);
                put(2, 0x8b, 0x13); /* movl (%ebx), %edx */
                put(2, 0xc7, 0x05); /* movl, PTE1 */
                put32(PTE1);
                put32((FRAME + 0x1000) | ALL);
                if (c)
                        put(6, 0x0f, 0x20, 0xd8, 0x0f, 0x22, 0xd8);
                else
                        put(3, 0x0f, 0x01, 0x3b); /* invlpg (%ebx) */
                put(2, 0x8b, 0x0b); /* movl (%ebx), %ecx */
                i = here();
                go();
                at(i, CS0, DS0, start_esp);
                EQ("the first read", EDX, 0x11111111);
                EQ("the second read", ECX, 0x22222222);
        }

        begin("paging: a page of 4 MB", 0, 0);
        with_paging(0xffffffff);
        wr32(PDE1, 0x80 | ALL); /* onto the first 4 MB */
        put(3, 0x0f, 0x20, 0xe0); /* movl %cr4, %eax */
        put(3, 0x83, 0xc8, 0x10); /* orl $0x10, %eax */
        put(3, 0x0f, 0x22, 0xe0); /* movl %eax, %cr4 */
        mov_ebx(LIN + FRAME + 0x10);
        mov_eax(0x11223344);
        put(2, 0x89, 0x03);
        i = here();
        go();
        at(i, CS0, DS0, start_esp);
        EQ("the memory", rd32(FRAME + 0x10), 0x11223344);
        EQ("the directory's entry", rd32(PDE1), 0x80 | ALL | ACCESSED | DIRTY);
}

/* ---- Who may run what ---- */

#define LOADALL 0x102 /* GP on a 386, 6 on the others */
static void privileges(void) {
        /* at ring 3 and ring 1 with IOPL 0, and in V86 mode with IOPL 0 and 3:
           the vector, or 0 when it runs. 80386 manual 6.3.5 and 15.4; SDM
           volume 2 (each instruction's exceptions). EBX is the address of
           16 bytes the CPU can use. */
        static const struct {
                const char *name;
                int length, op[5];
                int ring, v86, v86_iopl3;
        } t[] = {
                {"HLT", 1, {0xf4}, GP, GP, GP},
                {"CLTS", 2, {0x0f, 0x06}, GP, GP, GP},
                {"LGDT", 3, {0x0f, 0x01, 0x13}, GP, GP, GP},
                {"LIDT", 3, {0x0f, 0x01, 0x1b}, GP, GP, GP},
                {"LMSW", 3, {0x0f, 0x01, 0xf0}, GP, GP, GP},
                {"LLDT", 3, {0x0f, 0x00, 0xd0}, GP, 6, 6},
                {"LTR", 3, {0x0f, 0x00, 0xd8}, GP, 6, 6},
                {"MOV from CR0", 3, {0x0f, 0x20, 0xc0}, GP, GP, GP},
                {"MOV to CR3", 3, {0x0f, 0x22, 0xd8}, GP, GP, GP},
                {"MOV from DR7", 3, {0x0f, 0x21, 0xf8}, GP, GP, GP},
                {"MOV to DR7", 3, {0x0f, 0x23, 0xf8}, GP, GP, GP},
                {"the 386's LOADALL", 2, {0x0f, 0x07}, LOADALL, LOADALL, LOADALL}, /* in no Intel manual: see opLOADALL386() */
                {"INVD", 2, {0x0f, 0x08}, GP, GP, GP},
                {"WBINVD", 2, {0x0f, 0x09}, GP, GP, GP},
                {"INVLPG", 3, {0x0f, 0x01, 0x3b}, GP, GP, GP},
                {"RDMSR", 2, {0x0f, 0x32}, GP, GP, GP},
                {"WRMSR", 2, {0x0f, 0x30}, GP, GP, GP},
                {"CLI", 1, {0xfa}, GP, GP, 0},
                {"STI", 1, {0xfb}, GP, GP, 0},
                {"IN AL, 80h", 2, {0xe4, 0x80}, GP, GP, GP},
                {"OUT DX, AL", 1, {0xee}, GP, GP, GP},
                {"INSB", 1, {0x6c}, GP, GP, GP},
                {"OUTSB", 1, {0x6e}, GP, GP, GP},
                {"PUSHF", 1, {0x9c}, 0, GP, 0},
                {"POPF", 1, {0x9d}, 0, GP, 0},
                {"SMSW", 3, {0x0f, 0x01, 0xe0}, 0, 0, 0},
                {"SLDT", 3, {0x0f, 0x00, 0xc0}, 0, 6, 6},
                {"STR", 3, {0x0f, 0x00, 0xc8}, 0, 6, 6},
                {"LAR", 3, {0x0f, 0x02, 0xc0}, 0, 6, 6},
                {"LSL", 3, {0x0f, 0x03, 0xc0}, 0, 6, 6},
                {"VERR", 3, {0x0f, 0x00, 0xe0}, 0, 6, 6},
                {"ARPL", 2, {0x63, 0xc0}, 0, 6, 6},
                {"UD2", 2, {0x0f, 0x0b}, 6, 6, 6},
                {"MOV to CS", 2, {0x8e, 0xc8}, 6, 6, 6},
                {"LES with a register", 2, {0xc4, 0xc0}, 6, 6, 6},
                {"LEA with a register", 2, {0x8d, 0xc0}, 6, 6, 6},
                {"LOCK NOP", 2, {0xf0, 0x90}, 6, 6, 6},
                {"LOCK ADD to a register", 3, {0xf0, 0x01, 0xc0}, 6, 6, 6},
                {"LOCK MOV to memory", 3, {0xf0, 0x89, 0x03}, 6, 6, 6},
                {"LOCK CMP with memory", 3, {0xf0, 0x39, 0x03}, 6, 6, 6},
                {"CMPXCHG8B with a register", 3, {0x0f, 0xc7, 0xc8}, 6, 6, 6},
                {"PSRAQ, which does not exist,", 4, {0x0f, 0x73, 0xe0, 0x01}, 6, 6, 6},
                {"DIV by 0", 2, {0xf7, 0xf1}, 0xff, 0xff, 0xff},
                {"AAM 0", 2, {0xd4, 0x00}, 0xff, 0xff, 0xff},
                {"BOUND, outside", 2, {0x62, 0x03}, 5, 5, 5},
                {"ICEBP", 1, {0xf1}, 0x101, 0x101, 0x101},
        };
        static const struct {
                const char *name;
                int ring, iopl;
        } from[] = {{"at ring 3", 3, 0}, {"at ring 1", 1, 0}, {"in V86 mode, IOPL 0", V86, 0}, {"in V86 mode, IOPL 3", V86, 3}};
        char name[96];
        uint32_t i;
        size_t c, f;

        for (c = 0; c < sizeof(t) / sizeof(t[0]); c++)
                for (f = 0; f < sizeof(from) / sizeof(from[0]); f++) {
                        int want = from[f].ring != V86 ? t[c].ring : from[f].iopl ? t[c].v86_iopl3 : t[c].v86, k;

                        if (want == LOADALL)
                                want = is486 ? 6 : GP;
                        snprintf(name, sizeof(name), "%s %s", t[c].name, from[f].name);
                        begin(name, from[f].ring, from[f].iopl << 12);
                        if (from[f].ring == V86) { /* 16-bit code: the 32-bit forms of these */
                                put(2, 0x66, 0xb8); /* movl $0x12345, %eax */
                                put32(0x12345);
                                put(4, 0xbb, 0, 1, 0xb9); /* movw $0x100, %bx; movw $0, %cx */
                                put16(0);
                                put(3, 0xba, 0x80, 0); /* movw $0x80, %dx */
                        } else {
                                mov_eax(0x12345);
                                mov_ebx(FRAME);
                                mov_ecx(0);
                                put(1, 0xba);
                                put32(0x80);
                        }
                        i = here();
                        for (k = 0; k < t[c].length; k++)
                                put(1, t[c].op[k]);
                        go();
                        if (!want) {
                                if (cs + cpu_state.pc != i + t[c].length)
                                        bad("the CPU is at %04x:%08x, should go on", CS, cpu_state.pc);
                        } else if (want == 0x101) /* a trap: the next instruction */
                                fault(1, -1, i + t[c].length);
                        else
                                fault(want == 0xff ? 0 : want, want == GP ? 0 : -1, i);
                }

        /* the I/O permission bit map: 80386 manual 8.3.2 */
        {
                static const struct {
                        const char *name;
                        int op[3], length, ring;
                        int map, limit; /* the base of the map, and the TSS's limit */
                        int denied;
                } io[] = {
                        {"a byte allowed", {0xe4, 0x80}, 2, 3, 0x68, 0x88, 0},
                        {"a byte denied", {0xe4, 0x81}, 2, 3, 0x68, 0x88, 1},
                        {"a word with its second byte denied", {0x66, 0xe5, 0x80}, 3, 3, 0x68, 0x88, 1},
                        {"a word allowed", {0x66, 0xe5, 0x86}, 3, 3, 0x68, 0x88, 0},
                        {"a doubleword across two bytes of the map, denied", {0xe5, 0x8f}, 2, 3, 0x68, 0x88, 1},
                        {"past the TSS's limit", {0xe4, 0x80}, 2, 3, 0x68, 0x77, 1},
                        {"with the map's base past the limit", {0xe4, 0x80}, 2, 3, 0x200, 0x88, 1},
                        {"a byte allowed in V86 mode", {0xe4, 0x80}, 2, V86, 0x68, 0x88, 0},
                        {"a byte denied in V86 mode", {0xe4, 0x81}, 2, V86, 0x68, 0x88, 1},
                };
                int iopl;

                for (c = 0; c < sizeof(io) / sizeof(io[0]); c++)
                        for (iopl = 0; iopl < 4; iopl += 3) {
                                int k, denied = io[c].denied && !(iopl && io[c].ring != V86);

                                snprintf(name, sizeof(name), "I/O map, IOPL %d: %s", iopl, io[c].name);
                                begin(name, io[c].ring, iopl << 12);
                                desc(SEL_A, TSS_A, io[c].limit, P | T_TSS32, 0);
                                wr16(TSS_A + 0x66, io[c].map);
                                wr16(TSS_A + 0x68 + 0x10, 0x0102); /* ports 81h and 88h */
                                ram[TSS_A + 0x68 + 0x12] = 0x04;  /* and 92h */
                                i = here();
                                for (k = 0; k < io[c].length; k++)
                                        put(1, io[c].op[k]);
                                go();
                                if (denied)
                                        fault(GP, 0, i);
                                else if (cs + cpu_state.pc != i + io[c].length)
                                        bad("the CPU is at %04x:%08x, should go on", CS, cpu_state.pc);
                        }
        }

        /* POPF: SDM volume 2, POPF, and its table of the flags each ring changes */
        {
                static const struct {
                        const char *name;
                        int ring, iopl, flags, want;
                } p[] = {
                        {"ring 0", 0, 0, 0x3202, 0x3202},
                        {"ring 3, IOPL 0", 3, 0, 0x3202, 0x0002},
                        {"ring 3, IOPL 3", 3, 3, 0x0202, 0x3202},
                        {"ring 1, IOPL 1", 1, 1, 0x3202, 0x1202},
                        {"ring 3, IOPL 1", 3, 1, 0x3202, 0x1002},
                        {"ring 3, NT and the reserved bits", 3, 0, 0xffff & ~0x3300, 0x4cd7},
                };

                for (c = 0; c < sizeof(p) / sizeof(p[0]); c++) {
                        snprintf(name, sizeof(name), "POPFD at %s", p[c].name);
                        begin(name, p[c].ring, p[c].iopl << 12);
                        push(p[c].flags);
                        put(1, 0x9d);
                        i = here();
                        go();
                        at(i, start_cs, start_ss, start_esp);
                        flags_rebuild();
                        EQ("FLAGS", cpu_state.flags, p[c].want);
                }
        }
        begin("IRETD at ring 3 leaves IOPL and IF", 3, 0);
        push(0x3202);
        push(CS3);
        push(TARGET);
        put(1, IRETD);
        go();
        at(TARGET, CS3, DS3, start_esp);
        flags_rebuild();
        EQ("FLAGS", cpu_state.flags, 2);

        /* the coprocessor's traps: CR0.EM, TS and MP (80386 manual 11.1.3, SDM volume 2, WAIT) */
        for (c = 0; c < 8; c++) {
                for (f = 0; f < 2; f++) {
                        int traps = f ? (c & 5) == 5 : c & 6;

                        snprintf(name, sizeof(name), "%s with MP %d, EM %d, TS %d", f ? "FWAIT" : "FLD1", (int)c & 1, (int)(c >> 1) & 1,
                                 (int)c >> 2);
                        begin(name, 0, 0);
                        put(3, 0x0f, 0x20, 0xc0);
                        put(3, 0x83, 0xe0, 0xf1); /* andl $~0xe, %eax */
                        put(3, 0x83, 0xc8, (int)c << 1);
                        put(3, 0x0f, 0x22, 0xc0);
                        i = here();
                        if (f)
                                put(1, 0x9b);
                        else
                                put(2, 0xd9, 0xe8);
                        go();
                        if (traps)
                                fault(7, -1, i);
                        else
                                at(i + 2 - f, CS0, DS0, start_esp);
                }
        }
}

/* Divisions at the limits of the quotient: 80386 manual and SDM volume 2, IDIV.
   The largest dividend by -1 must not stop the host either. */
static void divisions(void) {
        static const struct {
                const char *name;
                int length, op[3];
                uint32_t eax, edx, ecx;
                int fits;
                uint32_t want_eax, want_edx;
        } t[] = {
                {"IDIV CL, 8000h by -1", 2, {0xf6, 0xf9}, 0x8000, 0, 0xff, 0, 0, 0},
                {"IDIV CL, 80h by -1", 2, {0xf6, 0xf9}, 0x80, 0, 0xff, 1, 0x0080, 0},
                {"IDIV CL, -80h by -1", 2, {0xf6, 0xf9}, 0xff80, 0, 0xff, 0, 0, 0},
                {"IDIV CX, 80000000h by -1", 3, {0x66, 0xf7, 0xf9}, 0, 0x8000, 0xffff, 0, 0, 0},
                {"IDIV CX, 8000h by -1", 3, {0x66, 0xf7, 0xf9}, 0x8000, 0, 0xffff, 1, 0x8000, 0},
                {"IDIV CX, -8000h by -1", 3, {0x66, 0xf7, 0xf9}, 0x8000, 0xffff, 0xffff, 0, 0, 0},
                {"IDIV ECX, 8000000000000000h by -1", 2, {0xf7, 0xf9}, 0, 0x80000000, 0xffffffff, 0, 0, 0},
                {"IDIV ECX, 80000000h by -1", 2, {0xf7, 0xf9}, 0x80000000, 0, 0xffffffff, 1, 0x80000000, 0},
                {"IDIV ECX, -80000000h by -1", 2, {0xf7, 0xf9}, 0x80000000, 0xffffffff, 0xffffffff, 0, 0, 0},
                {"DIV ECX, FFFFFFFFFFFFFFFFh by FFFFFFFFh", 2, {0xf7, 0xf1}, 0xffffffff, 0xffffffff, 0xffffffff, 0, 0, 0},
                {"DIV ECX, FFFFFFFEFFFFFFFFh by FFFFFFFFh", 2, {0xf7, 0xf1}, 0xffffffff, 0xfffffffe, 0xffffffff, 1, 0xffffffff,
                 0xfffffffe},
        };
        size_t c;
        uint32_t i;
        int k;

        for (c = 0; c < sizeof(t) / sizeof(t[0]); c++) {
                begin(t[c].name, 3, 0);
                mov_eax(t[c].eax);
                mov_ecx(t[c].ecx);
                put(1, 0xba); /* movl $edx, %edx */
                put32(t[c].edx);
                i = here();
                for (k = 0; k < t[c].length; k++)
                        put(1, t[c].op[k]);
                go();
                if (!t[c].fits)
                        fault(0, -1, i);
                else {
                        at(i + t[c].length, start_cs, start_ss, start_esp);
                        EQ("EAX", EAX, t[c].want_eax);
                        EQ("EDX", EDX, t[c].want_edx);
                }
        }
}

/* ENTER with 16-bit operands on a 32-bit stack copies the outer frames'
   pointers from EBP, not BP: SDM volume 2, ENTER. */
static void enter_frames(void) {
        uint32_t i;

        begin("ENTER with 16-bit operands and a 32-bit stack", 3, 0);
        wr32(FRAME - 4, 0x12345678);
        wr32((FRAME & 0xffff) - 4, 0xdeadbeef);
        put(1, 0xbd); /* movl $FRAME, %ebp */
        put32(FRAME);
        put(5, 0x66, 0xc8, 8, 0, 3); /* enterw $8, $3 */
        i = here();
        go();
        at(i, start_cs, start_ss, start_esp - 8 - 8);
        EQ("the frames", rd32(start_esp - 6), 0x12345678);
        EQ("the frame temp", rd32(start_esp - 8) & 0xffff, (start_esp - 2) & 0xffff);
}

/* Single stepping: 80386 manual 12.3.1.4, and 12.2 for DR6 */
static void single_step(void) {
        uint32_t i;
        int c;

        for (c = 0; c < 2; c++) {
                begin(c ? "a single step at ring 3" : "a single step at ring 0", c * 3, 0);
                push(0x102);
                put(1, 0x9d); /* popfd: TF counts from the next one */
                i = op1(0x90);
                put(1, 0x90);
                go();
                fault(1, -1, i + 1);
                EQ("TF in the saved EFLAGS", rd32(ESP + 8) & 0x100, 0x100);
                flags_rebuild();
                EQ("TF", cpu_state.flags & 0x100, 0);
#ifdef TEST_WITH_HARDWARE
                if (run_exec == hw_exec) /* the hypervisor takes the exception first, and DR6 is lost */
                        continue;
#endif
                EQ("DR6.BS", dr[6] & 0x4000, 0x4000);
        }
        begin("no single step between MOV to SS and the next instruction", 0, 0);
        mov_eax(DS0);
        push(0x102);
        put(1, 0x9d);
        put(2, 0x8e, 0xd0);
        i = op1(0x90);
        put(1, 0x90);
        go();
        fault(1, -1, i + 1);

        begin("a single step over a jump", 0, 0);
        push(0x102);
        put(1, 0x9d);
        i = here();
        put(5, 0xeb, 0x02, 0x90, 0x90, 0x90);
        go();
        fault(1, -1, i + 4);

        begin("INT with TF set: its handler is not stepped", 3, 0);
        push(0x102);
        put(1, 0x9d);
        i = int_n(VEC);
        go();
        fault(VEC, -1, i + 2);
}

/* ---- Task switches ---- */

#define ACCESS(sel) rd8(desc_addr(sel) + 5)
#define OLD_CR3 0x123000 /* what the old TSS has in CR3, which the CPU never writes */

/* In task B (386), just started from the case's task; link: CALL or INT */
static void in_task_b(int link, uint32_t esp) {
        at(TASK_B, CS0, DS0, esp);
        EQ("TR", tr.seg, SEL_B);
        EQ("EAX", EAX, 0xb0b00000);
        EQ("EDI", EDI, 0xb0b00007);
        EQ("DS", DS, DS0);
        EQ("CR0.TS", (cr0 >> 3) & 1, 1);
        flags_rebuild();
        EQ("NT", (cpu_state.flags & EFL_NT) ? 1 : 0, link);
        EQ("the new TSS's access byte", ACCESS(SEL_B), P | T_TSS32 | BUSY);
        EQ("the old TSS's access byte", ACCESS(SEL_A) & 0x1f, link ? T_TSS32 | BUSY : T_TSS32);
        if (link)
                EQ("the link", rd16(TSS_B), SEL_A);
}

/* Task A's state in its TSS, to go on at eip */
static void task_a_saved(uint32_t eip, uint32_t esp) {
        EQ("the saved EIP", rd32(TSS_A + 0x20), eip);
        EQ("the saved ESP", rd32(TSS_A + 0x38), esp);
        EQ("the saved CS", rd16(TSS_A + 0x4c), start_cs);
        EQ("the saved SS", rd16(TSS_A + 0x50), start_ss);
        EQ("the saved DS", rd16(TSS_A + 0x54), start_ring == 3 ? DS3 : DS0);
        EQ("the saved EBX", rd32(TSS_A + 0x34), 0x12345678);
        EQ("the CR3 field", rd32(TSS_A + 0x1c), OLD_CR3);
        EQ("the SS0 field", rd32(TSS_A + 0x08), DS0);
}
static void begin_task(const char *name, int ring) {
        begin(name, ring, 0);
        wr32(TSS_A + 0x1c, OLD_CR3);
        put(1, 0xbb); /* movl $0x12345678, %ebx */
        put32(0x12345678);
}

static void task_switches(void) {
        /* task B with something wrong in its TSS: the fault is in the new task */
        static const struct {
                const char *name;
                int field, sel, access, vec, error;
        } faults[] = {
                {"CS null", 0x4c, 0, 0, TS, 0},
                {"CS past the GDT", 0x4c, BEYOND, 0, TS, BEYOND},
                {"CS is data", 0x4c, X, P | T_DATA, TS, X},
                {"CS not present", 0x4c, X, T_CODE, NP, X},
                {"SS null", 0x50, 0, 0, TS, 0},
                {"SS read-only", 0x50, X, P | T_RODATA, TS, X},
                {"SS not present", 0x50, X, T_DATA, SF, X},
                {"DS past the GDT", 0x54, BEYOND, 0, TS, BEYOND},
                {"DS not readable", 0x54, X, P | T_EXEC_ONLY, TS, X},
                {"ES not present", 0x48, X, T_DATA, NP, X},
                {"LDT not an LDT", 0x60, X, P | T_DATA, TS, X},
                {"LDT not present", 0x60, X, T_LDT, TS, X},
                {"LDT past the GDT", 0x60, BEYOND, 0, TS, BEYOND},
        };
        static const struct {
                const char *name;
                int ring, access, limit, vec;
        } descs[] = {
                {"busy", 0, P | T_TSS32 | BUSY, 0x67, GP},
                {"not present", 0, T_TSS32, 0x67, NP},
                {"too short", 0, P | T_TSS32, 0x66, TS},
                {"of ring 0 at ring 3", 3, P | T_TSS32, 0x67, GP},
        };
        char name[96];
        uint32_t i;
        size_t c;
        int call;

        for (call = 0; call < 2; call++) {
                const char *op = call ? "CALL" : "JMP";
                int opcode = call ? 0x9a : 0xea;

                snprintf(name, sizeof(name), "%s to a TSS", op);
                begin_task(name, 0);
                i = far_op(opcode, SEL_B, 0);
                go();
                in_task_b(call, ESP_B);
                task_a_saved(i + 7, start_esp);

                snprintf(name, sizeof(name), "%s to a task gate at ring 3", op);
                begin_task(name, 3);
                gate(X, SEL_B, 0, P | DPL_(3) | T_TASKG, 0);
                i = far_op(opcode, X | 3, 0);
                go();
                in_task_b(call, ESP_B);
                task_a_saved(i + 7, start_esp);

                snprintf(name, sizeof(name), "%s to a task gate not present", op);
                begin_task(name, 0);
                gate(X, SEL_B, 0, T_TASKG, 0);
                i = far_op(opcode, X, 0);
                go();
                fault(NP, X, i);

                snprintf(name, sizeof(name), "%s to a task gate of ring 0 at ring 3", op);
                begin_task(name, 3);
                gate(X, SEL_B, 0, P | T_TASKG, 0);
                i = far_op(opcode, X | 3, 0);
                go();
                fault(GP, X, i);

                snprintf(name, sizeof(name), "%s to a task gate to data", op);
                begin_task(name, 0);
                gate(X, DS0, 0, P | T_TASKG, 0);
                i = far_op(opcode, X, 0);
                go();
                fault(GP, DS0, i);

                for (c = 0; c < sizeof(descs) / sizeof(descs[0]); c++) {
                        snprintf(name, sizeof(name), "%s to a TSS %s", op, descs[c].name);
                        begin_task(name, descs[c].ring);
                        desc(SEL_B, TSS_B, descs[c].limit, descs[c].access, 0);
                        i = far_op(opcode, SEL_B | descs[c].ring, 0);
                        go();
                        fault(descs[c].vec, SEL_B, i);
                        EQ("TR", tr.seg, SEL_A);
                }
        }

        begin_task("JMP to a task with NT set in its EFLAGS", 0);
        wr32(TSS_B + 0x24, EFL_NT | 2);
        jmp_far(SEL_B, 0);
        go();
        at(TASK_B, CS0, DS0, ESP_B);
        flags_rebuild();
        EQ("NT", cpu_state.flags & EFL_NT, EFL_NT);

        /* enough turns for the recompiler to have them */
        begin_task("JMP to a task and back in a loop", 0);
        ram[TASK_B] = 0xea; /* 1: ljmp $SEL_A, $0 */
        wr32(TASK_B + 1, 0);
        wr16(TASK_B + 5, SEL_A);
        ram[TASK_B + 7] = 0xeb; /* jmp 1b */
        ram[TASK_B + 8] = 0xf7;
        mov_ecx(20);
        put(2, 0x31, 0xff); /* xorl %edi, %edi */
        i = here();
        put(1, 0x68); /* pushl $0x8c7; popfl */
        put32(0x8c7);
        put(1, 0x9d);
        jmp_far(SEL_B, 0);
        put(2, 0x9c, 0x58); /* pushfl; popl %eax */
        put(1, 0x35);       /* xorl $0x8c7, %eax */
        put32(0x8c7);
        put(3, 0x09, 0xc7, 0x49); /* orl %eax, %edi; decl %ecx */
        put(2, 0x75, (i - here() - 2) & 0xff); /* jnz */
        i = here();
        go();
        at(i, CS0, DS0, start_esp);
        EQ("ECX", ECX, 0);
        EQ("the flags that changed", EDI, 0);

        begin_task("CALL to a task and its IRETD", 0);
        ram[TASK_B] = IRETD;
        i = call_far(SEL_B, 0);
        go();
        at(i + 7, CS0, DS0, start_esp);
        EQ("TR", tr.seg, SEL_A);
        EQ("EBX", EBX, 0x12345678);
        flags_rebuild();
        EQ("NT", cpu_state.flags & EFL_NT, 0);
        EQ("task A's access byte", ACCESS(SEL_A), P | T_TSS32 | BUSY);
        EQ("task B's access byte", ACCESS(SEL_B), P | T_TSS32);
        EQ("NT in task B's TSS", rd32(TSS_B + 0x24) & EFL_NT, 0);
        EQ("task B's saved EIP", rd32(TSS_B + 0x20), TASK_B + 1);

        begin("IRETD with NT set, back to a TSS not busy", 0, EFL_NT);
        wr16(TSS_A, SEL_B);
        i = op1(IRETD);
        go();
        fault(TS, SEL_B, i);

        begin_task("INT through a task gate", 3);
        gate_at(IDT + VEC * 8, SEL_B, 0, P | DPL_(3) | T_TASKG, 0);
        i = int_n(VEC);
        go();
        in_task_b(1, ESP_B);
        task_a_saved(i + 2, start_esp);

        begin_task("INT through a task gate to a busy TSS", 0);
        gate_at(IDT + VEC * 8, SEL_A, 0, P | T_TASKG, 0);
        i = int_n(VEC);
        go();
        fault(GP, SEL_A, i);

        /* the error code goes on the new task's stack, as wide as its TSS */
        begin_task("#GP through a task gate, after a 286 gate", 0);
        gate_at(IDT + GP * 8, SEL_B, 0, P | T_TASKG, 0);
        idt_gate(VEC, CS0, 0x4000, P | T_INTG16);
        ram[0x4000] = 0x66; /* iretw to code below 64 KB, that jumps back */
        ram[0x4001] = IRETD;
        ram[0x5000] = 0xcd; /* int $0x40; ret */
        ram[0x5001] = VEC;
        ram[0x5002] = 0xc3;
        put(1, 0xe8); /* call 0x5000 */
        put32(0x5000 - (here() + 4));
        i = load_seg(TO_DS, BEYOND);
        go();
        in_task_b(1, ESP_B - 4);
        EQ("the error code", rd32(ESP), BEYOND);
        task_a_saved(i, start_esp);

        for (c = 0; c < sizeof(faults) / sizeof(faults[0]); c++) {
                snprintf(name, sizeof(name), "JMP to a task with its %s", faults[c].name);
                begin_task(name, 0);
                desc(X, 0, 0xfffff, faults[c].access, 0xc);
                wr32(TSS_B + faults[c].field, faults[c].sel);
                /* the handler is a task, so that it runs whatever the new
                   task's stack is: task B's state goes to its TSS */
                desc(Y, TSS_H, 0x67, P | T_TSS32, 0);
                tss32(TSS_H, HANDLERS + faults[c].vec * 16, 2, CS0, DS0, STACK_R3, DS0);
                gate_at(IDT + faults[c].vec * 8, Y, 0, P | T_TASKG, 0);
                jmp_far(SEL_B, 0);
                go();
                at(HANDLERS + faults[c].vec * 16, CS0, DS0, STACK_R3 - 4);
                EQ("the error code", rd32(ESP), faults[c].error);
                EQ("the faulting task", rd16(TSS_H), SEL_B);
                EQ("its EIP", rd32(TSS_B + 0x20), TASK_B);
        }

        begin_task("JMP from a 386 task to a 286 task", 0);
        i = jmp_far(SEL_C, 0);
        go();
        at(TASK_C, Y, Z, 0xffff0000 | ESP_C);
        EQ("AX", AX, 0xc0c0);
        EQ("DI", DI, 0xc0c7);
        EQ("TR", tr.seg, SEL_C);
        EQ("FS", FS, 0);
        EQ("task A's access byte", ACCESS(SEL_A), P | T_TSS32);
        EQ("task C's access byte", ACCESS(SEL_C), P | T_TSS16 | BUSY);
        task_a_saved(i + 7, start_esp);

        begin_task("CALL from a 386 task to a 286 task and its IRET", 0);
        ram[TASK_C] = IRETD;
        halt_at(TASK_C + 1);
        i = call_far(SEL_C, 0);
        go();
        at(i + 7, CS0, DS0, start_esp);
        EQ("EBX", EBX, 0x12345678);
        EQ("TR", tr.seg, SEL_A);
        EQ("task C's saved IP", rd16(TSS_C + 0x0e), TASK_C + 1 - 0x30000);
        EQ("task C's saved SP", rd16(TSS_C + 0x1a), ESP_C);
        EQ("task C's saved AX", rd16(TSS_C + 0x12), 0xc0c0);
        EQ("task C's LDT field", rd16(TSS_C + 0x2a), 0);
        EQ("after task C's TSS", rd32(TSS_C + 0x2c), 0);
        EQ("task C's access byte", ACCESS(SEL_C), P | T_TSS16);

        begin_task("JMP to a virtual 8086 task", 0);
        tss32(TSS_B, 0, EFL_VM | 2, TARGET >> 4, 0x5000, 0x6000, 0x5200);
        jmp_far(SEL_B, 0);
        go();
        at(TARGET, TARGET >> 4, 0x5000, 0x6000);
        EQ("EFLAGS.VM", cpu_state.eflags & 2, 2);
        EQ("CPL", CPL, 3);
        EQ("DS's base", cpu_state.seg_ds.base, 0x52000);
        EQ("DS's limit", cpu_state.seg_ds.limit_high, 0xffff);
        EQ("SS's limit", cpu_state.seg_ss.limit_high, 0xffff);
        EQ("FS's limit", cpu_state.seg_fs.limit_high, 0xffff);
        EQ("the default size", use32, 0);
        EQ("the stack's size", stack32, 0);

        begin("INT from V86 mode through a task gate to a 286 task", V86, 0x3000);
        gate_at(IDT + VEC * 8, SEL_C, 0, P | DPL_(3) | T_TASKG, 0);
        int_n(VEC);
        go();
        at(TASK_C, Y, Z, 0xffff0000 | ESP_C);
        EQ("EFLAGS.VM", cpu_state.eflags & 2, 0);
        EQ("VM in the saved EFLAGS", rd32(TSS_A + 0x24) & EFL_VM, EFL_VM);
        EQ("the link", rd16(TSS_C), SEL_A);
}

int test_pmode(void (*exec)(int cycs)) {
        run_exec = exec;
        segment_loads();
        system_registers();
        returns();
        interrupts();
        v86();
        paged_memory();
        privileges();
        divisions();
        enter_frames();
        single_step();
        task_switches();
        jumps_and_calls(); /* last: a stack past the GDT ended MetaPC */
        if (failures) {
                printf("%d of %d cases failed\n", failures, cases);
                return 1;
        }
        printf("ok, %d cases\n", cases);
        return 0;
}
