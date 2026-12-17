/*
  186.c - Intel 80186/80188 CPU core for MetaPC, as a C plugin.

  A new CPU for MetaPC: PCem has no 80186/80188 core. This one is built on
  PCem's 8088/8086 core (src/cpu/808x.c; plugins/cpu/808x is a copy of it):
  the prefetch queue, the bus and timer bookkeeping and the state it shares
  with the C core come from there; the instructions follow the 80186/80188
  as Intel documents it and as the hardware-generated SingleStepTests suites
  show it (see "Sources" below).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors
    Contributors to src/cpu/808x.c: Michael J. Manley, Josep Maria Antolín Segura.

  80186/80188 core and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it is

  The CPU of an 80186 or 80188 put in a PC/XT or 8086 machine in place of
  the 8086/8088: the plugin adds the "80186/8" ... "80186/16" models to the
  8086 CPU list and "80188/8" ... "80188/16" to the 8088 one, as two new CPU
  types (80186 and 80188) that the rest of MetaPC sets up like an 8086 and an
  8088 (plugin.ini). The 80186 has a 16-bit bus and a 6-byte prefetch queue,
  the 80188 an 8-bit bus and a 4-byte queue, as the 8086 and the 8088.

  The instruction set is the NMOS 80186/80188 one: the 8086 instructions;
  PUSHA, POPA, BOUND, PUSH imm, IMUL imm, INS, OUTS, shifts and rotates by an
  immediate count, ENTER and LEAVE; shift counts masked to 5 bits; the
  invalid opcode exception (interrupt 6) for 0F, 63-67, F1, FE /7 and FF /7;
  integer divides that accept the quotients 80h and 8000h; interrupted REP
  string instructions that resume from their first prefix; word accesses at
  offset FFFFh that go on to the next byte past the segment rather than
  wrapping to offset 0.

  WARNINGS (also written to the machine's log when the plugin loads, and in
  README.md):

  - Timings are approximate. PCem has no 80186 core to copy, so the clock
    counts are the Intel datasheet's (80186/80188, order number 272430-002,
    "Instruction set summary"), put into the bus and prefetch model of
    808x.c. Programs run at about the right speed, not cycle for cycle as
    on the real chip.

  - The integrated peripherals are not emulated: the two DMA channels, the
    three timers, the interrupt controller and the chip-select and wait-state
    logic do nothing. On a PC they would fight with the PC's own 8237, 8253
    and 8259, which MetaPC emulates and which PC software uses. Only their
    register block (the peripheral control block, 256 bytes of I/O ports at
    FF00h after reset) is there: the CPU takes the accesses to it, as the
    real chip does, and the registers read back what was written. Writing
    the relocation register (FFFEh) moves the block within the I/O space and
    sets the ESC trap bit, which works (ESC opcodes then raise interrupt 7);
    moving the block into memory space is not supported (the block stays in
    I/O space, and the log says so).

  - Undocumented corners: the forms Intel leaves undefined (FE /2-/6, far
    CALL and JMP through a register, BOUND with a register operand, LEA,
    LES and LDS with a register operand, D0-D3 /6) raise the invalid opcode
    exception; MOV CS loads CS, as on the 8086. The divide error, BOUND and
    invalid opcode exceptions return to the next instruction (Intel calls
    them traps), the ESC trap to the ESC instruction's first prefix.

  ---------------------------------------------------------------------------

  Sources

  - Intel, "80186/80188 High-Integration 16-Bit Microprocessors", data
    sheet 272430-002 (1994): instruction set and clock counts.
  - Intel, "80186/80188, 80C186/80C188 Hardware Reference Manual", 270788-001
    (1990), appendix A "Differences between the 80186 family and the
    8086/8088", and chapter 5 (peripheral control block).
  - Intel, "iAPX 86/88, 186/188 User's Manual" (1985), 210912-001: the new
    instructions and interrupts.
  - The SingleStepTests suites for the 8086 and the NEC V20 (MIT licence,
    Daniel Balsom), captured from real chips: tests/cpu186 runs this core on
    the parts of them that hold for the 80186 (see tests/cpu186/README.md).

  ---------------------------------------------------------------------------

  How it works

  This is a CPU plugin (kind "cpu", see src/cplugin/c-plugins.c), which
  MetaPC compiles with TinyCC when a machine with one of its CPUs starts.
  MetaPC calls metapc_cpu_exec() to run the CPU for a slice of time. The
  registers live in the emulator's cpu_state, and the prefetch queue and the
  timer bookkeeping in the 808x core's x808x, so the rest of MetaPC (the
  debugger, the save states) sees them as usual.

  To try changes, copy this folder to the "c" folder of your plugin path
  (~/.pcem/plugins/cpu/186); a plugin there replaces the one that ships with
  MetaPC. Then run the tests: tests/test-186 (see tests/cpu186/README.md).
*/
#include <stdint.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "cpu808x.h"

/*x86.h has macros of these names for the C cores; this core has its own.*/
#undef fetchea
#undef getr8
#undef setr8

/*MetaPC's instruction count (its "ins"), see c-exports.h*/
extern int metapc_ins;

/*Flags*/
#define ARITH 0x08d5      /*CF PF AF ZF SF OF*/
#define NOT_ARITH (~ARITH)
#define NOT_IT (~(I_FLAG | T_FLAG))
#define FLAGS_MASK 0x0fd5 /*the flags that exist; bit 1 always reads 1, bits 12-15 always 1 when pushed*/

/*Clocks the datasheet counts in a taken jump for fetching the first byte at
  the target, which this core charges when it fetches that byte.*/
#define JUMP_FETCH 4

#define R cpu_state.regs /*AX CX DX BX SP BP SI DI*/
#define PCV cpu_state.pc
#define FL cpu_state.flags
#define CYC cpu_state._cycles
#define X x808x /*prefetch and timer state shared with 808x.c*/

static int sx8(int v) { return (int8_t)v; }
static int sx16(int v) { return (int16_t)v; }

/*Sign, zero and parity flags of a byte and of a word (the parity is the low
  byte's).*/
static uint8_t znp8[256];
static uint16_t znp16[65536];

/*ModR/M addressing: base and index registers (BX=3 BP=5 SI=6 DI=7, -1 for
  none) and whether the r/m value addresses the stack segment by default.*/
static const int ea_base[8] = {3, 3, 5, 5, 6, 7, 5, 3};
static const int ea_index[8] = {6, 7, 6, 7, -1, -1, -1, -1};
static const int ea_ss[8] = {0, 0, 1, 1, 0, 0, 1, 0};

/*Per-slice copies of settings that only change between slices*/
static int is16;   /*1: 80186 (16-bit bus), 0: 80188 (8-bit bus)*/
static int fpu_on; /*hasfpu*/
/*Per-instruction state*/
static int carry_in;                 /*the carry flag when the instruction started*/
static int modrm, mod_, rm_, reg_; /*the ModR/M byte and its fields*/
static uint32_t ea_seg, ea_off;    /*segment base and offset of the memory operand*/
static int64_t seg_ovr = -1;       /*base of the segment named by a prefix, or -1*/
static int rep_mode;               /*0, or the REP prefix (F2 or F3)*/
static uint32_t ins_start;         /*IP of the instruction's first byte (its first prefix)*/
static int trap_after;             /*TF when the instruction started*/

static void cyc(int n) { CYC -= n; }
/*Clocks where the datasheet gives the 80186 and the 80188 apart*/
static void cyc2(int c186, int c188) { CYC -= is16 ? c186 : c188; }
/*Clocks of a "*" entry: the 80188 takes 4 more for each word that goes to
  or from memory.*/
static void cycw(int c, int words) {
        if (!is16)
                c += 4 * words;
        CYC -= c;
}

/* ---- Memory ---- */

static uint8_t rbyte(uint32_t a) /*a physical address, no bus cycle counted*/
{
        uintptr_t p = readlookup2[a >> 12];
        if (p == (uintptr_t)-1)
                return readmembl(a);
        return *(uint8_t *)(p + a);
}
static void wbyte(uint32_t a, uint8_t v) {
        uintptr_t p = writelookup2[a >> 12];
        if (p == (uintptr_t)-1)
                writemembl(a, v);
        else
                *(uint8_t *)(p + a) = v;
}

/*Bus cycles, for the prefetch model: a byte takes one; a word takes one on
  the 80186 at an even address, and two otherwise.*/
static void wordbus(uint32_t pa) {
        if (is16 && !(pa & 1))
                X.memcycs += 4;
        else
                X.memcycs += 8;
}

static int rmb(uint32_t s, uint32_t a) {
        X.memcycs += 4;
        return rbyte((s + a) & 0xfffff);
}
/*The second byte of a word at offset FFFFh is at offset 10000h: the 80186
  does not wrap within the segment (the 8086 does).*/
static int rmw(uint32_t s, uint32_t a) {
        uint32_t pa = (s + a) & 0xfffff;
        int lo;
        wordbus(pa);
        lo = rbyte(pa);
        return lo | (rbyte((pa + 1) & 0xfffff) << 8);
}
static void wmb(uint32_t s, uint32_t a, int v) {
        X.memcycs += 4;
        wbyte((s + a) & 0xfffff, v & 0xff);
}
static void wmw(uint32_t s, uint32_t a, int v) {
        uint32_t pa = (s + a) & 0xfffff;
        wordbus(pa);
        wbyte(pa, v & 0xff);
        wbyte((pa + 1) & 0xfffff, (v >> 8) & 0xff);
}

/* ---- Prefetch queue, as in 808x.c (6 bytes filled a word at a time on the
   80186, 4 bytes a byte at a time on the 80188) ---- */

static int FETCH(void) {
        int temp;
        if (X.prefetchw == 0) {
                int d = 4 - (X.fetchcycles & 3);
                uint32_t pc;
                CYC -= d;
                X.fetchclocks += d;
                X.fetchcycles = 4;
                temp = rbyte((cpu_state.seg_cs.base + PCV) & 0xfffff);
                pc = (PCV + 1) & 0xffff;
                PCV = pc;
                X.prefetchpc = pc;
                if (is16 && (pc & 1)) {
                        X.prefetchqueue[0] = rbyte((cpu_state.seg_cs.base + pc) & 0xfffff);
                        X.prefetchpc = (pc + 1) & 0xffff;
                        X.prefetchw = 1;
                }
        } else {
                uint8_t *q = X.prefetchqueue;
                temp = q[0];
                q[0] = q[1];
                q[1] = q[2];
                q[2] = q[3];
                q[3] = q[4];
                q[4] = q[5];
                X.prefetchw--;
                X.fetchcycles -= 4;
                PCV = (PCV + 1) & 0xffff;
        }
        return temp;
}

static void prefetch_fill(void) {
        if (is16 && !(X.prefetchpc & 1)) {
                X.prefetchqueue[X.prefetchw] = rbyte((cpu_state.seg_cs.base + X.prefetchpc) & 0xfffff);
                X.prefetchpc = (X.prefetchpc + 1) & 0xffff;
                X.prefetchw++;
        }
        if (X.prefetchw < 6) {
                X.prefetchqueue[X.prefetchw] = rbyte((cpu_state.seg_cs.base + X.prefetchpc) & 0xfffff);
                X.prefetchpc = (X.prefetchpc + 1) & 0xffff;
                X.prefetchw++;
        }
}

/*c idle bus clocks: prefetch a bus cycle for every 4 of them, as 808x.c
  does.*/
static void FETCHADD(int c) {
        int d, limit, f;
        if (c < 0)
                return;
        if (X.prefetchw > (is16 ? 4 : 3))
                return;
        d = c + (X.fetchcycles & 3);
        limit = is16 ? 6 : 4;
        while (d > 3 && X.prefetchw < limit) {
                d -= 4;
                prefetch_fill();
        }
        f = X.fetchcycles + c;
        if (f > 16)
                f = 16;
        X.fetchcycles = f;
}

static void FETCHCLEAR(void) {
        X.prefetchpc = PCV & 0xffff;
        X.prefetchw = 0;
        X.memcycs = X.cycdiff - CYC;
        X.fetchclocks = 0;
}

static int getword(void) {
        int lo = FETCH();
        return lo | (FETCH() << 8);
}

/* ---- Registers and ModR/M operands ---- */

static int getr8(int r) { return r >= 4 ? R[r - 4].b.h : R[r].b.l; }
static void setr8(int r, int v) {
        if (r >= 4)
                R[r - 4].b.h = v & 0xff;
        else
                R[r].b.l = v & 0xff;
}

/*The segment of a data access that a prefix can override*/
static uint32_t dseg(void) { return seg_ovr >= 0 ? (uint32_t)seg_ovr : cpu_state.seg_ds.base; }

static void fetchea(void) {
        int ea;
        modrm = FETCH();
        reg_ = (modrm >> 3) & 7;
        mod_ = modrm >> 6;
        rm_ = modrm & 7;
        if (mod_ == 3)
                return;
        if (mod_ == 0 && rm_ == 6) {
                ea = getword();
                ea_seg = cpu_state.seg_ds.base;
        } else {
                if (mod_ == 0)
                        ea = 0;
                else if (mod_ == 1)
                        ea = sx8(FETCH());
                else
                        ea = getword();
                ea += R[ea_base[rm_]].w;
                if (ea_index[rm_] >= 0)
                        ea += R[ea_index[rm_]].w;
                ea_seg = ea_ss[rm_] ? cpu_state.seg_ss.base : cpu_state.seg_ds.base;
        }
        if (seg_ovr >= 0)
                ea_seg = (uint32_t)seg_ovr;
        ea_off = ea & 0xffff;
}

static int geteab(void) { return mod_ == 3 ? getr8(rm_) : rmb(ea_seg, ea_off); }
static int geteaw(void) { return mod_ == 3 ? R[rm_].w : rmw(ea_seg, ea_off); }
static void seteab(int v) {
        if (mod_ == 3)
                setr8(rm_, v);
        else
                wmb(ea_seg, ea_off, v);
}
static void seteaw(int v) {
        if (mod_ == 3)
                R[rm_].w = v & 0xffff;
        else
                wmw(ea_seg, ea_off, v);
}
/*The word after the memory operand (far pointers, BOUND)*/
static int geteaw2(void) { return rmw(ea_seg, (ea_off + 2) & 0xffff); }

/* ---- Flags ---- */

static void setznp8(int v) { FL = (FL & ~0xc4) | znp8[v & 0xff]; }

/*a + b (+ carry) = r: the flags of an addition, returns the result*/
static int add8(int a, int b, int r) {
        int res = r & 0xff;
        int f = (FL & NOT_ARITH) | znp8[res];
        if (r > 0xff)
                f |= C_FLAG;
        if ((a ^ res) & (b ^ res) & 0x80)
                f |= V_FLAG;
        if ((a ^ b ^ res) & 0x10)
                f |= A_FLAG;
        FL = f;
        return res;
}
static int add16(int a, int b, int r) {
        int res = r & 0xffff;
        int f = (FL & NOT_ARITH) | znp16[res];
        if (r > 0xffff)
                f |= C_FLAG;
        if ((a ^ res) & (b ^ res) & 0x8000)
                f |= V_FLAG;
        if ((a ^ b ^ res) & 0x10)
                f |= A_FLAG;
        FL = f;
        return res;
}
/*a - b (- borrow) = r*/
static int sub8(int a, int b, int r) {
        int res = r & 0xff;
        int f = (FL & NOT_ARITH) | znp8[res];
        if (r < 0)
                f |= C_FLAG;
        if ((a ^ b) & (a ^ res) & 0x80)
                f |= V_FLAG;
        if ((a ^ b ^ res) & 0x10)
                f |= A_FLAG;
        FL = f;
        return res;
}
static int sub16(int a, int b, int r) {
        int res = r & 0xffff;
        int f = (FL & NOT_ARITH) | znp16[res];
        if (r < 0)
                f |= C_FLAG;
        if ((a ^ b) & (a ^ res) & 0x8000)
                f |= V_FLAG;
        if ((a ^ b ^ res) & 0x10)
                f |= A_FLAG;
        FL = f;
        return res;
}
static int logic8(int r) {
        FL = (FL & NOT_ARITH) | znp8[r];
        return r;
}
static int logic16(int r) {
        FL = (FL & NOT_ARITH) | znp16[r];
        return r;
}

/*The eight ALU operations of opcodes 00-3F and 80-83. They set the flags
  and return the result (op 7, CMP, stores nothing).*/
static int alu8(int op, int a, int b) {
        switch (op) {
        case 0:
                return add8(a, b, a + b);
        case 1:
                return logic8(a | b);
        case 2:
                return add8(a, b, a + b + carry_in);
        case 3:
                return sub8(a, b, a - b - carry_in);
        case 4:
                return logic8(a & b);
        case 5:
                return sub8(a, b, a - b);
        case 6:
                return logic8(a ^ b);
        default:
                return sub8(a, b, a - b);
        }
}
static int alu16(int op, int a, int b) {
        switch (op) {
        case 0:
                return add16(a, b, a + b);
        case 1:
                return logic16(a | b);
        case 2:
                return add16(a, b, a + b + carry_in);
        case 3:
                return sub16(a, b, a - b - carry_in);
        case 4:
                return logic16(a & b);
        case 5:
                return sub16(a, b, a - b);
        case 6:
                return logic16(a ^ b);
        default:
                return sub16(a, b, a - b);
        }
}

static int inc8(int v) {
        int c = FL & C_FLAG;
        int r = add8(v, 1, v + 1);
        FL = (FL & ~C_FLAG) | c;
        return r;
}
static int dec8(int v) {
        int c = FL & C_FLAG;
        int r = sub8(v, 1, v - 1);
        FL = (FL & ~C_FLAG) | c;
        return r;
}
static int inc16(int v) {
        int c = FL & C_FLAG;
        int r = add16(v, 1, v + 1);
        FL = (FL & ~C_FLAG) | c;
        return r;
}
static int dec16(int v) {
        int c = FL & C_FLAG;
        int r = sub16(v, 1, v - 1);
        FL = (FL & ~C_FLAG) | c;
        return r;
}

/*Shifts and rotates (sub is the ModR/M reg field) of v, n times (1 to 31),
  on w bits; returns the result.*/
static int shift(int sub, int v, int n, int w) {
        int top = w == 8 ? 0x80 : 0x8000;
        int mask = w == 8 ? 0xff : 0xffff;
        int f = FL;
        int cf = f & C_FLAG;
        int i;

        switch (sub) {
        case 0: /*ROL*/
                for (i = 0; i < n; i++) {
                        cf = (v & top) ? 1 : 0;
                        v = ((v << 1) & mask) | cf;
                }
                f = (f & ~(C_FLAG | V_FLAG)) | cf;
                if (((v & top) != 0) != (cf != 0))
                        f |= V_FLAG;
                break;
        case 1: /*ROR*/
                for (i = 0; i < n; i++) {
                        cf = v & 1;
                        v >>= 1;
                        if (cf)
                                v |= top;
                }
                f = (f & ~(C_FLAG | V_FLAG)) | cf;
                if (((v & top) != 0) != ((v & (top >> 1)) != 0))
                        f |= V_FLAG;
                break;
        case 2: /*RCL*/
                for (i = 0; i < n; i++) {
                        int out = (v & top) ? 1 : 0;
                        v = ((v << 1) & mask) | cf;
                        cf = out;
                }
                f = (f & ~(C_FLAG | V_FLAG)) | cf;
                if (((v & top) != 0) != (cf != 0))
                        f |= V_FLAG;
                break;
        case 3: /*RCR*/
                for (i = 0; i < n; i++) {
                        int out = v & 1;
                        v >>= 1;
                        if (cf)
                                v |= top;
                        cf = out;
                }
                f = (f & ~(C_FLAG | V_FLAG)) | cf;
                if (((v & top) != 0) != ((v & (top >> 1)) != 0))
                        f |= V_FLAG;
                break;
        case 4: /*SHL*/
                for (i = 0; i < n; i++) {
                        cf = (v & top) ? 1 : 0;
                        v = (v << 1) & mask;
                }
                f = (f & NOT_ARITH) | (w == 8 ? znp8[v] : znp16[v]) | cf;
                if (((v & top) != 0) != (cf != 0))
                        f |= V_FLAG;
                break;
        case 5: /*SHR: OF is the top bit of the operand*/
        {
                int of = (v & top) ? V_FLAG : 0;
                for (i = 0; i < n; i++) {
                        cf = v & 1;
                        v >>= 1;
                }
                f = (f & NOT_ARITH) | (w == 8 ? znp8[v] : znp16[v]) | cf | of;
                break;
        }
        default: /*SAR*/
        {
                int sign = v & top;
                for (i = 0; i < n; i++) {
                        cf = v & 1;
                        v = (v >> 1) | sign;
                }
                f = (f & NOT_ARITH) | (w == 8 ? znp8[v] : znp16[v]) | cf;
                break;
        }
        }
        FL = f;
        return v;
}

/* ---- The integrated peripherals' register block (see the warnings at the
   top): registers that read back what was written, and the relocation
   register, which moves the block and holds the ESC trap bit. ---- */

static uint16_t pcb[128];
static int pcb_port = 0xff00; /*first I/O port of the block*/
static int esc_trap;
static int warned_memory_pcb;

static void pcb_reset(void) {
        memset(pcb, 0, sizeof(pcb));
        pcb[0x7f] = 0x20ff; /*relocation register (FEh)*/
        pcb[0x50] = 0xfffb; /*UMCS (A0h)*/
        pcb_port = 0xff00;
        esc_trap = 0;
}

static int in_pcb(int port) { return (port & 0xff00) == pcb_port; }

static void pcb_write(int port, int v) {
        int r = (port & 0xfe) >> 1;
        pcb[r] = v;
        if (r == 0x7f) {
                esc_trap = (v & 0x8000) != 0;
                if ((v & 0x1000) && !warned_memory_pcb) {
                        pclog("186: the peripheral control block cannot be moved into memory space; it stays in I/O space\n");
                        warned_memory_pcb = 1;
                }
                /*In I/O space only R15-R8 count: a port is 16 bits.*/
                pcb_port = (v << 8) & 0xff00;
        }
}

/*Port reads and writes, with the block taking its ports*/
static int in8(int port) {
        if (in_pcb(port)) {
                int v = pcb[(port & 0xfe) >> 1];
                if (port & 1)
                        return v >> 8;
                return v & 0xff;
        }
        return inb(port);
}
static int in16(int port) {
        int lo;
        if (in_pcb(port))
                return pcb[(port & 0xfe) >> 1];
        lo = inb(port);
        return lo | (inb((port + 1) & 0xffff) << 8);
}
/*A byte write to the block writes the whole register: v16 is what the CPU
  has on its internal bus (AX for OUT AL).*/
static void out8(int port, int v, int v16) {
        if (in_pcb(port)) {
                pcb_write(port, v16);
                return;
        }
        outb(port, v);
}
static void out16(int port, int v) {
        if (in_pcb(port)) {
                pcb_write(port, v);
                return;
        }
        outb(port, v & 0xff);
        outb((port + 1) & 0xffff, v >> 8);
}

/* ---- Timer, stack and interrupts ---- */

static void clockhardware(void) {
        int diff = X.cycdiff - CYC - X.current_diff;
        uint64_t frac;
        X.current_diff += diff;
        frac = X.tsc_frac + (uint64_t)(int64_t)diff * xt_cpu_multi;
        tsc += frac >> 32;
        X.tsc_frac = frac & 0xffffffff;
        if ((int32_t)(timer_target - (uint32_t)tsc) <= 0)
                timer_process();
}

static int irq_pending(void) {
        return ((FL & I_FLAG) && (pic.pend & ~pic.mask)) || (nmi && nmi_enable && nmi_mask);
}

static void push(int v) {
        int sp = (R[4].w - 2) & 0xffff;
        wmw(cpu_state.seg_ss.base, sp, v);
        R[4].w = sp;
}
static int pop(void) {
        int sp = R[4].w;
        int v = rmw(cpu_state.seg_ss.base, sp);
        R[4].w = (sp + 2) & 0xffff;
        return v;
}

/*Push the flags, CS and the return address, and go to the vector.*/
static void interrupt(int vector, uint32_t ret) {
        int seg;
        push(FL | 0xf000);
        push(cpu_state.seg_cs.seg);
        push(ret);
        FL &= NOT_IT;
        PCV = rmw(0, vector * 4);
        seg = rmw(0, vector * 4 + 2);
        loadcs(seg);
        FETCHCLEAR();
}

/*Exceptions. Intel's 80C186 manuals (80C186XL/80C188XL User's Manual,
  2.3.1.3) make the ESC opcode exception (7) a fault, whose return address is
  the faulting instruction (its first prefix, says the Hardware Reference
  Manual), and the divide error (0), array bounds (5) and invalid opcode (6)
  exceptions traps, whose return address is the next instruction: here, the
  byte after what the CPU has fetched of the instruction (the V20 suite shows
  the same for BOUND).*/
static void fault(int vector) {
        interrupt(vector, ins_start);
        cyc(45);
}
static void trap_exc(int vector) {
        interrupt(vector, PCV);
        cyc(45);
}
static void invalid(void) { trap_exc(6); }

static void jump(int ip, int c) {
        PCV = ip & 0xffff;
        cyc(c - JUMP_FETCH);
        FETCHCLEAR();
}

static int delta(int n) { return (FL & D_FLAG) ? -n : n; }

/*reg/mem clocks; words is the number of word memory transfers when the
  operand is in memory (the 80188's "*")*/
static void rm_cyc(int reg_c, int mem_c, int words) {
        if (mod_ == 3)
                cyc(reg_c);
        else
                cycw(mem_c, words);
}

static void push_seg(x86seg *seg) {
        push(seg->seg);
        cyc2(9, 13);
}
static void pop_seg(x86seg *seg) {
        loadseg(pop(), seg);
        cyc2(8, 12);
        X.noint = 1;
}

static void imul_imm(int b) {
        int a = sx16(geteaw());
        int p = a * b;
        int hi = p >> 15;
        int f = FL & ~(C_FLAG | V_FLAG | Z_FLAG);
        R[reg_].w = p & 0xffff;
        if (hi != 0 && hi != -1)
                f |= C_FLAG | V_FLAG;
        if (p == 0)
                f |= Z_FLAG;
        FL = f;
}

/* ---- String instructions. Each element function does one element; rep()
   runs it CX times (or while ZF says so), stopping at an interrupt or at the
   end of the slice and starting again from the first prefix, as the 80186
   does. ---- */

static void movs8(void) {
        int v = rmb(dseg(), R[6].w), d;
        wmb(cpu_state.seg_es.base, R[7].w, v);
        d = delta(1);
        R[6].w = (R[6].w + d) & 0xffff;
        R[7].w = (R[7].w + d) & 0xffff;
}
static void movs16(void) {
        int v = rmw(dseg(), R[6].w), d;
        wmw(cpu_state.seg_es.base, R[7].w, v);
        d = delta(2);
        R[6].w = (R[6].w + d) & 0xffff;
        R[7].w = (R[7].w + d) & 0xffff;
}
static void cmps8(void) {
        int a = rmb(dseg(), R[6].w);
        int b = rmb(cpu_state.seg_es.base, R[7].w), d;
        sub8(a, b, a - b);
        d = delta(1);
        R[6].w = (R[6].w + d) & 0xffff;
        R[7].w = (R[7].w + d) & 0xffff;
}
static void cmps16(void) {
        int a = rmw(dseg(), R[6].w);
        int b = rmw(cpu_state.seg_es.base, R[7].w), d;
        sub16(a, b, a - b);
        d = delta(2);
        R[6].w = (R[6].w + d) & 0xffff;
        R[7].w = (R[7].w + d) & 0xffff;
}
static void stos8(void) {
        wmb(cpu_state.seg_es.base, R[7].w, R[0].b.l);
        R[7].w = (R[7].w + delta(1)) & 0xffff;
}
static void stos16(void) {
        wmw(cpu_state.seg_es.base, R[7].w, R[0].w);
        R[7].w = (R[7].w + delta(2)) & 0xffff;
}
static void lods8(void) {
        R[0].b.l = rmb(dseg(), R[6].w);
        R[6].w = (R[6].w + delta(1)) & 0xffff;
}
static void lods16(void) {
        R[0].w = rmw(dseg(), R[6].w);
        R[6].w = (R[6].w + delta(2)) & 0xffff;
}
static void scas8(void) {
        int b = rmb(cpu_state.seg_es.base, R[7].w);
        sub8(R[0].b.l, b, R[0].b.l - b);
        R[7].w = (R[7].w + delta(1)) & 0xffff;
}
static void scas16(void) {
        int b = rmw(cpu_state.seg_es.base, R[7].w);
        sub16(R[0].w, b, R[0].w - b);
        R[7].w = (R[7].w + delta(2)) & 0xffff;
}
static void ins8(void) {
        int v = in8(R[2].w);
        wmb(cpu_state.seg_es.base, R[7].w, v);
        R[7].w = (R[7].w + delta(1)) & 0xffff;
}
static void ins16(void) {
        int v = in16(R[2].w);
        wmw(cpu_state.seg_es.base, R[7].w, v);
        R[7].w = (R[7].w + delta(2)) & 0xffff;
}
static void outs8(void) {
        int v = rmb(dseg(), R[6].w);
        out8(R[2].w, v, v);
        R[6].w = (R[6].w + delta(1)) & 0xffff;
}
static void outs16(void) {
        int v = rmw(dseg(), R[6].w);
        out16(R[2].w, v);
        R[6].w = (R[6].w + delta(2)) & 0xffff;
}

/*elem: one element; cmp: whether ZF ends the repeat (CMPS, SCAS); base,
  per: the datasheet's "base + per * n"; words: word memory transfers per
  element (for the 80188)*/
static void rep(void (*elem)(void), int cmp, int base, int per, int words) {
        cycw(base, 0);
        while (R[1].w != 0) {
                X.memcycs = 0;
                elem();
                R[1].w = (R[1].w - 1) & 0xffff;
                cycw(per, words);
                clockhardware();
                FETCHADD(per - X.memcycs);
                if (cmp && ((FL & Z_FLAG) != 0) != (rep_mode == 0xf3))
                        break;
                if (R[1].w != 0 && (CYC <= 0 || irq_pending())) {
                        PCV = ins_start;
                        FETCHCLEAR();
                        return;
                }
        }
}

/*A string instruction: once, or repeated by a REP prefix*/
static void string_op(void (*elem)(void), int cmp, int once, int base, int per, int words) {
        if (rep_mode != 0)
                rep(elem, cmp, base, per, words);
        else {
                elem();
                cycw(once, words);
        }
}

/*70-7F: conditional jumps*/
static int condition(int cc, int f) {
        int n = (f & N_FLAG) != 0, v = (f & V_FLAG) != 0;
        switch (cc) {
        case 0x0:
                return (f & V_FLAG) != 0;
        case 0x1:
                return (f & V_FLAG) == 0;
        case 0x2:
                return (f & C_FLAG) != 0;
        case 0x3:
                return (f & C_FLAG) == 0;
        case 0x4:
                return (f & Z_FLAG) != 0;
        case 0x5:
                return (f & Z_FLAG) == 0;
        case 0x6:
                return (f & (C_FLAG | Z_FLAG)) != 0;
        case 0x7:
                return (f & (C_FLAG | Z_FLAG)) == 0;
        case 0x8:
                return (f & N_FLAG) != 0;
        case 0x9:
                return (f & N_FLAG) == 0;
        case 0xa:
                return (f & P_FLAG) != 0;
        case 0xb:
                return (f & P_FLAG) == 0;
        case 0xc:
                return n != v;
        case 0xd:
                return n == v;
        case 0xe:
                return (f & Z_FLAG) != 0 || n != v;
        default:
                return !((f & Z_FLAG) != 0 || n != v);
        }
}

static x86seg *sreg(int r) {
        switch (r & 3) {
        case 0:
                return &cpu_state.seg_es;
        case 1:
                return &cpu_state.seg_cs;
        case 2:
                return &cpu_state.seg_ss;
        default:
                return &cpu_state.seg_ds;
        }
}

/*C0/C1, D0-D3: shifts and rotates*/
static void shift_rm8(int n, int reg_c, int mem_c) {
        int t = geteab();
        if (n != 0)
                seteab(shift(reg_, t, n, 8));
        rm_cyc(reg_c + n, mem_c + n, 0);
}
static void shift_rm16(int n, int reg_c, int mem_c) {
        int t = geteaw();
        if (n != 0)
                seteaw(shift(reg_, t, n, 16));
        rm_cyc(reg_c + n, mem_c + n, 2);
}
/*D0-D3 /6 (SETMO on the 8086) is not documented for the 80186*/
static int shift_ok(void) {
        if (reg_ == 6) {
                invalid();
                return 0;
        }
        return 1;
}

static void load_far(x86seg *seg) {
        int off, s;
        fetchea();
        if (mod_ == 3) {
                invalid();
                return;
        }
        off = geteaw();
        s = geteaw2();
        R[reg_].w = off;
        loadseg(s, seg);
        cyc2(18, 26);
}

static void divide_error(void) { interrupt(0, PCV); }

/*F6/F7: TEST, NOT, NEG, MUL, IMUL, DIV, IDIV

  Intel leaves SF, ZF, AF and PF undefined after MUL and IMUL, but the Intel
  chips do change ZF, and the NEC V20/V30 leave it as it was. CPU detection
  programs (CheckIt, and the classic "xor al,al; mov al,40h; mul al; jz nec"
  test) tell the NEC chips apart that way, so the 80186 sets ZF from the
  whole product, as the 808x core does.*/
static void group_f6(void) {
        int t, sub;
        fetchea();
        t = geteab();
        sub = reg_;
        switch (sub) {
        case 0:
        case 1: /*TEST Eb,imm8*/
                logic8(t & FETCH());
                rm_cyc(4, 10, 0);
                break;
        case 2: /*NOT*/
                seteab(~t & 0xff);
                rm_cyc(3, 10, 0);
                break;
        case 3: /*NEG*/
                seteab(sub8(0, t, -t));
                rm_cyc(3, 10, 0);
                break;
        case 4: /*MUL*/
        {
                int p = R[0].b.l * t;
                int f;
                R[0].w = p;
                f = FL & ~(C_FLAG | V_FLAG | Z_FLAG);
                if (R[0].b.h != 0)
                        f |= C_FLAG | V_FLAG;
                if (p == 0)
                        f |= Z_FLAG;
                FL = f;
                rm_cyc(27, 33, 0);
                break;
        }
        case 5: /*IMUL*/
        {
                int p = sx8(R[0].b.l) * sx8(t);
                int f;
                R[0].w = p & 0xffff;
                f = FL & ~(C_FLAG | V_FLAG | Z_FLAG);
                if (p < -128 || p > 127)
                        f |= C_FLAG | V_FLAG;
                if (p == 0)
                        f |= Z_FLAG;
                FL = f;
                rm_cyc(27, 33, 0);
                break;
        }
        case 6: /*DIV*/
        {
                int ax = R[0].w;
                rm_cyc(29, 35, 0);
                if (t == 0 || ax / t > 0xff) {
                        divide_error();
                        return;
                }
                R[0].b.h = ax % t;
                R[0].b.l = ax / t;
                break;
        }
        default: /*IDIV*/
        {
                int a = sx16(R[0].w), d = sx8(t), q;
                rm_cyc(48, 54, 0);
                if (d == 0) {
                        divide_error();
                        return;
                }
                q = a / d;
                if (q > 127 || q < -128) {
                        divide_error();
                        return;
                }
                R[0].b.h = (a - q * d) & 0xff;
                R[0].b.l = q & 0xff;
                break;
        }
        }
}

static void group_f7(void) {
        int t, sub;
        fetchea();
        t = geteaw();
        sub = reg_;
        switch (sub) {
        case 0:
        case 1: /*TEST Ew,imm16*/
                logic16(t & getword());
                rm_cyc(4, 10, 1);
                break;
        case 2: /*NOT*/
                seteaw(~t & 0xffff);
                rm_cyc(3, 10, 2);
                break;
        case 3: /*NEG*/
                seteaw(sub16(0, t, -t));
                rm_cyc(3, 10, 2);
                break;
        case 4: /*MUL*/
        {
                uint32_t p = (uint32_t)R[0].w * (uint32_t)t;
                int f;
                R[0].w = p & 0xffff;
                R[2].w = p >> 16;
                f = FL & ~(C_FLAG | V_FLAG | Z_FLAG);
                if (R[2].w != 0)
                        f |= C_FLAG | V_FLAG;
                if (p == 0)
                        f |= Z_FLAG;
                FL = f;
                rm_cyc(36, 42, 1);
                break;
        }
        case 5: /*IMUL*/
        {
                int p = sx16(R[0].w) * sx16(t);
                int f;
                R[0].w = p & 0xffff;
                R[2].w = (p >> 16) & 0xffff;
                f = FL & ~(C_FLAG | V_FLAG | Z_FLAG);
                if (p < -32768 || p > 32767)
                        f |= C_FLAG | V_FLAG;
                if (p == 0)
                        f |= Z_FLAG;
                FL = f;
                rm_cyc(36, 42, 1);
                break;
        }
        case 6: /*DIV*/
        {
                uint32_t n = ((uint32_t)R[2].w << 16) | R[0].w;
                rm_cyc(38, 44, 1);
                if (t == 0 || n / (uint32_t)t > 0xffff) {
                        divide_error();
                        return;
                }
                R[2].w = n % (uint32_t)t;
                R[0].w = n / (uint32_t)t;
                break;
        }
        default: /*IDIV*/
        {
                int64_t n = (int32_t)(((uint32_t)R[2].w << 16) | R[0].w);
                int64_t d = sx16(t), q;
                rm_cyc(57, 63, 1);
                if (d == 0) {
                        divide_error();
                        return;
                }
                q = n / d;
                if (q > 32767 || q < -32768) {
                        divide_error();
                        return;
                }
                R[2].w = (n - q * d) & 0xffff;
                R[0].w = q & 0xffff;
                break;
        }
        }
}

static void group_ff(void) {
        int sub;
        fetchea();
        sub = reg_;
        switch (sub) {
        case 0: /*INC Ew*/
                seteaw(inc16(geteaw()));
                rm_cyc(3, 15, 2);
                break;
        case 1: /*DEC Ew*/
                seteaw(dec16(geteaw()));
                rm_cyc(3, 15, 2);
                break;
        case 2: /*CALL Ew*/
        {
                int target = geteaw();
                push(PCV);
                if (mod_ == 3)
                        jump(target, is16 ? 13 : 17);
                else
                        jump(target, is16 ? 19 : 27);
                break;
        }
        case 3: /*CALL far Ep*/
        {
                int off, seg;
                if (mod_ == 3) {
                        invalid();
                        return;
                }
                off = geteaw();
                seg = geteaw2();
                push(cpu_state.seg_cs.seg);
                push(PCV);
                loadcs(seg);
                jump(off, is16 ? 38 : 54);
                break;
        }
        case 4: /*JMP Ew*/
        {
                int target = geteaw();
                if (mod_ == 3)
                        jump(target, 11);
                else
                        jump(target, is16 ? 17 : 21);
                break;
        }
        case 5: /*JMP far Ep*/
        {
                int off, seg;
                if (mod_ == 3) {
                        invalid();
                        return;
                }
                off = geteaw();
                seg = geteaw2();
                loadcs(seg);
                jump(off, is16 ? 26 : 34);
                break;
        }
        case 6: /*PUSH Ew (PUSH SP pushes the new SP, as on the 8086)*/
        {
                int sp = (R[4].w - 2) & 0xffff;
                int v;
                R[4].w = sp;
                v = geteaw();
                wmw(cpu_state.seg_ss.base, sp, v);
                if (mod_ == 3)
                        cyc2(10, 14);
                else
                        cyc2(16, 20);
                break;
        }
        default:
                invalid();
                break;
        }
}

/*One opcode. Prefixes fetch the next byte and run it, as part of the same
  instruction.*/
static void run_op(int op);

static void next_op(void) { run_op(FETCH()); }

static void run_op(int op) {
        /*00-3F: the ALU rows*/
        if (op < 0x40 && (op & 7) < 6) {
                int alu = op >> 3, r;
                switch (op & 7) {
                case 0: /*op Eb,Gb*/
                        fetchea();
                        r = geteab();
                        r = alu8(alu, r, getr8(reg_));
                        if (alu != 7)
                                seteab(r);
                        rm_cyc(3, 10, 0);
                        break;
                case 1: /*op Ew,Gw*/
                        fetchea();
                        r = geteaw();
                        r = alu16(alu, r, R[reg_].w);
                        if (alu != 7)
                                seteaw(r);
                        rm_cyc(3, 10, alu == 7 ? 1 : 2);
                        break;
                case 2: /*op Gb,Eb*/
                        fetchea();
                        r = geteab();
                        r = alu8(alu, getr8(reg_), r);
                        if (alu != 7)
                                setr8(reg_, r);
                        rm_cyc(3, 10, 0);
                        break;
                case 3: /*op Gw,Ew*/
                        fetchea();
                        r = geteaw();
                        r = alu16(alu, R[reg_].w, r);
                        if (alu != 7)
                                R[reg_].w = r;
                        rm_cyc(3, 10, 1);
                        break;
                case 4: /*op AL,imm8*/
                        r = FETCH();
                        r = alu8(alu, R[0].b.l, r);
                        if (alu != 7)
                                R[0].b.l = r;
                        cyc(3);
                        break;
                case 5: /*op AX,imm16*/
                        r = getword();
                        r = alu16(alu, R[0].w, r);
                        if (alu != 7)
                                R[0].w = r;
                        cyc(4);
                        break;
                }
                return;
        }
        if (op >= 0x40 && op < 0x60) {
                int r = op & 7;
                switch (op & 0x18) {
                case 0x00: /*INC r16*/
                        R[r].w = inc16(R[r].w);
                        cyc(3);
                        break;
                case 0x08: /*DEC r16*/
                        R[r].w = dec16(R[r].w);
                        cyc(3);
                        break;
                case 0x10: /*PUSH r16 (PUSH SP pushes the new SP, as on the 8086)*/
                {
                        int sp = (R[4].w - 2) & 0xffff;
                        R[4].w = sp;
                        wmw(cpu_state.seg_ss.base, sp, R[r].w);
                        cyc2(10, 14);
                        break;
                }
                default: /*POP r16*/
                        R[r].w = pop();
                        cyc2(10, 14);
                        break;
                }
                return;
        }
        if (op >= 0x70 && op < 0x80) { /*Jcc*/
                int offset = sx8(FETCH());
                if (condition(op & 15, FL))
                        jump(PCV + offset, 13);
                else
                        cyc(4);
                return;
        }
        if (op >= 0x91 && op < 0x98) { /*XCHG AX,r16*/
                int r = op & 7, t = R[0].w;
                R[0].w = R[r].w;
                R[r].w = t;
                cyc(3);
                return;
        }
        if (op >= 0xb0 && op < 0xb8) { /*MOV r8,imm8*/
                setr8(op & 7, FETCH());
                cyc(3);
                return;
        }
        if (op >= 0xb8 && op < 0xc0) { /*MOV r16,imm16*/
                R[op & 7].w = getword();
                cyc(4);
                return;
        }
        if (op >= 0xd8 && op < 0xe0) { /*ESC: to the 8087 (run by MetaPC's x87 code), or interrupt 7*/
                if (esc_trap) {
                        fault(7);
                        return;
                }
                fetchea();
                if (fpu_on) {
                        cpu_state.rm_data.rm_mod_reg.rm = rm_;
                        cpu_state.rm_data.rm_mod_reg.mod = mod_;
                        cpu_state.rm_data.rm_mod_reg.reg = reg_;
                        easeg = ea_seg;
                        cpu_state.eaaddr = ea_off;
                        cpu808x_fpu_op(op, modrm);
                } else if (mod_ != 3)
                        rmb(ea_seg, ea_off); /*the operand is read for the coprocessor*/
                cyc(6);
                return;
        }

        switch (op) {
        case 0x06:
                push_seg(&cpu_state.seg_es);
                break;
        case 0x07:
                pop_seg(&cpu_state.seg_es);
                break;
        case 0x0e:
                push_seg(&cpu_state.seg_cs);
                break;
        case 0x0f: /*POP CS on the 8086*/
                invalid();
                break;
        case 0x16:
                push_seg(&cpu_state.seg_ss);
                break;
        case 0x17:
                pop_seg(&cpu_state.seg_ss);
                break;
        case 0x1e:
                push_seg(&cpu_state.seg_ds);
                break;
        case 0x1f:
                pop_seg(&cpu_state.seg_ds);
                break;

        /*DAA and DAS as on the 8086: with AF set, the second adjustment
          happens above 9Fh rather than 99h.*/
        case 0x27: /*DAA*/
        {
                int al = R[0].b.l, cf = FL & C_FLAG, af = FL & A_FLAG;
                int f = FL & ~(A_FLAG | C_FLAG);
                if ((al & 0xf) > 9 || af) {
                        R[0].b.l = (R[0].b.l + 6) & 0xff;
                        f |= A_FLAG;
                }
                if (al > (af ? 0x9f : 0x99) || cf) {
                        R[0].b.l = (R[0].b.l + 0x60) & 0xff;
                        f |= C_FLAG;
                }
                FL = f;
                setznp8(R[0].b.l);
                cyc(4);
                break;
        }
        case 0x2f: /*DAS*/
        {
                int al = R[0].b.l, cf = FL & C_FLAG, af = FL & A_FLAG;
                int f = FL & ~(A_FLAG | C_FLAG);
                if ((al & 0xf) > 9 || af) {
                        R[0].b.l = (R[0].b.l - 6) & 0xff;
                        f |= A_FLAG;
                }
                if (al > (af ? 0x9f : 0x99) || cf) {
                        R[0].b.l = (R[0].b.l - 0x60) & 0xff;
                        f |= C_FLAG;
                }
                FL = f;
                setznp8(R[0].b.l);
                cyc(4);
                break;
        }
        case 0x37: /*AAA*/
                if ((R[0].b.l & 0xf) > 9 || (FL & A_FLAG)) {
                        R[0].b.l = (R[0].b.l + 6) & 0xff;
                        R[0].b.h = (R[0].b.h + 1) & 0xff;
                        FL |= A_FLAG | C_FLAG;
                } else
                        FL &= ~(A_FLAG | C_FLAG);
                R[0].b.l &= 0xf;
                cyc(8);
                break;
        case 0x3f: /*AAS*/
                if ((R[0].b.l & 0xf) > 9 || (FL & A_FLAG)) {
                        R[0].b.l = (R[0].b.l - 6) & 0xff;
                        R[0].b.h = (R[0].b.h - 1) & 0xff;
                        FL |= A_FLAG | C_FLAG;
                } else
                        FL &= ~(A_FLAG | C_FLAG);
                R[0].b.l &= 0xf;
                cyc(7);
                break;

        case 0x60: /*PUSHA*/
        {
                int sp = R[4].w;
                push(R[0].w);
                push(R[1].w);
                push(R[2].w);
                push(R[3].w);
                push(sp);
                push(R[5].w);
                push(R[6].w);
                push(R[7].w);
                cyc2(36, 68);
                break;
        }
        case 0x61: /*POPA (the SP it pops is dropped)*/
                R[7].w = pop();
                R[6].w = pop();
                R[5].w = pop();
                pop();
                R[3].w = pop();
                R[2].w = pop();
                R[1].w = pop();
                R[0].w = pop();
                cyc2(51, 83);
                break;
        case 0x62: /*BOUND Gw,Ma*/
        {
                int low, high, v;
                fetchea();
                if (mod_ == 3) {
                        invalid();
                        break;
                }
                low = sx16(geteaw());
                high = sx16(geteaw2());
                v = sx16(R[reg_].w);
                cycw(34, 2);
                if (v < low || v > high)
                        trap_exc(5);
                break;
        }
        case 0x63:
        case 0x64:
        case 0x65:
        case 0x66:
        case 0x67:
                invalid();
                break;
        case 0x68: /*PUSH imm16*/
                push(getword());
                cyc2(10, 14);
                break;
        case 0x6a: /*PUSH imm8, sign-extended*/
                push(sx8(FETCH()) & 0xffff);
                cyc2(10, 14);
                break;
        case 0x69: /*IMUL Gw,Ew,imm16*/
                fetchea();
                imul_imm(sx16(getword()));
                rm_cyc(24, 31, 1);
                break;
        case 0x6b: /*IMUL Gw,Ew,imm8*/
                fetchea();
                imul_imm(sx8(FETCH()));
                rm_cyc(24, 31, 1);
                break;

        case 0x6c:
                string_op(ins8, 0, 14, 8, 8, 0);
                break;
        case 0x6d:
                string_op(ins16, 0, 14, 8, 8, 1);
                break;
        case 0x6e:
                string_op(outs8, 0, 14, 8, 8, 0);
                break;
        case 0x6f:
                string_op(outs16, 0, 14, 8, 8, 1);
                break;
        case 0xa4:
                string_op(movs8, 0, 14, 8, 8, 0);
                break;
        case 0xa5:
                string_op(movs16, 0, 14, 8, 8, 2);
                break;
        case 0xa6:
                string_op(cmps8, 1, 22, 5, 22, 0);
                break;
        case 0xa7:
                string_op(cmps16, 1, 22, 5, 22, 2);
                break;
        case 0xaa:
                string_op(stos8, 0, 10, 6, 9, 0);
                break;
        case 0xab:
                string_op(stos16, 0, 10, 6, 9, 1);
                break;
        case 0xac:
                string_op(lods8, 0, 12, 6, 11, 0);
                break;
        case 0xad:
                string_op(lods16, 0, 12, 6, 11, 1);
                break;
        case 0xae:
                string_op(scas8, 1, 15, 5, 15, 0);
                break;
        case 0xaf:
                string_op(scas16, 1, 15, 5, 15, 1);
                break;

        /*80-83: ALU with an immediate*/
        case 0x80:
        case 0x82:
        {
                int t, a, r;
                fetchea();
                t = geteab();
                a = reg_;
                r = alu8(a, t, FETCH());
                if (a != 7)
                        seteab(r);
                if (a == 7)
                        rm_cyc(3, 10, 0);
                else
                        rm_cyc(4, 16, 0);
                break;
        }
        case 0x81:
        case 0x83:
        {
                int t, a, imm, r;
                fetchea();
                t = geteaw();
                a = reg_;
                imm = op == 0x81 ? getword() : (sx8(FETCH()) & 0xffff);
                r = alu16(a, t, imm);
                if (a != 7)
                        seteaw(r);
                if (a == 7)
                        rm_cyc(3, 10, 1);
                else
                        rm_cyc(4, 16, 2);
                break;
        }

        case 0x84: /*TEST Eb,Gb*/
                fetchea();
                logic8(geteab() & getr8(reg_));
                rm_cyc(3, 10, 0);
                break;
        case 0x85: /*TEST Ew,Gw*/
                fetchea();
                logic16(geteaw() & R[reg_].w);
                rm_cyc(3, 10, 1);
                break;
        case 0x86: /*XCHG Eb,Gb*/
        {
                int t;
                fetchea();
                t = geteab();
                seteab(getr8(reg_));
                setr8(reg_, t);
                rm_cyc(4, 17, 0);
                break;
        }
        case 0x87: /*XCHG Ew,Gw*/
        {
                int t;
                fetchea();
                t = geteaw();
                seteaw(R[reg_].w);
                R[reg_].w = t;
                rm_cyc(4, 17, 2);
                break;
        }
        case 0x88: /*MOV Eb,Gb*/
                fetchea();
                seteab(getr8(reg_));
                rm_cyc(2, 12, 0);
                break;
        case 0x89: /*MOV Ew,Gw*/
                fetchea();
                seteaw(R[reg_].w);
                rm_cyc(2, 12, 1);
                break;
        case 0x8a: /*MOV Gb,Eb*/
                fetchea();
                setr8(reg_, geteab());
                rm_cyc(2, 9, 0);
                break;
        case 0x8b: /*MOV Gw,Ew*/
                fetchea();
                R[reg_].w = geteaw();
                rm_cyc(2, 9, 1);
                break;
        case 0x8c: /*MOV Ew,sreg (reg 4-7 are 0-3 again)*/
                fetchea();
                seteaw(sreg(reg_)->seg);
                if (mod_ == 3)
                        cyc(2);
                else
                        cyc2(11, 15);
                break;
        case 0x8d: /*LEA*/
                fetchea();
                if (mod_ == 3) {
                        invalid();
                        break;
                }
                R[reg_].w = ea_off;
                cyc(6);
                break;
        case 0x8e: /*MOV sreg,Ew (as on the 8086, CS too)*/
        {
                int v, r;
                fetchea();
                v = geteaw();
                r = reg_ & 3;
                if (r == 1) {
                        loadcs(v);
                        FETCHCLEAR();
                } else
                        loadseg(v, sreg(r));
                if (mod_ == 3)
                        cyc(2);
                else
                        cyc2(9, 13);
                X.noint = 1;
                break;
        }
        case 0x8f: /*POP Ew*/
        {
                int v;
                fetchea();
                v = pop();
                seteaw(v);
                if (mod_ == 3)
                        cyc2(10, 14);
                else
                        cyc2(20, 24);
                break;
        }

        case 0x90: /*NOP*/
                cyc(3);
                break;
        case 0x98: /*CBW*/
                R[0].b.h = (R[0].b.l & 0x80) ? 0xff : 0;
                cyc(2);
                break;
        case 0x99: /*CWD*/
                R[2].w = (R[0].w & 0x8000) ? 0xffff : 0;
                cyc(4);
                break;
        case 0x9a: /*CALL far*/
        {
                int off = getword();
                int seg = getword();
                push(cpu_state.seg_cs.seg);
                push(PCV);
                loadcs(seg);
                jump(off, is16 ? 23 : 31);
                break;
        }
        case 0x9b: /*WAIT (TEST is always active)*/
                cyc(6);
                break;
        case 0x9c: /*PUSHF*/
                push(FL | 0xf000);
                cyc2(9, 13);
                break;
        case 0x9d: /*POPF*/
                FL = (pop() & FLAGS_MASK) | 2;
                cyc2(8, 12);
                break;
        case 0x9e: /*SAHF*/
                FL = (FL & 0xff00) | (R[0].b.h & 0xd5) | 2;
                cyc(3);
                break;
        case 0x9f: /*LAHF*/
                R[0].b.h = FL & 0xff;
                cyc(2);
                break;

        case 0xa0: /*MOV AL,[addr]*/
        {
                uint32_t s = dseg();
                R[0].b.l = rmb(s, getword());
                cyc(8);
                break;
        }
        case 0xa1: /*MOV AX,[addr]*/
        {
                uint32_t s = dseg();
                R[0].w = rmw(s, getword());
                cycw(8, 1);
                break;
        }
        case 0xa2: /*MOV [addr],AL*/
        {
                uint32_t s = dseg();
                wmb(s, getword(), R[0].b.l);
                cyc(9);
                break;
        }
        case 0xa3: /*MOV [addr],AX*/
        {
                uint32_t s = dseg();
                wmw(s, getword(), R[0].w);
                cycw(9, 1);
                break;
        }
        case 0xa8: /*TEST AL,imm8*/
                logic8(R[0].b.l & FETCH());
                cyc(3);
                break;
        case 0xa9: /*TEST AX,imm16*/
                logic16(R[0].w & getword());
                cyc(4);
                break;

        case 0xc0:
                fetchea();
                if (!shift_ok())
                        break;
                shift_rm8(FETCH() & 0x1f, 5, 17);
                break;
        case 0xc1:
                fetchea();
                if (!shift_ok())
                        break;
                shift_rm16(FETCH() & 0x1f, 5, 17);
                break;
        case 0xd0:
                fetchea();
                if (!shift_ok())
                        break;
                shift_rm8(1, 1, 14);
                break;
        case 0xd1:
                fetchea();
                if (!shift_ok())
                        break;
                shift_rm16(1, 1, 14);
                break;
        case 0xd2:
                fetchea();
                if (!shift_ok())
                        break;
                shift_rm8(R[1].b.l & 0x1f, 5, 17);
                break;
        case 0xd3:
                fetchea();
                if (!shift_ok())
                        break;
                shift_rm16(R[1].b.l & 0x1f, 5, 17);
                break;

        case 0xc2: /*RET imm16*/
        {
                int n = getword();
                int ip = pop();
                R[4].w = (R[4].w + n) & 0xffff;
                jump(ip, is16 ? 18 : 22);
                break;
        }
        case 0xc3: /*RET*/
                jump(pop(), is16 ? 16 : 20);
                break;
        case 0xc4: /*LES*/
                load_far(&cpu_state.seg_es);
                break;
        case 0xc5: /*LDS*/
                load_far(&cpu_state.seg_ds);
                break;
        case 0xc6: /*MOV Eb,imm8 (the reg field is ignored)*/
                fetchea();
                seteab(FETCH());
                cyc(12);
                break;
        case 0xc7: /*MOV Ew,imm16*/
                fetchea();
                seteaw(getword());
                cyc(13);
                break;
        case 0xc8: /*ENTER imm16,imm8*/
        {
                int size = getword();
                int level = FETCH() & 0x1f;
                int frame, i;
                push(R[5].w);
                frame = R[4].w;
                if (level > 0) {
                        for (i = 1; i <= level - 1; i++) {
                                R[5].w = (R[5].w - 2) & 0xffff;
                                push(rmw(cpu_state.seg_ss.base, R[5].w));
                        }
                        push(frame);
                }
                R[5].w = frame;
                R[4].w = (R[4].w - size) & 0xffff;
                if (level == 0)
                        cyc2(15, 19);
                else if (level == 1)
                        cyc2(25, 29);
                else
                        cyc2(22 + 16 * (level - 1), 26 + 20 * (level - 1));
                break;
        }
        case 0xc9: /*LEAVE*/
                R[4].w = R[5].w;
                R[5].w = pop();
                cyc(8);
                break;
        case 0xca: /*RETF imm16*/
        {
                int n = getword();
                int ip = pop();
                loadcs(pop());
                R[4].w = (R[4].w + n) & 0xffff;
                jump(ip, is16 ? 25 : 33);
                break;
        }
        case 0xcb: /*RETF*/
        {
                int ip = pop();
                loadcs(pop());
                jump(ip, is16 ? 22 : 30);
                break;
        }
        case 0xcc: /*INT 3*/
                interrupt(3, PCV);
                cyc(45 - JUMP_FETCH);
                break;
        case 0xcd: /*INT imm8*/
        {
                int vector = FETCH();
                interrupt(vector, PCV);
                cyc(47 - JUMP_FETCH);
                break;
        }
        case 0xce: /*INTO*/
                if (FL & V_FLAG) {
                        interrupt(4, PCV);
                        cyc(48 - JUMP_FETCH);
                } else
                        cyc(4);
                break;
        case 0xcf: /*IRET*/
        {
                int ip = pop();
                loadcs(pop());
                FL = (pop() & FLAGS_MASK) | 2;
                jump(ip, 28);
                nmi_enable = 1;
                break;
        }

        case 0xd4: /*AAM*/
        {
                int base = FETCH(), al;
                if (base == 0) {
                        interrupt(0, PCV);
                        cyc(19);
                        break;
                }
                al = R[0].b.l;
                R[0].b.h = al / base;
                R[0].b.l = al % base;
                logic8(R[0].b.l);
                cyc(19);
                break;
        }
        case 0xd5: /*AAD*/
        {
                int base = FETCH();
                R[0].b.l = (R[0].b.h * base + R[0].b.l) & 0xff;
                R[0].b.h = 0;
                logic8(R[0].b.l);
                cyc(15);
                break;
        }
        case 0xd6: /*SALC*/
                R[0].b.l = (FL & C_FLAG) ? 0xff : 0;
                cyc(3);
                break;
        case 0xd7: /*XLAT*/
                R[0].b.l = rmb(dseg(), (R[3].w + R[0].b.l) & 0xffff);
                cyc2(11, 15);
                break;

        case 0xe0: /*LOOPNE*/
        {
                int offset = sx8(FETCH());
                R[1].w = (R[1].w - 1) & 0xffff;
                if (R[1].w != 0 && !(FL & Z_FLAG))
                        jump(PCV + offset, 16);
                else
                        cyc(6);
                break;
        }
        case 0xe1: /*LOOPE*/
        {
                int offset = sx8(FETCH());
                R[1].w = (R[1].w - 1) & 0xffff;
                if (R[1].w != 0 && (FL & Z_FLAG))
                        jump(PCV + offset, 16);
                else
                        cyc(6);
                break;
        }
        case 0xe2: /*LOOP*/
        {
                int offset = sx8(FETCH());
                R[1].w = (R[1].w - 1) & 0xffff;
                if (R[1].w != 0)
                        jump(PCV + offset, 16);
                else
                        cyc(6);
                break;
        }
        case 0xe3: /*JCXZ*/
        {
                int offset = sx8(FETCH());
                if (R[1].w == 0)
                        jump(PCV + offset, 15);
                else
                        cyc(5);
                break;
        }

        case 0xe4: /*IN AL,imm8*/
                R[0].b.l = in8(FETCH());
                cyc(10);
                break;
        case 0xe5: /*IN AX,imm8*/
                R[0].w = in16(FETCH());
                cycw(10, 1);
                break;
        case 0xe6: /*OUT imm8,AL*/
                out8(FETCH(), R[0].b.l, R[0].w);
                cyc(9);
                break;
        case 0xe7: /*OUT imm8,AX*/
                out16(FETCH(), R[0].w);
                cycw(9, 1);
                break;
        case 0xe8: /*CALL rel16*/
        {
                int rel = getword();
                push(PCV);
                jump(PCV + rel, is16 ? 15 : 19);
                break;
        }
        case 0xe9: /*JMP rel16*/
        {
                int rel = getword();
                jump(PCV + rel, 14);
                break;
        }
        case 0xea: /*JMP far*/
        {
                int off = getword();
                int seg = getword();
                loadcs(seg);
                jump(off, 14);
                break;
        }
        case 0xeb: /*JMP rel8*/
        {
                int offset = sx8(FETCH());
                jump(PCV + offset, 14);
                break;
        }
        case 0xec: /*IN AL,DX*/
                R[0].b.l = in8(R[2].w);
                cyc(8);
                break;
        case 0xed: /*IN AX,DX*/
                R[0].w = in16(R[2].w);
                cycw(8, 1);
                break;
        case 0xee: /*OUT DX,AL*/
                out8(R[2].w, R[0].b.l, R[0].w);
                cyc(7);
                break;
        case 0xef: /*OUT DX,AX*/
                out16(R[2].w, R[0].w);
                cycw(7, 1);
                break;

        case 0xf1:
                invalid();
                break;
        case 0xf4: /*HLT*/
                X.inhlt = 1;
                cyc(2);
                break;
        case 0xf5: /*CMC*/
                FL ^= C_FLAG;
                cyc(2);
                break;
        case 0xf6:
                group_f6();
                break;
        case 0xf7:
                group_f7();
                break;
        case 0xf8: /*CLC*/
                FL &= ~C_FLAG;
                cyc(2);
                break;
        case 0xf9: /*STC*/
                FL |= C_FLAG;
                cyc(2);
                break;
        case 0xfa: /*CLI*/
                FL &= ~I_FLAG;
                cyc(2);
                break;
        case 0xfb: /*STI: interrupts wait for one more instruction*/
                if (!(FL & I_FLAG))
                        X.noint = 1;
                FL |= I_FLAG;
                cyc(2);
                break;
        case 0xfc: /*CLD*/
                FL &= ~D_FLAG;
                cyc(2);
                break;
        case 0xfd: /*STD*/
                FL |= D_FLAG;
                cyc(2);
                break;
        case 0xfe: /*INC/DEC Eb*/
        {
                int t;
                fetchea();
                if (reg_ >= 2) {
                        invalid();
                        break;
                }
                t = geteab();
                if (reg_ == 0)
                        seteab(inc8(t));
                else
                        seteab(dec8(t));
                rm_cyc(3, 15, 0);
                break;
        }
        case 0xff:
                group_ff();
                break;

        /*Prefixes*/
        case 0x26:
                seg_ovr = cpu_state.seg_es.base;
                cyc(2);
                next_op();
                break;
        case 0x2e:
                seg_ovr = cpu_state.seg_cs.base;
                cyc(2);
                next_op();
                break;
        case 0x36:
                seg_ovr = cpu_state.seg_ss.base;
                cyc(2);
                next_op();
                break;
        case 0x3e:
                seg_ovr = cpu_state.seg_ds.base;
                cyc(2);
                next_op();
                break;
        case 0xf0: /*LOCK*/
                cyc2(2, 3);
                next_op();
                break;
        case 0xf2: /*REPNE*/
                rep_mode = 0xf2;
                next_op();
                break;
        case 0xf3: /*REP/REPE*/
                rep_mode = 0xf3;
                next_op();
                break;
        }
}

/*One instruction, with its prefixes*/
static void run_one(void) {
        int f = FL;
        ins_start = PCV;
        seg_ovr = -1;
        rep_mode = 0;
        carry_in = f & C_FLAG;
        trap_after = f & T_FLAG;
        next_op();
}

/* ---- What MetaPC calls (see src/cplugin/c-plugins.c) ---- */

int metapc_cpu_init(void) {
        int c, i;

        for (c = 0; c < 256; c++) {
                int d = 0, v;
                for (i = 0; i < 8; i++)
                        if (c & (1 << i))
                                d++;
                v = (d & 1) ? 0 : P_FLAG;
                if (c == 0)
                        v |= Z_FLAG;
                if (c & 0x80)
                        v |= N_FLAG;
                znp8[c] = v;
        }
        for (c = 0; c < 65536; c++) {
                int v = znp8[c & 0xff] & P_FLAG;
                if (c == 0)
                        v |= Z_FLAG;
                if (c & 0x8000)
                        v |= N_FLAG;
                znp16[c] = v;
        }
        pcb_reset();
        pclog("186: 80186/80188 core loaded. Its clock counts are approximate (from the Intel datasheet), and the integrated "
              "peripherals (DMA, timers, interrupt controller, chip selects) are not emulated: only their registers at I/O "
              "FF00h-FFFFh, which do nothing.\n");
        return 0;
}

void metapc_cpu_exec(int cycs) {
        is16 = is8086;
        fpu_on = hasfpu;
        cpu_state.ssegs = 0;
        CYC += cycs;
        while (CYC > 0) {
                int taken = 0, used;

                X.cycdiff = CYC;
                X.current_diff = 0;
                CYC -= X.nextcyc;
                X.nextcyc = 0;
                X.fetchclocks = 0;

                /*At the instruction boundary: the single-step trap of the
                  last instruction, an NMI, or an interrupt request, unless
                  the last instruction holds them off.*/
                if (X.noint == 0) {
                        if (trap_after && (FL & T_FLAG)) {
                                interrupt(1, PCV);
                                taken = 1;
                        } else if (nmi && nmi_enable && nmi_mask) {
                                interrupt(2, PCV);
                                nmi_enable = 0;
                                taken = 1;
                        } else if ((FL & I_FLAG) && (pic.pend & ~pic.mask)) {
                                int vector = picinterrupt();
                                if (vector != 0xff) {
                                        interrupt(vector, PCV);
                                        taken = 1;
                                }
                        }
                }
                X.noint = 0;
                trap_after = 0;

                if (taken) {
                        X.inhlt = 0;
                        cyc(45 - JUMP_FETCH);
                } else if (X.inhlt)
                        cyc(2);
                else {
                        cpu_state.oldpc = PCV;
                        run_one();
                        PCV &= 0xffff;
                }

                FETCHADD(((X.cycdiff - CYC) - X.memcycs) - X.fetchclocks);
                used = X.cycdiff - CYC;
                if (used < X.memcycs)
                        CYC -= X.memcycs - used;
                X.memcycs = 0;

                insc++;
                clockhardware();
                metapc_ins++;
        }
}
