/*
  nec.c - NEC V20 (uPD70108) and V30 (uPD70116) CPU core for MetaPC, a C
  plugin (see README.md).

  A new CPU for MetaPC: PCem has no V20/V30 core. This one is built on the
  80186/80188 plugin (plugins/cpu/186, itself built on src/cpu/808x.c, the
  8088/8086 core of PCem): the prefetch queue, the bus and timer bookkeeping
  and the state it shares with the C core come from there; the instructions
  follow the V20/V30 as NEC documents them and as the hardware-generated
  SingleStepTests V20 suite shows them (see "Sources").

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors
    Contributors to src/cpu/808x.c: Michael J. Manley, Josep Maria Antolín Segura.

  V20/V30 core and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it is

  The NEC V20 and V30, the chips sold to replace the 8088 and the 8086 in a
  PC or XT: the plugin adds "V20/8", "V20/10" and the other V20 models to the
  8088 CPU list and the V30 models to the 8086 one (and "V30/8" to the Amstrad
  PC1512's own list), as two new CPU types (V20, set up like an 8088: 8-bit
  bus and a 4-byte prefetch queue; V30, set up like an 8086: 16-bit bus and a
  6-byte queue). See plugin.ini.

  Native mode: the 8086 instructions; the ones the 80186 added (PUSHA, POPA,
  BOUND, PUSH imm, IMUL imm, INS, OUTS, shifts and rotates by an immediate,
  ENTER, LEAVE); and NEC's own:
    - TEST1, CLR1, SET1, NOT1 (0F 10-1F): one bit of a register or of memory;
    - ADD4S, SUB4S, CMP4S (0F 20, 22, 26): packed BCD strings of CL digits;
    - ROL4, ROR4 (0F 28, 2A): a BCD digit rotated through AL;
    - INS, EXT (0F 31, 33, 39, 3B): bit fields stored and loaded;
    - REPC, REPNC (prefixes 64, 65): repeat while the carry is set / clear;
    - BRKEM (0F FF): starts 8080 emulation mode.
  As on the real chips: no invalid opcode exception (every opcode does
  something), shift counts not masked, POP CS (0F) gone, D6 runs XLAT, AAD
  ignores its immediate, AAM by 0 sets AH to FFh, MUL leaves SF, ZF, AF and PF
  alone (what CPU detection programs look at), and HLT is left on an
  interrupt request even when IF is clear.

  8080 emulation mode: BRKEM, CALLN, RETEM and the mode flag (MD, bit 15 of
  the flags) work as NEC documents them; the 8080 instructions run with A in
  AL, BC in CX, DE in DX, HL in BX, SP in BP and PC in IP, code in the CS
  segment and data and the stack in the DS segment. Interrupts in emulation
  mode run their handler in native mode and IRET goes back to emulation.

  WARNINGS (also written to the machine's log when the plugin loads, and in
  README.md):

  - Timings are approximate: the clock counts are those measured on a real
    V20 in the SingleStepTests suite (an instruction run from a full queue),
    put into the bus and prefetch model of 808x.c; the V30's are the V20's
    less 4 clocks for each word that goes over its 16-bit bus. Programs run at
    about the right speed, not cycle for cycle as on the real chip. The 8080
    instructions take the 8080's own clock counts (NEC gives none).

  - 8080 emulation mode has no tests captured from a real chip yet: it follows
    NEC's manuals and the 8080's documented behaviour. Where NEC says nothing,
    the 8080 flags come from the V20's own ALU by default (as the x86
    instructions set them: AF after a subtraction is a borrow, as on x86, not
    the 8080's inverted one, and DAA is the x86 one); AC_8080 below switches
    AF and DAA to the 8080's (see "Sources" for the 8080 test programs that
    then pass). The opcodes NEC marks undefined run as on the 8080
    (08-38 as NOP, CB as JMP, D9 as RET, DD and FD as CALL; ED followed by
    anything but ED or FD is skipped).

  - Undocumented corners the real chip hangs on or runs erratically (BOUND,
    LES, LDS and far CALL and JMP with a register operand, FE /2-/7, 8F with a
    reg field other than 0) are run in a plausible way rather than as on the
    chip.

  ---------------------------------------------------------------------------

  Sources

  - NEC, "16-bit V Series Instructions" user's manual, U11301EJ5V0UM00:
    BRKEM, CALLN, RETEM and the MD flag, the instruction set.
  - NEC, uPD70108 (V20) data sheet: the 8080 register correspondence, the
    segments of emulation mode, the bit field and BCD instructions.
  - The SingleStepTests V20 suite (MIT licence, Daniel Balsom), captured from
    a NEC V20: tests/cpunec runs this core on it (see tests/cpunec/README.md),
    and its cycle counts gave the clock counts here.
  - Daniel Balsom, "Exploring the NEC V20 CPU" (MartyPC blog, 2024): REPC,
    REPNC, HLT, the undefined opcodes.
    https://martypc.blogspot.com/2024/05/exploring-nec-v20-cpu.html

  For the 8080 emulation mode:

  - NEC's manual and data sheet above (both at datasheets.chipdb.org): the
    8080 register and flag correspondence, BRKEM, CALLN, RETEM, the MD flag.
  - Test programs for 8080 CP/M (not part of MetaPC; tests/test-nec runs them
    with "cpm", see tests/cpunec/README.md): Microcosm Associates' TST8080
    (1980), 8080PRE and 8080EXM by Ian Bartholomew (2009, the 8080 version
    of Frank D. Cringle's Z80 instruction exerciser, GPL v2) and SuperSoft
    Associates' CPUTEST, as gathered in https://github.com/superzazu/8080
    (cpu_tests). TST8080 and 8080PRE pass with either AC_8080 setting;
    CPUTEST and all 25 groups of 8080EXM pass with AC_8080 = 1.
  - Daniel Balsom's decode of the V20 microcode (The Unlicense), its
    disassembly and ALU table: the 8080 instructions use the same ALU
    operations and flag write as the native ones (see AC_8080 below).
    https://github.com/dbalsom/x86_microcode/tree/main/v20

  ---------------------------------------------------------------------------

  How it works

  A CPU plugin (kind cpu, see src/cplugin/c-plugins.c and plugin.ini):
  MetaPC calls metapc_cpu_exec() to run the CPU for a slice of time. The
  registers live in the emulator's cpu_state, the prefetch queue and the bus
  and timer bookkeeping in MetaPC's x808x (shared with src/cpu/808x.c). Two
  bits of cpu_state.flags no x86 flag uses hold the V20's own state, so it
  survives save states and resets (which clear the flags): bit 15 set means
  emulation mode (MD = 0), bit 5 set means MD may be written (after BRKEM).

  To try changes, copy this folder to the "c" folder of your plugin path
  (~/.pcem/plugins/cpu/nec); a plugin there replaces the one that ships with
  MetaPC. Then run the tests: tests/test-nec (see tests/cpunec/README.md).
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

/*x86.h's versions of these work on the C cores' own state; this core has its
  own*/
#undef fetchea
#undef getr8
#undef setr8

/*AC_8080: the auxiliary carry (AF) after the 8080 instructions that
  subtract (SUB, SBB, CMP, their immediate forms, DCR) and after ANA, and DAA,
  in emulation mode. 0: as the V20's x86 instructions do (AC is a borrow out
  of bit 3; ANA clears it; DAA is x86 DAA, which also adjusts the high digit
  differently when AC is set: A > 9Fh instead of 99h). 1: as a real 8080 does
  (no borrow out of bit 3; ANA: bit 3 of either operand; DAA: the 8080's, AC
  the carry out of bit 3 of its adjustment). Which one the V20 does is not
  known yet (no tests from a real chip); this only matters to a program that
  looks at AC itself (DAA after a subtraction is not valid on the 8080).
  The V20's microcode (see "Sources") leans to 0: the 8080 ALU instructions,
  INR, DCR and DAA run the same ALU operations (XI, INC, DEC, ADJD) and
  flag write as the native ones, and no ALU operation is 8080-only. It
  cannot show whether the wired flag logic looks at the mode flag, though.
  tests/cpunec/probe80/PROBE80.COM records what a real V20/V30 does (issue
  #24); the cpunec-probe80 test (tests/CMakeLists.txt) expects the model set
  here: change both together.*/
#define AC_8080 0

/*MetaPC's instruction count (ins), as plugins reach it*/
extern int metapc_ins;

/*Flags*/
#define F_C 0x0001
#define F_P 0x0004
#define F_A 0x0010
#define F_Z 0x0040
#define F_N 0x0080
#define F_T 0x0100
#define F_I 0x0200
#define F_D 0x0400
#define F_V 0x0800
#define ARITH 0x08d5 /*CF PF AF ZF SF OF*/
#define FLAGS_MASK 0x0fd5 /*the x86 flags*/
/*The V20's own state, in bits of cpu_state.flags no flag uses (see "How it
  works" at the top): emulation mode (MD = 0), and MD write-enabled.*/
#define EM_BIT 0x8000
#define MDW_BIT 0x0020

/*Clocks counted in a taken jump for fetching the first byte at the target,
  which this core charges when it fetches that byte.*/
#define JUMP_FETCH 4

#define REG(r) cpu_state.regs[r]
#define FL cpu_state.flags
#define PCV cpu_state.pc
#define X x808x

static int sx8(int v) { return (int8_t)v; }
static int sx16(int v) { return (int16_t)v; }

/*Sign, zero and parity flags of a byte and of a word (the parity is the low
  byte's).*/
static uint16_t znp8[256], znp16[65536];

/*ModR/M addressing: base and index registers (BX=3 BP=5 SI=6 DI=7, -1 none)
  and whether the r/m value addresses the stack segment by default.*/
static const int ea_base[8] = {3, 3, 5, 5, 6, 7, 5, 3};
static const int ea_index[8] = {6, 7, 6, 7, -1, -1, -1, -1};
static const int ea_ss[8] = {0, 0, 1, 1, 0, 0, 1, 0};

/*Per-slice copies of settings that only change between slices*/
static int is16;        /*1: V30 (16-bit bus), 0: V20 (8-bit bus)*/
static int fpu_present;
/*Per-instruction state*/
static int carry_in;                /*the carry flag when the instruction started*/
static int modrm, ea_mod, ea_rm, ea_reg;
static uint32_t ea_seg, ea_off;     /*segment base and offset of the memory operand (kept: LEA r,r)*/
static int seg_ovr_set;             /*a prefix named a segment*/
static uint32_t seg_ovr;            /*its base*/
static int rep_mode;                /*0, or the REP prefix (F2, F3, 64 or 65)*/
static uint16_t ins_start;          /*IP of the instruction's first byte (its first prefix)*/
static int trap_after;              /*TF when the instruction started*/

static void cyc(int n) { cycles -= n; }
/*Clocks of the V20 (c); the V30 takes 4 less for each word that goes to or
  from memory (its bus moves a word at once).*/
static void cycw(int c, int words) {
        if (is16)
                c -= 4 * words;
        cycles -= c;
}

/* ---- Memory ---- */

static uint8_t rbyte(uint32_t a) { /*a physical address, no bus cycle counted*/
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
  the V30 at an even address, and two otherwise.*/
static void wordbus(uint32_t pa) {
        if (is16 && !(pa & 1))
                X.memcycs += 4;
        else
                X.memcycs += 8;
}

static uint8_t rmb(uint32_t s, uint32_t a) {
        X.memcycs += 4;
        return rbyte((s + a) & 0xfffff);
}
/*The second byte of a word at offset FFFFh is at offset 0 of the same
  segment, as on the 8086.*/
static uint16_t rmw(uint32_t s, uint32_t a) {
        uint32_t pa = (s + a) & 0xfffff;
        uint16_t lo;
        wordbus(pa);
        lo = rbyte(pa);
        return lo | (rbyte((s + ((a + 1) & 0xffff)) & 0xfffff) << 8);
}
static void wmb(uint32_t s, uint32_t a, int v) {
        X.memcycs += 4;
        wbyte((s + a) & 0xfffff, v & 0xff);
}
static void wmw(uint32_t s, uint32_t a, int v) {
        uint32_t pa = (s + a) & 0xfffff;
        wordbus(pa);
        wbyte(pa, v & 0xff);
        wbyte((s + ((a + 1) & 0xffff)) & 0xfffff, (v >> 8) & 0xff);
}

/* ---- Prefetch queue, as in 808x.c (6 bytes filled a word at a time on the
   V30, 4 bytes a byte at a time on the V20) ---- */

static uint8_t FETCH(void) {
        uint8_t temp;
        if (X.prefetchw == 0) {
                int d = 4 - (X.fetchcycles & 3);
                uint16_t pc;
                cycles -= d;
                X.fetchclocks += d;
                X.fetchcycles = 4;
                temp = rbyte((cs + PCV) & 0xfffff);
                pc = (PCV + 1) & 0xffff;
                PCV = pc;
                X.prefetchpc = pc;
                if (is16 && (pc & 1)) {
                        X.prefetchqueue[0] = rbyte((cs + pc) & 0xfffff);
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
                X.prefetchqueue[X.prefetchw] = rbyte((cs + X.prefetchpc) & 0xfffff);
                X.prefetchpc = (X.prefetchpc + 1) & 0xffff;
                X.prefetchw++;
        }
        if (X.prefetchw < 6) {
                X.prefetchqueue[X.prefetchw] = rbyte((cs + X.prefetchpc) & 0xfffff);
                X.prefetchpc = (X.prefetchpc + 1) & 0xffff;
                X.prefetchw++;
        }
}

/*c idle bus clocks: prefetch a bus cycle for every 4 of them, as 808x.c
  does (at most six times).*/
static void FETCHADD(int c) {
        int d, limit, n, f;
        if (c < 0)
                return;
        if (X.prefetchw > (is16 ? 4 : 3))
                return;
        d = c + (X.fetchcycles & 3);
        limit = is16 ? 6 : 4;
        for (n = 0; n < 6 && d > 3 && X.prefetchw < limit; n++) {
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
        X.memcycs = X.cycdiff - cycles;
        X.fetchclocks = 0;
}

static uint16_t getword(void) {
        uint16_t lo = FETCH();
        return lo | (FETCH() << 8);
}

/* ---- Registers and ModR/M operands ---- */

static uint8_t getr8(int r) {
        if (r >= 4)
                return REG(r - 4).b.h;
        return REG(r).b.l;
}
static void setr8(int r, int v) {
        if (r >= 4)
                REG(r - 4).b.h = v & 0xff;
        else
                REG(r).b.l = v & 0xff;
}

/*The segment of a data access that a prefix can override*/
static uint32_t dseg(void) { return seg_ovr_set ? seg_ovr : ds; }

static void fetchea(void) {
        int ea;
        modrm = FETCH();
        ea_reg = (modrm >> 3) & 7;
        ea_mod = modrm >> 6;
        ea_rm = modrm & 7;
        if (ea_mod == 3)
                return;
        if (ea_mod == 0 && ea_rm == 6) {
                ea = getword();
                ea_seg = ds;
        } else {
                if (ea_mod == 0)
                        ea = 0;
                else if (ea_mod == 1)
                        ea = sx8(FETCH());
                else
                        ea = getword();
                ea += REG(ea_base[ea_rm]).w;
                if (ea_index[ea_rm] >= 0)
                        ea += REG(ea_index[ea_rm]).w;
                ea_seg = ea_ss[ea_rm] ? ss : ds;
        }
        if (seg_ovr_set)
                ea_seg = seg_ovr;
        ea_off = ea & 0xffff;
}

static uint8_t geteab(void) {
        if (ea_mod == 3)
                return getr8(ea_rm);
        return rmb(ea_seg, ea_off);
}
static uint16_t geteaw(void) {
        if (ea_mod == 3)
                return REG(ea_rm).w;
        return rmw(ea_seg, ea_off);
}
static void seteab(int v) {
        if (ea_mod == 3)
                setr8(ea_rm, v);
        else
                wmb(ea_seg, ea_off, v);
}
static void seteaw(int v) {
        if (ea_mod == 3)
                REG(ea_rm).w = v & 0xffff;
        else
                wmw(ea_seg, ea_off, v);
}
/*The word after the memory operand (far pointers, BOUND)*/
static uint16_t geteaw2(void) { return rmw(ea_seg, (ea_off + 2) & 0xffff); }

/* ---- Flags ---- */

static void setznp8(int v) { FL = (FL & ~0xc4) | znp8[v & 0xff]; }

/*The flags as the stack sees them: bits 12-14 set, bit 15 the MD flag (1 in
  native mode).*/
static uint16_t psw(void) {
        uint16_t f = FL;
        uint16_t v = (f & FLAGS_MASK) | 0x7002;
        if (!(f & EM_BIT))
                v |= 0x8000;
        return v;
}
/*Load the flags from the stack (POPF, IRET): MD only changes when it is
  write-enabled (after BRKEM).*/
static void set_psw(int v) {
        uint16_t f = FL;
        uint16_t keep = f & (EM_BIT | MDW_BIT);
        if (f & MDW_BIT) {
                keep = MDW_BIT;
                if (!(v & 0x8000))
                        keep |= EM_BIT;
        }
        FL = (v & FLAGS_MASK) | 2 | keep;
}

/*a + b (+ carry) = r: the flags of an addition, returns the result*/
static int add8(int a, int b, int r) {
        int res = r & 0xff;
        uint16_t f = (FL & ~ARITH) | znp8[res];
        if (r > 0xff)
                f |= F_C;
        if ((a ^ res) & (b ^ res) & 0x80)
                f |= F_V;
        if ((a ^ b ^ res) & 0x10)
                f |= F_A;
        FL = f;
        return res;
}
static int add16(int a, int b, int r) {
        int res = r & 0xffff;
        uint16_t f = (FL & ~ARITH) | znp16[res];
        if (r > 0xffff)
                f |= F_C;
        if ((a ^ res) & (b ^ res) & 0x8000)
                f |= F_V;
        if ((a ^ b ^ res) & 0x10)
                f |= F_A;
        FL = f;
        return res;
}
/*a - b (- borrow) = r*/
static int sub8(int a, int b, int r) {
        int res = r & 0xff;
        uint16_t f = (FL & ~ARITH) | znp8[res];
        if (r < 0)
                f |= F_C;
        if ((a ^ b) & (a ^ res) & 0x80)
                f |= F_V;
        if ((a ^ b ^ res) & 0x10)
                f |= F_A;
        FL = f;
        return res;
}
static int sub16(int a, int b, int r) {
        int res = r & 0xffff;
        uint16_t f = (FL & ~ARITH) | znp16[res];
        if (r < 0)
                f |= F_C;
        if ((a ^ b) & (a ^ res) & 0x8000)
                f |= F_V;
        if ((a ^ b ^ res) & 0x10)
                f |= F_A;
        FL = f;
        return res;
}
static int logic8(int r) {
        FL = (FL & ~ARITH) | znp8[r];
        return r;
}
static int logic16(int r) {
        FL = (FL & ~ARITH) | znp16[r];
        return r;
}

/*The eight ALU operations of opcodes 00-3F and 80-83 (ADD OR ADC SBB AND
  SUB XOR CMP). They set the flags and return the result, or -1 for CMP.*/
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
                sub8(a, b, a - b);
                return -1;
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
                sub16(a, b, a - b);
                return -1;
        }
}

static int inc8(int v) {
        uint16_t c = FL & F_C;
        int r = add8(v, 1, v + 1);
        FL = (FL & ~F_C) | c;
        return r;
}
static int dec8(int v) {
        uint16_t c = FL & F_C;
        int r = sub8(v, 1, v - 1);
        FL = (FL & ~F_C) | c;
        return r;
}
static int inc16(int v) {
        uint16_t c = FL & F_C;
        int r = add16(v, 1, v + 1);
        FL = (FL & ~F_C) | c;
        return r;
}
static int dec16(int v) {
        uint16_t c = FL & F_C;
        int r = sub16(v, 1, v - 1);
        FL = (FL & ~F_C) | c;
        return r;
}

/*DAA and DAS of a byte, as on the 8086: with AF set, the second adjustment
  happens above 9Fh rather than 99h. Return the result and set *c (the carry)
  and *a (AF); the caller sets the flags.*/
static int daa(int al, int cf, int af, int *c, int *a) {
        int r = al;
        *c = 0;
        *a = 0;
        if ((al & 0xf) > 9 || af) {
                r = (r + 6) & 0xff;
                *a = 1;
        }
        if (al > (af ? 0x9f : 0x99) || cf) {
                r = (r + 0x60) & 0xff;
                *c = 1;
        }
        return r;
}
static int das(int al, int cf, int af, int *c, int *a) {
        int r = al;
        *c = 0;
        *a = 0;
        if ((al & 0xf) > 9 || af) {
                r = (r - 6) & 0xff;
                *a = 1;
        }
        if (al > (af ? 0x9f : 0x99) || cf) {
                r = (r - 0x60) & 0xff;
                *c = 1;
        }
        return r;
}

/*Shifts and rotates (sub is the ModR/M reg field; 6 is SHL on the V20) of
  v, n times (1 to 255), on w bits; returns the result.*/
static int shift(int sub, int v, int n, int w) {
        int top = w == 8 ? 0x80 : 0x8000;
        int mask = w == 8 ? 0xff : 0xffff;
        const uint16_t *znp = w == 8 ? znp8 : znp16;
        uint16_t f = FL;
        int cf = f & F_C;
        int i;

        if (sub == 0) { /*ROL*/
                for (i = 0; i < n; i++) {
                        cf = (v & top) ? 1 : 0;
                        v = ((v << 1) & mask) | cf;
                }
                f = (f & ~(F_C | F_V)) | cf;
                if (((v & top) != 0) != (cf != 0))
                        f |= F_V;
        } else if (sub == 1) { /*ROR*/
                for (i = 0; i < n; i++) {
                        cf = v & 1;
                        v >>= 1;
                        if (cf)
                                v |= top;
                }
                f = (f & ~(F_C | F_V)) | cf;
                if (((v & top) != 0) != ((v & (top >> 1)) != 0))
                        f |= F_V;
        } else if (sub == 2) { /*RCL*/
                for (i = 0; i < n; i++) {
                        int out = (v & top) ? 1 : 0;
                        v = ((v << 1) & mask) | cf;
                        cf = out;
                }
                f = (f & ~(F_C | F_V)) | cf;
                if (((v & top) != 0) != (cf != 0))
                        f |= F_V;
        } else if (sub == 3) { /*RCR*/
                for (i = 0; i < n; i++) {
                        int out = v & 1;
                        v >>= 1;
                        if (cf)
                                v |= top;
                        cf = out;
                }
                f = (f & ~(F_C | F_V)) | cf;
                if (((v & top) != 0) != ((v & (top >> 1)) != 0))
                        f |= F_V;
        } else if (sub == 4 || sub == 6) { /*SHL*/
                for (i = 0; i < n; i++) {
                        cf = (v & top) ? 1 : 0;
                        v = (v << 1) & mask;
                }
                f = (f & ~ARITH) | znp[v] | cf;
                if (((v & top) != 0) != (cf != 0))
                        f |= F_V;
        } else if (sub == 5) { /*SHR: OF is the top bit of the operand*/
                int of = (v & top) ? F_V : 0;
                for (i = 0; i < n; i++) {
                        cf = v & 1;
                        v >>= 1;
                }
                f = (f & ~ARITH) | znp[v] | cf | of;
        } else { /*SAR*/
                int sign = v & top;
                for (i = 0; i < n; i++) {
                        cf = v & 1;
                        v = (v >> 1) | sign;
                }
                f = (f & ~ARITH) | znp[v] | cf;
        }
        FL = f;
        return v;
}

/*Port reads and writes*/
static uint16_t in16(int port) {
        uint16_t lo = inb(port);
        return lo | (inb((port + 1) & 0xffff) << 8);
}
static void out16(int port, int v) {
        outb(port, v & 0xff);
        outb((port + 1) & 0xffff, (v >> 8) & 0xff);
}

/* ---- Timer, stack and interrupts ---- */

static void clockhardware(void) {
        int diff = X.cycdiff - cycles - X.current_diff;
        uint64_t frac;

        X.current_diff += diff;
        frac = X.tsc_frac + (uint64_t)(int64_t)diff * xt_cpu_multi;
        tsc += frac >> 32;
        X.tsc_frac = frac & 0xffffffff;
        if ((int32_t)(timer_target - (uint32_t)tsc) <= 0)
                timer_process();
}

static int irq_pending(void) {
        return ((FL & F_I) && (pic.pend & ~pic.mask)) || (nmi && nmi_enable && nmi_mask);
}

static void push(int v) {
        uint16_t sp = (SP - 2) & 0xffff;
        wmw(ss, sp, v);
        SP = sp;
}
static uint16_t pop(void) {
        uint16_t sp = SP;
        uint16_t v = rmw(ss, sp);
        SP = (sp + 2) & 0xffff;
        return v;
}

/*Push the flags, CS and the return address, and go to the vector. An
  interrupt in emulation mode runs its handler in native mode (the flags
  pushed keep MD = 0, so IRET goes back to emulation).*/
static void interrupt(int vector, int ret) {
        push(psw());
        push(CS);
        push(ret);
        FL &= ~(F_I | F_T | EM_BIT);
        PCV = rmw(0, vector * 4);
        loadcs(rmw(0, vector * 4 + 2));
        FETCHCLEAR();
}

/*The V20 has no exceptions: the divide error and BOUND raise their interrupt
  with the next instruction as the return address.*/
static void trap_int(int vector) {
        interrupt(vector, PCV);
        cyc(57);
}

static void jump(int ip, int c) {
        PCV = ip & 0xffff;
        cyc(c - JUMP_FETCH);
        FETCHCLEAR();
}

static int delta(int n) { return (FL & F_D) ? -n : n; }

/*reg/mem clocks; words is the number of word memory transfers when the
  operand is in memory (the V30 does each in one bus cycle)*/
static void rm_cyc(int reg_c, int mem_c, int words) {
        if (ea_mod == 3)
                cyc(reg_c);
        else
                cycw(mem_c, words);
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

/* ---- String instructions. Each element function does one element; rep()
   runs it CX times (or while ZF or CF says so), stopping at an interrupt or
   at the end of the slice and starting again from the first prefix, as the
   V20 does. ---- */

static void step_si(int n) { SI = (SI + delta(n)) & 0xffff; }
static void step_di(int n) { DI = (DI + delta(n)) & 0xffff; }

static void movs8(void) {
        uint8_t v = rmb(dseg(), SI);
        wmb(es, DI, v);
        step_si(1);
        step_di(1);
}
static void movs16(void) {
        uint16_t v = rmw(dseg(), SI);
        wmw(es, DI, v);
        step_si(2);
        step_di(2);
}
static void cmps8(void) {
        int a = rmb(dseg(), SI);
        int b = rmb(es, DI);
        sub8(a, b, a - b);
        step_si(1);
        step_di(1);
}
static void cmps16(void) {
        int a = rmw(dseg(), SI);
        int b = rmw(es, DI);
        sub16(a, b, a - b);
        step_si(2);
        step_di(2);
}
static void stos8(void) {
        wmb(es, DI, AL);
        step_di(1);
}
static void stos16(void) {
        wmw(es, DI, AX);
        step_di(2);
}
static void lods8(void) {
        AL = rmb(dseg(), SI);
        step_si(1);
}
static void lods16(void) {
        AX = rmw(dseg(), SI);
        step_si(2);
}
static void scas8(void) {
        int b = rmb(es, DI);
        sub8(AL, b, AL - b);
        step_di(1);
}
static void scas16(void) {
        int b = rmw(es, DI);
        sub16(AX, b, AX - b);
        step_di(2);
}
static void ins8(void) {
        uint8_t v = inb(DX);
        wmb(es, DI, v);
        step_di(1);
}
static void ins16(void) {
        uint16_t v = in16(DX);
        wmw(es, DI, v);
        step_di(2);
}
static void outs8(void) {
        uint8_t v = rmb(dseg(), SI);
        outb(DX, v);
        step_si(1);
}
static void outs16(void) {
        uint16_t v = rmw(dseg(), SI);
        out16(DX, v);
        step_si(2);
}

/*Whether the repeat ends after an element: only CMPS and SCAS end early, on
  ZF for REPE/REPNE and on CF for REPC/REPNC. On the other string
  instructions every prefix is a plain REP (the V20 suite shows REPC and
  REPNC run them CX times whatever the carry).*/
static int rep_ends(int cmp) {
        if (!cmp)
                return 0;
        if (rep_mode == 0x65)
                return !(FL & F_C);
        if (rep_mode == 0x64)
                return (FL & F_C) != 0;
        return ((FL & F_Z) != 0) != (rep_mode == 0xf3);
}

typedef struct string_op_t {
        void (*elem)(void);
        int cmp;   /*CMPS or SCAS*/
        int once;  /*clocks without a REP prefix*/
        int base;  /*with one: base + per * n*/
        int per;
        int words; /*word memory transfers per element*/
} string_op_t;

static void rep(const string_op_t *s) {
        cycw(s->base, 0);
        while (CX != 0) {
                X.memcycs = 0;
                s->elem();
                CX = (CX - 1) & 0xffff;
                cycw(s->per, s->words);
                clockhardware();
                FETCHADD(s->per - X.memcycs);
                if (rep_ends(s->cmp))
                        break;
                if (CX != 0 && (cycles <= 0 || irq_pending())) {
                        PCV = ins_start;
                        FETCHCLEAR();
                        return;
                }
        }
}

/*A string instruction: once, or repeated by a REP prefix*/
static void string_op(const string_op_t *s) {
        if (rep_mode)
                rep(s);
        else {
                s->elem();
                cycw(s->once, s->words);
        }
}

static const string_op_t op_ins8 = {ins8, 0, 12, 9, 8, 0};
static const string_op_t op_ins16 = {ins16, 0, 20, 8, 16, 2};
static const string_op_t op_outs8 = {outs8, 0, 12, 9, 8, 0};
static const string_op_t op_outs16 = {outs16, 0, 20, 8, 16, 2};
static const string_op_t op_movs8 = {movs8, 0, 12, 9, 8, 0};
static const string_op_t op_movs16 = {movs16, 0, 20, 8, 16, 2};
static const string_op_t op_cmps8 = {cmps8, 1, 12, 11, 14, 0};
static const string_op_t op_cmps16 = {cmps16, 1, 20, 11, 22, 2};
static const string_op_t op_stos8 = {stos8, 0, 8, 9, 4, 0};
static const string_op_t op_stos16 = {stos16, 0, 12, 8, 8, 1};
static const string_op_t op_lods8 = {lods8, 0, 8, 11, 9, 0};
static const string_op_t op_lods16 = {lods16, 0, 12, 11, 13, 1};
static const string_op_t op_scas8 = {scas8, 1, 9, 13, 10, 0};
static const string_op_t op_scas16 = {scas16, 1, 13, 13, 14, 1};

/*70-7F: the conditions of the conditional jumps*/
static int condition(int cc, uint16_t f) {
        switch (cc) {
        case 0:
                return (f & F_V) != 0;
        case 1:
                return !(f & F_V);
        case 2:
                return (f & F_C) != 0;
        case 3:
                return !(f & F_C);
        case 4:
                return (f & F_Z) != 0;
        case 5:
                return !(f & F_Z);
        case 6:
                return (f & (F_C | F_Z)) != 0;
        case 7:
                return !(f & (F_C | F_Z));
        case 8:
                return (f & F_N) != 0;
        case 9:
                return !(f & F_N);
        case 10:
                return (f & F_P) != 0;
        case 11:
                return !(f & F_P);
        case 12:
                return ((f & F_N) != 0) != ((f & F_V) != 0);
        case 13:
                return ((f & F_N) != 0) == ((f & F_V) != 0);
        case 14:
                return (f & F_Z) || (((f & F_N) != 0) != ((f & F_V) != 0));
        default:
                return !((f & F_Z) || (((f & F_N) != 0) != ((f & F_V) != 0)));
        }
}

/* ---- Instruction pieces ---- */

static void push_seg(x86seg *seg) {
        push(seg->seg);
        cycw(12, 1);
}
static void pop_seg(x86seg *seg) {
        loadseg(pop(), seg);
        cycw(12, 1);
        X.noint = 1;
}

static void op_daa(void) {
        int c, a;
        int r = daa(AL, (FL & F_C) != 0, (FL & F_A) != 0, &c, &a);
        uint16_t f;
        AL = r;
        f = FL & ~(F_A | F_C);
        if (a)
                f |= F_A;
        if (c)
                f |= F_C;
        FL = f;
        setznp8(r);
        cyc(2);
}
static void op_das(void) {
        int c, a;
        int r = das(AL, (FL & F_C) != 0, (FL & F_A) != 0, &c, &a);
        uint16_t f;
        AL = r;
        f = FL & ~(F_A | F_C);
        if (a)
                f |= F_A;
        if (c)
                f |= F_C;
        FL = f;
        setznp8(r);
        cyc(2);
}

static void imul_imm(int b) {
        int a = sx16(geteaw());
        int32_t p = a * b;
        int32_t hi;
        uint16_t f;
        REG(ea_reg).w = p & 0xffff;
        hi = p >> 15;
        f = FL & ~(F_C | F_V);
        if (hi != 0 && hi != -1)
                f |= F_C | F_V;
        FL = f;
}

/*C0/C1, D0-D3: shifts and rotates. The count is not masked; a count of 0
  leaves the operand (and memory) alone.*/
static void shift_rm8(int n, int reg_c, int mem_c) {
        int t = geteab();
        if (n != 0)
                seteab(shift(ea_reg, t, n, 8));
        rm_cyc(reg_c + n, mem_c + n, 0);
}
static void shift_rm16(int n, int reg_c, int mem_c) {
        int t = geteaw();
        if (n != 0)
                seteaw(shift(ea_reg, t, n, 16));
        rm_cyc(reg_c + n, mem_c + n, 2);
}

/*LES, LDS (with a register operand: from the last address computed)*/
static void load_far(x86seg *seg) {
        uint16_t off, s;
        fetchea();
        off = rmw(ea_seg, ea_off);
        s = geteaw2();
        REG(ea_reg).w = off;
        loadseg(s, seg);
        cycw(24, 2);
}

static void xlat(void) { AL = rmb(dseg(), (BX + AL) & 0xffff); }

static void divide_error(void) { interrupt(0, PCV); }
static void mul_flags(int high_set) {
        uint16_t f = FL & ~(F_C | F_V);
        if (high_set)
                f |= F_C | F_V;
        FL = f;
}

/*F6/F7: TEST, NOT, NEG, MUL, IMUL, DIV, IDIV

  MUL leaves SF, ZF, AF and PF as they were (the V20 suite shows it on every
  test); CPU detection programs ("xor al,al; mov al,40h; mul al; jz nec")
  tell the NEC chips from Intel's by ZF.*/
static void group_f6(void) {
        int t, sub;
        fetchea();
        t = geteab();
        sub = ea_reg;
        if (sub == 0 || sub == 1) { /*TEST Eb,imm8*/
                logic8(t & FETCH());
                rm_cyc(3, 12, 0);
        } else if (sub == 2) { /*NOT*/
                seteab(~t & 0xff);
                rm_cyc(2, 18, 0);
        } else if (sub == 3) { /*NEG*/
                seteab(sub8(0, t, -t));
                rm_cyc(2, 18, 0);
        } else if (sub == 4) { /*MUL*/
                AX = AL * t;
                mul_flags(AH != 0);
                rm_cyc(22, 31, 0);
        } else if (sub == 5) { /*IMUL*/
                int p = sx8(AL) * sx8(t);
                AX = p & 0xffff;
                mul_flags(p < -128 || p > 127);
                rm_cyc(34, 43, 0);
        } else if (sub == 6) { /*DIV*/
                int ax = AX;
                rm_cyc(69, 78, 0);
                if (t == 0 || ax / t > 0xff) {
                        divide_error();
                        return;
                }
                AH = ax % t;
                AL = ax / t;
        } else { /*IDIV*/
                int a = sx16(AX), d = sx8(t), q;
                rm_cyc(80, 88, 0);
                if (d == 0) {
                        divide_error();
                        return;
                }
                q = a / d;
                if (q > 127 || q < -128) {
                        divide_error();
                        return;
                }
                AH = (a - q * d) & 0xff;
                AL = q & 0xff;
        }
}
static void group_f7(void) {
        int t, sub;
        fetchea();
        t = geteaw();
        sub = ea_reg;
        if (sub == 0 || sub == 1) { /*TEST Ew,imm16*/
                logic16(t & getword());
                rm_cyc(5, 16, 1);
        } else if (sub == 2) { /*NOT*/
                seteaw(~t & 0xffff);
                rm_cyc(2, 26, 2);
        } else if (sub == 3) { /*NEG*/
                seteaw(sub16(0, t, -t));
                rm_cyc(2, 26, 2);
        } else if (sub == 4) { /*MUL*/
                uint32_t p = (uint32_t)AX * (uint32_t)t;
                AX = p & 0xffff;
                DX = p >> 16;
                mul_flags(DX != 0);
                rm_cyc(29, 42, 1);
        } else if (sub == 5) { /*IMUL*/
                int32_t p = sx16(AX) * sx16(t);
                AX = p & 0xffff;
                DX = (p >> 16) & 0xffff;
                mul_flags(p < -32768 || p > 32767);
                rm_cyc(41, 54, 1);
        } else if (sub == 6) { /*DIV*/
                uint32_t n = ((uint32_t)DX << 16) | AX;
                rm_cyc(68, 81, 1);
                if (t == 0 || n / (uint32_t)t > 0xffff) {
                        divide_error();
                        return;
                }
                DX = n % (uint32_t)t;
                AX = n / (uint32_t)t;
        } else { /*IDIV*/
                int64_t n = (int32_t)(((uint32_t)DX << 16) | AX);
                int64_t d = sx16(t), q;
                rm_cyc(80, 91, 1);
                if (d == 0) {
                        divide_error();
                        return;
                }
                q = n / d;
                if (q > 32767 || q < -32768) {
                        divide_error();
                        return;
                }
                DX = (n - q * d) & 0xffff;
                AX = q & 0xffff;
        }
}

/*FF: INC, DEC, CALL, CALL far, JMP, JMP far, PUSH (and /7, PUSH again). word
  says how the operand is read: a word for FF; FE /2-/7 run the same with a
  byte operand (the real chip does so, how exactly is not known).*/
static int get_operand(int word) { return word ? geteaw() : geteab(); }

static void group_ff(int sub, int word) {
        if (sub == 2) { /*CALL Ew*/
                int target = get_operand(word);
                push(PCV);
                if (ea_mod == 3)
                        jump(target, 19);
                else {
                        cycw(0, 1);
                        jump(target, 31);
                }
        } else if (sub == 3) { /*CALL far Ep (with a register: the last address computed)*/
                uint16_t off = rmw(ea_seg, ea_off);
                uint16_t seg = geteaw2();
                push(CS);
                push(PCV);
                loadcs(seg);
                cycw(0, 4);
                jump(off, 55);
        } else if (sub == 4) { /*JMP Ew*/
                int target = get_operand(word);
                if (ea_mod == 3)
                        jump(target, 9);
                else {
                        cycw(0, 1);
                        jump(target, 21);
                }
        } else if (sub == 5) { /*JMP far Ep*/
                uint16_t off = rmw(ea_seg, ea_off);
                uint16_t seg = geteaw2();
                loadcs(seg);
                cycw(0, 2);
                jump(off, 34);
        } else { /*PUSH Ew (PUSH SP pushes the new SP, as on the 8086)*/
                uint16_t sp = (SP - 2) & 0xffff;
                SP = sp;
                wmw(ss, sp, get_operand(word));
                rm_cyc(14, 28, 2);
        }
}

/* ---- 0F: NEC's own instructions ---- */

/*TEST1, CLR1, SET1, NOT1: the bit is CL or an immediate, modulo the
  operand's width. TEST1 sets the flags as TEST (AND) of the operand and the
  bit's mask would: ZF set when the bit is clear; the others change no flag.*/
static void bitop(int kind, int word, int imm) {
        int v, n, m;
        fetchea();
        v = word ? geteaw() : geteab();
        n = imm ? FETCH() : CL;
        m = 1 << (n & (word ? 15 : 7));
        if (kind == 0) {
                if (word)
                        logic16(v & m);
                else
                        logic8(v & m);
                rm_cyc(imm ? 5 : 4, word ? 17 : 13, word ? 1 : 0);
                return;
        }
        if (kind == 1)
                v &= ~m;
        else if (kind == 2)
                v |= m;
        else
                v ^= m;
        if (word)
                seteaw(v);
        else
                seteab(v);
        rm_cyc(5, word ? 28 : 20, word ? 2 : 0);
}

/*ADD4S, SUB4S, CMP4S: the packed BCD string at ES:DI and the one at DS:SI (a
  prefix can name another segment), of CL digits; each byte is added or
  subtracted as by ADC/SBB and DAA/DAS. SI, DI and CL do not change. ZF: the
  whole result is zero; CF: the last carry.*/
static void bcd_string(int kind) {
        int count = (CL + 1) >> 1;
        uint16_t si = SI, di = DI;
        uint32_t src = dseg();
        int cf = 0, zero = 1, i;
        uint16_t f;

        if (count == 0)
                count = 0x80; /*CL = FFh wraps*/
        for (i = 0; i < count; i++) {
                int b = rmb(src, (si + i) & 0xffff);
                int a = rmb(es, (di + i) & 0xffff);
                int r, c, af, unused;
                if (kind == 0) {
                        int s = a + b + cf;
                        af = (a & 0xf) + (b & 0xf) + cf > 0xf;
                        r = daa(s & 0xff, s > 0xff, af, &c, &unused);
                } else {
                        int s = a - b - cf;
                        af = (a & 0xf) - (b & 0xf) - cf < 0;
                        r = das(s & 0xff, s < 0, af, &c, &unused);
                }
                cf = c;
                if (r != 0)
                        zero = 0;
                if (kind != 2)
                        wmb(es, (di + i) & 0xffff, r);
        }
        f = FL & ~(F_C | F_Z);
        if (cf)
                f |= F_C;
        if (zero)
                f |= F_Z;
        FL = f;
        cyc(10 + 22 * count);
}

/*INS, EXT: a bit field of 1 to 16 bits. The r/m register holds the bit
  offset (0-15) from the word at ES:DI (INS) or DS:SI (EXT); the reg register
  or the immediate holds the length less 1. INS stores the low bits of AX
  there, EXT loads them into AX; both then move the offset past the field,
  and DI or SI to the next word when it crosses one.*/
static void field_args(int imm, int *off, int *len) {
        fetchea();
        *off = getr8(ea_rm) & 15;
        *len = ((imm ? FETCH() : getr8(ea_reg)) & 15) + 1;
}
static void field_next(int off, int len, int idx) {
        int e = off + len;
        if (e >= 16) {
                REG(idx).w = (REG(idx).w + 2) & 0xffff;
                e -= 16;
        }
        setr8(ea_rm, e);
}
static void bitfield_ins(int imm) {
        int off, len, i;
        uint16_t di;
        uint32_t bits;

        field_args(imm, &off, &len);
        di = DI;
        /*The offset register is updated first: with AL or AH as the offset,
          the field gets the new value.*/
        field_next(off, len, 7);
        bits = AX & ((1u << len) - 1);
        for (i = 0; i <= (off + len - 1) >> 3; i++) {
                int lo = i * 8;
                if (lo + 8 > off && lo < off + len) {
                        uint16_t a = (di + i) & 0xffff;
                        uint8_t v = rmb(es, a);
                        uint8_t fmask = ((((1u << len) - 1) << off) >> lo) & 0xff;
                        uint8_t fbits = ((bits << off) >> lo) & 0xff;
                        wmb(es, a, (v & ~fmask) | fbits);
                }
        }
        cyc(89);
}
static void bitfield_ext(int imm) {
        int off, len, i;
        uint16_t si;
        uint32_t src, v = 0;

        field_args(imm, &off, &len);
        si = SI;
        src = dseg();
        for (i = 0; i <= (off + len - 1) >> 3; i++)
                v |= (uint32_t)rmb(src, (si + i) & 0xffff) << (i * 8);
        AX = (v >> off) & ((1u << len) - 1);
        field_next(off, len, 6);
        cyc(50);
}

static void run_ext(int op) {
        if (op >= 0x10 && op <= 0x1f) {
                /*10-17: CL; 18-1F: immediate; even: byte, odd: word*/
                bitop((op >> 1) & 3, op & 1, (op & 8) != 0);
                return;
        }
        switch (op) {
        case 0x20: /*ADD4S*/
                bcd_string(0);
                break;
        case 0x22: /*SUB4S*/
                bcd_string(1);
                break;
        case 0x26: /*CMP4S*/
                bcd_string(2);
                break;
        case 0x28: { /*ROL4*/
                /*ROL4, ROR4: a BCD digit rotated through the low digit of AL.
                  The high digit of AL (NEC: undefined) is, as the V20 suite
                  shows, the old low digit of AL after ROL4, and AL is the old
                  operand after ROR4.*/
                int v, al;
                fetchea();
                v = geteab();
                al = AL;
                seteab(((v << 4) & 0xf0) | (al & 0xf));
                AL = ((al << 4) & 0xf0) | (v >> 4);
                rm_cyc(14, 26, 0);
                break;
        }
        case 0x2a: { /*ROR4*/
                int v, al;
                fetchea();
                v = geteab();
                al = AL;
                seteab(((al & 0xf) << 4) | (v >> 4));
                AL = v;
                rm_cyc(18, 30, 0);
                break;
        }
        case 0x31:
                bitfield_ins(0);
                break;
        case 0x39:
                bitfield_ins(1);
                break;
        case 0x33:
                bitfield_ext(0);
                break;
        case 0x3b:
                bitfield_ext(1);
                break;
        case 0xff: { /*BRKEM imm8: the flags, CS and IP pushed, MD cleared (and
                        made writable), and the 8080 code at the vector runs.*/
                int vector = FETCH();
                push(psw());
                push(CS);
                push(PCV);
                FL |= EM_BIT | MDW_BIT;
                PCV = rmw(0, vector * 4);
                loadcs(rmw(0, vector * 4 + 2));
                FETCHCLEAR();
                cycw(50 - JUMP_FETCH, 5);
                break;
        }
        default: /*no microcode; taken as doing nothing*/
                cyc(2);
                break;
        }
}

/* ---- The native instructions ---- */

static void run_op(int opcode);

/*Prefixes: each one fetches the next byte and runs it, as part of the same
  instruction.*/
static void next_op(void) { run_op(FETCH()); }

static void run_op(int opcode) {
        int t, r;

        if (opcode < 0x40 && (opcode & 7) < 6) { /*00-3F: the ALU rows*/
                int op = opcode >> 3, is_cmp = op == 7;
                switch (opcode & 7) {
                case 0: /*op Eb,Gb*/
                        fetchea();
                        t = geteab();
                        r = alu8(op, t, getr8(ea_reg));
                        if (r >= 0)
                                seteab(r);
                        rm_cyc(2, is_cmp ? 10 : 16, 0);
                        break;
                case 1: /*op Ew,Gw*/
                        fetchea();
                        t = geteaw();
                        r = alu16(op, t, REG(ea_reg).w);
                        if (r >= 0)
                                seteaw(r);
                        if (is_cmp)
                                rm_cyc(2, 14, 1);
                        else
                                rm_cyc(2, 24, 2);
                        break;
                case 2: /*op Gb,Eb*/
                        fetchea();
                        t = getr8(ea_reg);
                        r = alu8(op, t, geteab());
                        if (r >= 0)
                                setr8(ea_reg, r);
                        rm_cyc(2, 10, 0);
                        break;
                case 3: /*op Gw,Ew*/
                        fetchea();
                        t = REG(ea_reg).w;
                        r = alu16(op, t, geteaw());
                        if (r >= 0)
                                REG(ea_reg).w = r;
                        rm_cyc(2, 14, 1);
                        break;
                case 4: /*op AL,imm8*/
                        t = AL;
                        r = alu8(op, t, FETCH());
                        if (r >= 0)
                                AL = r;
                        cyc(2);
                        break;
                case 5: /*op AX,imm16*/
                        t = AX;
                        r = alu16(op, t, getword());
                        if (r >= 0)
                                AX = r;
                        cyc(2);
                        break;
                }
                return;
        }
        if (opcode >= 0x40 && opcode < 0x60) {
                int reg = opcode & 7;
                switch (opcode >> 3) {
                case 8: /*INC r16*/
                        REG(reg).w = inc16(REG(reg).w);
                        cyc(2);
                        break;
                case 9: /*DEC r16*/
                        REG(reg).w = dec16(REG(reg).w);
                        cyc(2);
                        break;
                case 10: { /*PUSH r16 (PUSH SP pushes the new SP, as on the 8086)*/
                        uint16_t sp = (SP - 2) & 0xffff;
                        SP = sp;
                        wmw(ss, sp, REG(reg).w);
                        cycw(12, 1);
                        break;
                }
                default: /*POP r16*/
                        REG(reg).w = pop();
                        cycw(12, 1);
                        break;
                }
                return;
        }
        if (opcode >= 0x70 && opcode < 0x80) { /*conditional jumps*/
                int offset = sx8(FETCH());
                if (condition(opcode & 15, FL))
                        jump(PCV + offset, 11);
                else
                        cyc(2);
                return;
        }
        if (opcode >= 0x91 && opcode < 0x98) { /*XCHG AX,r16*/
                uint16_t tmp = AX;
                AX = REG(opcode & 7).w;
                REG(opcode & 7).w = tmp;
                cyc(2);
                return;
        }
        if (opcode >= 0xb0 && opcode < 0xb8) { /*MOV r8,imm8*/
                setr8(opcode & 7, FETCH());
                cyc(2);
                return;
        }
        if (opcode >= 0xb8 && opcode < 0xc0) { /*MOV r16,imm16*/
                REG(opcode & 7).w = getword();
                cyc(2);
                return;
        }
        if (opcode >= 0xd8 && opcode < 0xe0) { /*ESC: to the 8087 (run by the C x87 code)*/
                fetchea();
                if (fpu_present) {
                        cpu_rm = ea_rm;
                        cpu_mod = ea_mod;
                        cpu_reg = ea_reg;
                        easeg = ea_seg;
                        cpu_state.eaaddr = ea_off;
                        cpu808x_fpu_op(opcode, modrm);
                } else if (ea_mod != 3)
                        rmb(ea_seg, ea_off); /*the operand is read for the coprocessor*/
                rm_cyc(2, 13, 0);
                return;
        }

        switch (opcode) {
        case 0x06:
                push_seg(&cpu_state.seg_es);
                break;
        case 0x07:
                pop_seg(&cpu_state.seg_es);
                break;
        case 0x0e:
                push_seg(&cpu_state.seg_cs);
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
        case 0x0f: /*NEC's own instructions*/
                run_ext(FETCH());
                break;

        case 0x26: /*segment prefixes*/
                seg_ovr_set = 1;
                seg_ovr = es;
                cyc(2);
                next_op();
                break;
        case 0x2e:
                seg_ovr_set = 1;
                seg_ovr = cs;
                cyc(2);
                next_op();
                break;
        case 0x36:
                seg_ovr_set = 1;
                seg_ovr = ss;
                cyc(2);
                next_op();
                break;
        case 0x3e:
                seg_ovr_set = 1;
                seg_ovr = ds;
                cyc(2);
                next_op();
                break;

        case 0x27: /*DAA*/
                op_daa();
                break;
        case 0x2f: /*DAS*/
                op_das();
                break;
        case 0x37: /*AAA*/
                if ((AL & 0xf) > 9 || (FL & F_A)) {
                        AL = (AL + 6) & 0xff;
                        AH = (AH + 1) & 0xff;
                        FL |= F_A | F_C;
                } else
                        FL &= ~(F_A | F_C);
                AL &= 0xf;
                cyc(5);
                break;
        case 0x3f: /*AAS*/
                if ((AL & 0xf) > 9 || (FL & F_A)) {
                        AL = (AL - 6) & 0xff;
                        AH = (AH - 1) & 0xff;
                        FL |= F_A | F_C;
                } else
                        FL &= ~(F_A | F_C);
                AL &= 0xf;
                cyc(5);
                break;

        case 0x60: { /*PUSHA*/
                uint16_t sp = SP;
                push(AX);
                push(CX);
                push(DX);
                push(BX);
                push(sp);
                push(BP);
                push(SI);
                push(DI);
                cycw(82, 8);
                break;
        }
        case 0x61: /*POPA (the SP it pops is dropped)*/
                DI = pop();
                SI = pop();
                BP = pop();
                pop();
                BX = pop();
                DX = pop();
                CX = pop();
                AX = pop();
                cycw(60, 8);
                break;
        case 0x62: { /*BOUND Gw,Ma*/
                int low, high, v;
                fetchea();
                if (ea_mod == 3) { /*the real chip hangs; take the register as both bounds*/
                        low = sx16(REG(ea_rm).w);
                        high = low;
                } else {
                        low = sx16(geteaw());
                        high = sx16(geteaw2());
                }
                v = sx16(REG(ea_reg).w);
                cycw(85, 2);
                if (v < low || v > high)
                        trap_int(5);
                break;
        }
        case 0x63: /*undefined: reads its ModR/M and does nothing*/
                fetchea();
                cyc(61);
                break;
        case 0x64: /*REPNC*/
        case 0x65: /*REPC*/
        case 0xf2: /*REPNE*/
        case 0xf3: /*REP/REPE*/
                rep_mode = opcode;
                cyc(2);
                next_op();
                break;
        case 0x66: /*66, 67: FPO2, for NEC's own coprocessor (none here)*/
        case 0x67:
                fetchea();
                if (ea_mod != 3)
                        rmb(ea_seg, ea_off);
                rm_cyc(2, 13, 0);
                break;
        case 0x68: /*PUSH imm16*/
                push(getword());
                cycw(12, 1);
                break;
        case 0x6a: /*PUSH imm8, sign-extended*/
                push(sx8(FETCH()) & 0xffff);
                cycw(12, 1);
                break;
        case 0x69: /*IMUL Gw,Ew,imm16*/
                fetchea();
                imul_imm(sx16(getword()));
                rm_cyc(40, 53, 1);
                break;
        case 0x6b: /*IMUL Gw,Ew,imm8*/
                fetchea();
                imul_imm(sx8(FETCH()));
                rm_cyc(40, 53, 1);
                break;
        case 0x6c:
                string_op(&op_ins8);
                break;
        case 0x6d:
                string_op(&op_ins16);
                break;
        case 0x6e:
                string_op(&op_outs8);
                break;
        case 0x6f:
                string_op(&op_outs16);
                break;

        case 0x80: /*80-83: ALU with an immediate*/
        case 0x82: {
                int op;
                fetchea();
                t = geteab();
                op = ea_reg;
                r = alu8(op, t, FETCH());
                if (r >= 0)
                        seteab(r);
                if (op == 7)
                        rm_cyc(4, 13, 0);
                else
                        rm_cyc(4, 20, 0);
                break;
        }
        case 0x81:
        case 0x83: {
                int op, imm;
                fetchea();
                t = geteaw();
                op = ea_reg;
                imm = opcode == 0x81 ? getword() : (sx8(FETCH()) & 0xffff);
                r = alu16(op, t, imm);
                if (r >= 0)
                        seteaw(r);
                if (op == 7)
                        rm_cyc(4, 17, 1);
                else
                        rm_cyc(4, 28, 2);
                break;
        }
        case 0x84: /*TEST Eb,Gb*/
                fetchea();
                t = geteab();
                logic8(t & getr8(ea_reg));
                rm_cyc(2, 9, 0);
                break;
        case 0x85: /*TEST Ew,Gw*/
                fetchea();
                t = geteaw();
                logic16(t & REG(ea_reg).w);
                rm_cyc(2, 13, 1);
                break;
        case 0x86: /*XCHG Eb,Gb*/
                fetchea();
                t = geteab();
                seteab(getr8(ea_reg));
                setr8(ea_reg, t);
                rm_cyc(2, 16, 0);
                break;
        case 0x87: /*XCHG Ew,Gw*/
                fetchea();
                t = geteaw();
                seteaw(REG(ea_reg).w);
                REG(ea_reg).w = t;
                rm_cyc(2, 24, 2);
                break;
        case 0x88: /*MOV Eb,Gb*/
                fetchea();
                seteab(getr8(ea_reg));
                rm_cyc(2, 8, 0);
                break;
        case 0x89: /*MOV Ew,Gw*/
                fetchea();
                seteaw(REG(ea_reg).w);
                rm_cyc(2, 12, 1);
                break;
        case 0x8a: /*MOV Gb,Eb*/
                fetchea();
                setr8(ea_reg, geteab());
                rm_cyc(2, 10, 0);
                break;
        case 0x8b: /*MOV Gw,Ew*/
                fetchea();
                REG(ea_reg).w = geteaw();
                rm_cyc(2, 14, 1);
                break;
        case 0x8c: /*MOV Ew,sreg (reg 4-7 are 0-3 again)*/
                fetchea();
                seteaw(sreg(ea_reg)->seg);
                rm_cyc(2, 12, 1);
                break;
        case 0x8d: /*LEA (with a register operand: the last address computed)*/
                fetchea();
                REG(ea_reg).w = ea_off;
                cyc(2);
                break;
        case 0x8e: { /*MOV sreg,Ew*/
                uint16_t v;
                fetchea();
                v = geteaw();
                if ((ea_reg & 3) == 1)
                        /*CS is loaded, but the queue is not flushed: what was
                          prefetched still runs, as on the real chip.*/
                        loadcs(v);
                else
                        loadseg(v, sreg(ea_reg));
                rm_cyc(2, 13, 1);
                X.noint = 1;
                break;
        }
        case 0x8f: { /*POP Ew (the reg field is not looked at here)*/
                uint16_t v;
                fetchea();
                v = pop();
                seteaw(v);
                rm_cyc(12, 20, 2);
                break;
        }

        case 0x90: /*NOP*/
                cyc(2);
                break;
        case 0x98: /*CBW*/
                AH = (AL & 0x80) ? 0xff : 0;
                cyc(2);
                break;
        case 0x99: /*CWD*/
                DX = (AX & 0x8000) ? 0xffff : 0;
                cyc(3);
                break;
        case 0x9a: { /*CALL far*/
                uint16_t off = getword();
                uint16_t seg = getword();
                push(CS);
                push(PCV);
                loadcs(seg);
                jump(off, is16 ? 26 : 34);
                break;
        }
        case 0x9b: /*WAIT (POLL is always active)*/
                cyc(2);
                break;
        case 0x9c: /*PUSHF*/
                push(psw());
                cycw(12, 1);
                break;
        case 0x9d: /*POPF*/
                set_psw(pop());
                cycw(12, 1);
                break;
        case 0x9e: /*SAHF*/
                FL = (FL & (0xff00 | MDW_BIT)) | (AH & 0xd5) | 2;
                cyc(2);
                break;
        case 0x9f: /*LAHF*/
                AH = (FL & 0xd5) | 2;
                cyc(2);
                break;

        case 0xa0: { /*MOV AL,[addr]*/
                uint32_t s = dseg();
                AL = rmb(s, getword());
                cyc(8);
                break;
        }
        case 0xa1: { /*MOV AX,[addr]*/
                uint32_t s = dseg();
                AX = rmw(s, getword());
                cycw(12, 1);
                break;
        }
        case 0xa2: { /*MOV [addr],AL*/
                uint32_t s = dseg();
                uint16_t a = getword();
                wmb(s, a, AL);
                cyc(8);
                break;
        }
        case 0xa3: { /*MOV [addr],AX*/
                uint32_t s = dseg();
                uint16_t a = getword();
                wmw(s, a, AX);
                cycw(12, 1);
                break;
        }
        case 0xa4:
                string_op(&op_movs8);
                break;
        case 0xa5:
                string_op(&op_movs16);
                break;
        case 0xa6:
                string_op(&op_cmps8);
                break;
        case 0xa7:
                string_op(&op_cmps16);
                break;
        case 0xa8: /*TEST AL,imm8*/
                t = AL;
                logic8(t & FETCH());
                cyc(2);
                break;
        case 0xa9: /*TEST AX,imm16*/
                t = AX;
                logic16(t & getword());
                cyc(2);
                break;
        case 0xaa:
                string_op(&op_stos8);
                break;
        case 0xab:
                string_op(&op_stos16);
                break;
        case 0xac:
                string_op(&op_lods8);
                break;
        case 0xad:
                string_op(&op_lods16);
                break;
        case 0xae:
                string_op(&op_scas8);
                break;
        case 0xaf:
                string_op(&op_scas16);
                break;

        case 0xc0:
                fetchea();
                shift_rm8(FETCH(), 7, 21);
                break;
        case 0xc1:
                fetchea();
                shift_rm16(FETCH(), 7, 29);
                break;
        case 0xd0:
                fetchea();
                shift_rm8(1, 3, 19);
                break;
        case 0xd1:
                fetchea();
                shift_rm16(1, 3, 27);
                break;
        case 0xd2:
                fetchea();
                shift_rm8(CL, 7, 21);
                break;
        case 0xd3:
                fetchea();
                shift_rm16(CL, 7, 29);
                break;

        case 0xc2: { /*RET imm16*/
                uint16_t n = getword();
                uint16_t ip = pop();
                SP = (SP + n) & 0xffff;
                jump(ip, is16 ? 15 : 19);
                break;
        }
        case 0xc3: /*RET*/
                jump(pop(), is16 ? 15 : 19);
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
                rm_cyc(2, 12, 0);
                break;
        case 0xc7: /*MOV Ew,imm16*/
                fetchea();
                seteaw(getword());
                rm_cyc(4, 16, 1);
                break;
        case 0xc8: { /*ENTER imm16,imm8 (the level is not masked)*/
                uint16_t size = getword();
                int level = FETCH(), i;
                uint16_t frame;
                push(BP);
                frame = SP;
                if (level > 0) {
                        for (i = 1; i <= level - 1; i++) {
                                BP = (BP - 2) & 0xffff;
                                push(rmw(ss, BP));
                        }
                        push(frame);
                }
                BP = frame;
                SP = (SP - size) & 0xffff;
                if (level == 0)
                        cycw(12, 1);
                else
                        cycw(8 + 16 * level, 2 * level);
                break;
        }
        case 0xc9: /*LEAVE*/
                SP = BP;
                BP = pop();
                cycw(12, 1);
                break;
        case 0xca: { /*RETF imm16*/
                uint16_t n = getword();
                uint16_t ip = pop();
                loadcs(pop());
                SP = (SP + n) & 0xffff;
                jump(ip, is16 ? 20 : 28);
                break;
        }
        case 0xcb: { /*RETF*/
                uint16_t ip = pop();
                loadcs(pop());
                jump(ip, is16 ? 20 : 28);
                break;
        }
        case 0xcc: /*INT 3*/
                interrupt(3, PCV);
                cycw(61 - JUMP_FETCH, 5);
                break;
        case 0xcd: { /*INT imm8*/
                int vector = FETCH();
                interrupt(vector, PCV);
                cycw(60 - JUMP_FETCH, 5);
                break;
        }
        case 0xce: /*INTO*/
                if (FL & F_V) {
                        interrupt(4, PCV);
                        cycw(62 - JUMP_FETCH, 5);
                } else
                        cyc(2);
                break;
        case 0xcf: { /*IRET*/
                uint16_t ip = pop();
                loadcs(pop());
                set_psw(pop());
                jump(ip, is16 ? 21 : 33);
                nmi_enable = 1;
                break;
        }

        case 0xd4: { /*AAM (by 0: AH = FFh, no interrupt)*/
                int base = FETCH();
                int al = AL;
                if (base == 0)
                        AH = 0xff;
                else {
                        AH = al / base;
                        AL = al % base;
                }
                logic8(AL);
                cyc(13);
                break;
        }
        case 0xd5: /*AAD (the immediate is ignored: always base 10)*/
                FETCH();
                AL = (AH * 10 + AL) & 0xff;
                AH = 0;
                logic8(AL);
                cyc(6);
                break;
        case 0xd6: /*XLAT, the slow way (no SALC on the V20)*/
                xlat();
                cyc(23);
                break;
        case 0xd7: /*XLAT*/
                xlat();
                cyc(8);
                break;

        case 0xe0: { /*LOOPNE*/
                int offset = sx8(FETCH());
                CX = (CX - 1) & 0xffff;
                if (CX != 0 && !(FL & F_Z))
                        jump(PCV + offset, 14);
                else
                        cyc(3);
                break;
        }
        case 0xe1: { /*LOOPE*/
                int offset = sx8(FETCH());
                CX = (CX - 1) & 0xffff;
                if (CX != 0 && (FL & F_Z))
                        jump(PCV + offset, 14);
                else
                        cyc(3);
                break;
        }
        case 0xe2: { /*LOOP*/
                int offset = sx8(FETCH());
                CX = (CX - 1) & 0xffff;
                if (CX != 0)
                        jump(PCV + offset, 13);
                else
                        cyc(3);
                break;
        }
        case 0xe3: { /*JCXZ*/
                int offset = sx8(FETCH());
                if (CX == 0)
                        jump(PCV + offset, 13);
                else
                        cyc(3);
                break;
        }
        case 0xe4: /*IN AL,imm8*/
                AL = inb(FETCH());
                cyc(8);
                break;
        case 0xe5: /*IN AX,imm8*/
                AX = in16(FETCH());
                cycw(12, 1);
                break;
        case 0xe6: { /*OUT imm8,AL*/
                int port = FETCH();
                outb(port, AL);
                cyc(8);
                break;
        }
        case 0xe7: { /*OUT imm8,AX*/
                int port = FETCH();
                out16(port, AX);
                cycw(12, 1);
                break;
        }
        case 0xe8: { /*CALL rel16*/
                uint16_t rel = getword();
                push(PCV);
                jump(PCV + rel, is16 ? 16 : 20);
                break;
        }
        case 0xe9: { /*JMP rel16*/
                uint16_t rel = getword();
                jump(PCV + rel, 11);
                break;
        }
        case 0xea: { /*JMP far*/
                uint16_t off = getword();
                uint16_t seg = getword();
                loadcs(seg);
                jump(off, 14);
                break;
        }
        case 0xeb: { /*JMP rel8*/
                int offset = sx8(FETCH());
                jump(PCV + offset, 10);
                break;
        }
        case 0xec: /*IN AL,DX*/
                AL = inb(DX);
                cyc(8);
                break;
        case 0xed: /*IN AX,DX*/
                AX = in16(DX);
                cycw(12, 1);
                break;
        case 0xee: /*OUT DX,AL*/
                outb(DX, AL);
                cyc(8);
                break;
        case 0xef: /*OUT DX,AX*/
                out16(DX, AX);
                cycw(12, 1);
                break;

        case 0xf0: /*LOCK*/
        case 0xf1:
                cyc(2);
                next_op();
                break;
        case 0xf4: /*HLT*/
                X.inhlt = 1;
                cyc(2);
                break;
        case 0xf5: /*CMC*/
                FL ^= F_C;
                cyc(2);
                break;
        case 0xf6:
                group_f6();
                break;
        case 0xf7:
                group_f7();
                break;
        case 0xf8: /*CLC*/
                FL &= ~F_C;
                cyc(2);
                break;
        case 0xf9: /*STC*/
                FL |= F_C;
                cyc(2);
                break;
        case 0xfa: /*CLI*/
                FL &= ~F_I;
                cyc(2);
                break;
        case 0xfb: /*STI: interrupts wait for one more instruction*/
                if (!(FL & F_I))
                        X.noint = 1;
                FL |= F_I;
                cyc(2);
                break;
        case 0xfc: /*CLD*/
                FL &= ~F_D;
                cyc(2);
                break;
        case 0xfd: /*STD*/
                FL |= F_D;
                cyc(2);
                break;
        case 0xfe: /*INC/DEC Eb*/
                fetchea();
                if (ea_reg >= 2) {
                        group_ff(ea_reg, 0);
                        break;
                }
                t = geteab();
                if (ea_reg == 0)
                        seteab(inc8(t));
                else
                        seteab(dec8(t));
                rm_cyc(2, 18, 0);
                break;
        case 0xff:
                fetchea();
                if (ea_reg == 0) { /*INC Ew*/
                        seteaw(inc16(geteaw()));
                        rm_cyc(2, 26, 2);
                } else if (ea_reg == 1) { /*DEC Ew*/
                        seteaw(dec16(geteaw()));
                        rm_cyc(2, 26, 2);
                } else
                        group_ff(ea_reg, 1);
                break;
        }
}

/* ---- 8080 emulation mode ---- */

/*8080 registers B C D E H L M A: CH CL DH DL BH BL (memory at DS:BX) AL*/
static int r80(int r) {
        switch (r) {
        case 0:
                return CH;
        case 1:
                return CL;
        case 2:
                return DH;
        case 3:
                return DL;
        case 4:
                return BH;
        case 5:
                return BL;
        case 6:
                return rmb(ds, BX);
        default:
                return AL;
        }
}
static void w80(int r, int v) {
        v &= 0xff;
        switch (r) {
        case 0:
                CH = v;
                break;
        case 1:
                CL = v;
                break;
        case 2:
                DH = v;
                break;
        case 3:
                DL = v;
                break;
        case 4:
                BH = v;
                break;
        case 5:
                BL = v;
                break;
        case 6:
                wmb(ds, BX, v);
                break;
        default:
                AL = v;
                break;
        }
}
/*Register pairs BC DE HL SP: CX DX BX BP*/
static const int rp80[4] = {1, 2, 3, 5};
/*The 8080 stack: SP is BP, in the DS segment*/
static void push80(int v) {
        uint16_t sp = (BP - 2) & 0xffff;
        wmw(ds, sp, v);
        BP = sp;
}
static uint16_t pop80(void) {
        uint16_t sp = BP;
        uint16_t v = rmw(ds, sp);
        BP = (sp + 2) & 0xffff;
        return v;
}

/*Rotates of A: only CY changes*/
static void setcy(int c) { FL = (FL & ~F_C) | c; }

/*The V20's ALU for 8080 ALU op op (ADD ADC SUB SBB ANA XRA ORA CMP); with
  AC_8080, AF as the 8080 has it (see the top of the file). Returns the
  result, or -1 for CMP.*/
static const int alu80[8] = {0, 2, 5, 3, 4, 6, 1, 7};
static int alu8080(int op, int a, int b) {
        int r = alu8(alu80[op], a, b);
#if AC_8080
        if (op == 2 || op == 3 || op == 7) /*SUB SBB CMP: not a borrow*/
                FL ^= F_A;
        else if (op == 4 && ((a | b) & 8)) /*ANA: bit 3 of either operand*/
                FL |= F_A;
#endif
        return r;
}

/*Conditions NZ Z NC C PO PE P M*/
static int cond80(int cc, uint16_t f) {
        switch (cc) {
        case 0:
                return !(f & F_Z);
        case 1:
                return (f & F_Z) != 0;
        case 2:
                return !(f & F_C);
        case 3:
                return (f & F_C) != 0;
        case 4:
                return !(f & F_P);
        case 5:
                return (f & F_P) != 0;
        case 6:
                return !(f & F_N);
        default:
                return (f & F_N) != 0;
        }
}
static void ret80(int c) { jump(pop80(), c); }
static void call80(int target, int c) {
        push80(PCV);
        jump(target, c);
}

static void run_8080(int op) {
        if (op >= 0x40 && op < 0x80) {
                int d = (op >> 3) & 7, s = op & 7;
                if (op == 0x76) { /*HLT*/
                        X.inhlt = 1;
                        cyc(7);
                } else { /*MOV d,s*/
                        w80(d, r80(s));
                        cyc((d == 6 || s == 6) ? 7 : 5);
                }
                return;
        }
        if (op >= 0x80 && op < 0xc0) { /*ADD ADC SUB SBB ANA XRA ORA CMP r*/
                int a, r, s = op & 7;
                carry_in = FL & F_C;
                a = AL;
                r = alu8080((op >> 3) & 7, a, r80(s));
                if (r >= 0)
                        AL = r;
                cyc(s == 6 ? 7 : 4);
                return;
        }
        if (op < 0x40) {
                int p = (op >> 4) & 3, r = (op >> 3) & 7;
                switch (op & 7) {
                case 4: /*INR r: CY unchanged*/
                        w80(r, inc8(r80(r)));
                        cyc(r == 6 ? 10 : 5);
                        return;
                case 5: /*DCR r*/
                        w80(r, dec8(r80(r)));
#if AC_8080
                        FL ^= F_A;
#endif
                        cyc(r == 6 ? 10 : 5);
                        return;
                case 6: /*MVI r,n*/
                        w80(r, FETCH());
                        cyc(r == 6 ? 10 : 7);
                        return;
                }
                switch (op & 15) {
                case 0x1: /*LXI rp,nn*/
                        REG(rp80[p]).w = getword();
                        cyc(10);
                        return;
                case 0x3: /*INX rp*/
                        REG(rp80[p]).w = (REG(rp80[p]).w + 1) & 0xffff;
                        cyc(5);
                        return;
                case 0xb: /*DCX rp*/
                        REG(rp80[p]).w = (REG(rp80[p]).w - 1) & 0xffff;
                        cyc(5);
                        return;
                case 0x9: { /*DAD rp: only CY changes*/
                        uint32_t s = BX + REG(rp80[p]).w;
                        BX = s & 0xffff;
                        FL = (FL & ~F_C) | (s > 0xffff ? F_C : 0);
                        cyc(10);
                        return;
                }
                }
                switch (op) {
                case 0x02: /*STAX B*/
                        wmb(ds, CX, AL);
                        cyc(7);
                        break;
                case 0x12: /*STAX D*/
                        wmb(ds, DX, AL);
                        cyc(7);
                        break;
                case 0x0a: /*LDAX B*/
                        AL = rmb(ds, CX);
                        cyc(7);
                        break;
                case 0x1a: /*LDAX D*/
                        AL = rmb(ds, DX);
                        cyc(7);
                        break;
                case 0x22: /*SHLD*/
                        wmw(ds, getword(), BX);
                        cyc(16);
                        break;
                case 0x2a: /*LHLD*/
                        BX = rmw(ds, getword());
                        cyc(16);
                        break;
                case 0x32: /*STA*/
                        wmb(ds, getword(), AL);
                        cyc(13);
                        break;
                case 0x3a: /*LDA*/
                        AL = rmb(ds, getword());
                        cyc(13);
                        break;
                case 0x07: { /*RLC*/
                        int a = AL, c = a >> 7;
                        AL = ((a << 1) & 0xff) | c;
                        setcy(c);
                        cyc(4);
                        break;
                }
                case 0x0f: { /*RRC*/
                        int a = AL, c = a & 1;
                        AL = (a >> 1) | (c << 7);
                        setcy(c);
                        cyc(4);
                        break;
                }
                case 0x17: { /*RAL*/
                        int a = AL;
                        AL = ((a << 1) & 0xff) | (FL & F_C);
                        setcy(a >> 7);
                        cyc(4);
                        break;
                }
                case 0x1f: { /*RAR*/
                        int a = AL;
                        AL = (a >> 1) | ((FL & F_C) << 7);
                        setcy(a & 1);
                        cyc(4);
                        break;
                }
                case 0x27: { /*DAA*/
#if !AC_8080
                        op_daa(); /*the V20's x86 DAA (2 clocks)*/
                        cyc(2);   /*the 8080's 4*/
#else
                        /*As on the 8080: the high digit is adjusted when A >
                          99h (x86 DAA checks A > 9Fh when AF is set), and AC is
                          the carry out of bit 3 of the adjustment*/
                        int a = AL, f = FL, corr = 0, cy = f & F_C, ac, res;
                        if ((a & 0xf) > 9 || (f & F_A))
                                corr = 6;
                        if (a > 0x99 || cy) {
                                corr += 0x60;
                                cy = F_C;
                        }
                        ac = ((a & 0xf) + (corr & 0xf) > 0xf) ? F_A : 0;
                        res = (a + corr) & 0xff;
                        AL = res;
                        FL = (f & ~0xd5) | znp8[res] | ac | cy;
                        cyc(4);
#endif
                        break;
                }
                case 0x2f: /*CMA*/
                        AL = ~AL & 0xff;
                        cyc(4);
                        break;
                case 0x37: /*STC*/
                        FL |= F_C;
                        cyc(4);
                        break;
                case 0x3f: /*CMC*/
                        FL ^= F_C;
                        cyc(4);
                        break;
                default: /*00 NOP; 08-38 undefined: NOP, as on the 8080*/
                        cyc(4);
                        break;
                }
                return;
        }

        /*C0-FF*/
        switch (op & 7) {
        case 0: /*Rcc*/
                if (cond80((op >> 3) & 7, FL))
                        ret80(11);
                else
                        cyc(5);
                return;
        case 2: { /*Jcc*/
                uint16_t tgt = getword();
                if (cond80((op >> 3) & 7, FL))
                        jump(tgt, 10);
                else
                        cyc(10);
                return;
        }
        case 4: { /*Ccc*/
                uint16_t tgt = getword();
                if (cond80((op >> 3) & 7, FL))
                        call80(tgt, 17);
                else
                        cyc(11);
                return;
        }
        case 6: { /*ADI ACI SUI SBI ANI XRI ORI CPI*/
                int a, r;
                carry_in = FL & F_C;
                a = AL;
                r = alu8080((op >> 3) & 7, a, FETCH());
                if (r >= 0)
                        AL = r;
                cyc(7);
                return;
        }
        case 7: /*RST n*/
                call80(op & 0x38, 11);
                return;
        }
        switch (op) {
        case 0xc1: /*POP rp*/
        case 0xd1:
        case 0xe1:
                REG(rp80[(op >> 4) & 3]).w = pop80();
                cyc(10);
                break;
        case 0xc5: /*PUSH rp*/
        case 0xd5:
        case 0xe5:
                push80(REG(rp80[(op >> 4) & 3]).w);
                cyc(11);
                break;
        case 0xf1: { /*POP PSW: A and the low byte of the flags*/
                uint16_t v = pop80();
                AL = v >> 8;
                FL = (FL & (0xff00 | MDW_BIT)) | (v & 0xd5) | 2;
                cyc(10);
                break;
        }
        case 0xf5: /*PUSH PSW*/
                push80((AL << 8) | (FL & 0xd5) | 2);
                cyc(11);
                break;
        case 0xc3: /*JMP*/
        case 0xcb: /*undefined: JMP, as on the 8080*/
                jump(getword(), 10);
                break;
        case 0xc9: /*RET*/
        case 0xd9: /*undefined: RET, as on the 8080*/
                ret80(10);
                break;
        case 0xcd: /*CALL*/
        case 0xdd: /*undefined: CALL, as on the 8080*/
        case 0xfd:
                call80(getword(), 17);
                break;
        case 0xd3: { /*OUT n*/
                int port = FETCH();
                outb(port, AL);
                cyc(10);
                break;
        }
        case 0xdb: /*IN n*/
                AL = inb(FETCH());
                cyc(10);
                break;
        case 0xe3: { /*XTHL*/
                uint16_t v = rmw(ds, BP);
                wmw(ds, BP, BX);
                BX = v;
                cyc(18);
                break;
        }
        case 0xe9: /*PCHL*/
                jump(BX, 5 + JUMP_FETCH);
                break;
        case 0xeb: { /*XCHG*/
                uint16_t tmp = DX;
                DX = BX;
                BX = tmp;
                cyc(4);
                break;
        }
        case 0xf3: /*DI*/
                FL &= ~F_I;
                cyc(4);
                break;
        case 0xfb: /*EI*/
                if (!(FL & F_I))
                        X.noint = 1;
                FL |= F_I;
                cyc(4);
                break;
        case 0xf9: /*SPHL*/
                BP = BX;
                cyc(5);
                break;
        case 0xed: { /*ED: CALLN imm8 (ED ED) and RETEM (ED FD), the V20's own*/
                int op2 = FETCH();
                if (op2 == 0xed) { /*CALLN: a native routine, MD = 0 pushed*/
                        int vector = FETCH();
                        push(psw());
                        push(CS);
                        push(PCV);
                        FL &= ~EM_BIT;
                        PCV = rmw(0, vector * 4);
                        loadcs(rmw(0, vector * 4 + 2));
                        FETCHCLEAR();
                        cycw(58 - JUMP_FETCH, 5);
                } else if (op2 == 0xfd) { /*RETEM: back to native mode, MD write-protected*/
                        uint16_t ip = pop(), v;
                        loadcs(pop());
                        v = pop();
                        FL = (v & FLAGS_MASK) | 2;
                        jump(ip, is16 ? 27 : 39);
                } else
                        cyc(4);
                break;
        }
        }
}

/*One instruction, with its prefixes*/
static void run_one(void) {
        uint16_t f = FL;
        ins_start = PCV;
        seg_ovr_set = 0;
        rep_mode = 0;
        carry_in = f & F_C;
        trap_after = f & F_T;
        if (f & EM_BIT) {
                run_8080(FETCH());
                return;
        }
        next_op();
}

/* ---- What MetaPC calls (see src/cplugin/c-plugins.c) ---- */

int metapc_cpu_init(void) {
        int c, i;

        for (c = 0; c < 256; c++) {
                int d = 0;
                uint16_t v;
                for (i = 0; i < 8; i++)
                        if (c & (1 << i))
                                d++;
                v = (d & 1) ? 0 : F_P;
                if (c == 0)
                        v |= F_Z;
                if (c & 0x80)
                        v |= F_N;
                znp8[c] = v;
        }
        for (c = 0; c < 65536; c++) {
                uint16_t v = znp8[c & 0xff] & F_P;
                if (c == 0)
                        v |= F_Z;
                if (c & 0x8000)
                        v |= F_N;
                znp16[c] = v;
        }
        pclog("nec: NEC V20/V30 core loaded. Its clock counts are approximate (measured on a V20), "
              "and its 8080 emulation mode is not yet checked against a real chip.\n");
        return 0;
}

void metapc_cpu_exec(int cycs) {
        is16 = is8086;
        fpu_present = hasfpu;
        cpu_state.ssegs = 0;
        cycles += cycs;
        while (cycles > 0) {
                int taken = 0, used;

                X.cycdiff = cycles;
                X.current_diff = 0;
                cycles -= X.nextcyc;
                X.nextcyc = 0;
                X.fetchclocks = 0;

                /*At the instruction boundary: the single-step trap of the last
                  instruction, an NMI, or an interrupt request, unless the last
                  instruction holds them off.*/
                if (!X.noint) {
                        if (trap_after && (FL & F_T)) {
                                interrupt(1, PCV);
                                taken = 1;
                        } else if (nmi && nmi_enable && nmi_mask) {
                                interrupt(2, PCV);
                                nmi_enable = 0;
                                taken = 1;
                        } else if ((FL & F_I) && (pic.pend & ~pic.mask)) {
                                uint8_t vector = picinterrupt();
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
                        cycw(61 - JUMP_FETCH, 5);
                } else if (X.inhlt) {
                        /*An interrupt request ends HLT even with IF clear (it is
                          not taken then).*/
                        if (pic.pend & ~pic.mask)
                                X.inhlt = 0;
                        cyc(2);
                } else {
                        cpu_state.oldpc = PCV;
                        run_one();
                        PCV &= 0xffff;
                }

                FETCHADD(((X.cycdiff - cycles) - X.memcycs) - X.fetchclocks);
                used = X.cycdiff - cycles;
                if (used < X.memcycs)
                        cycles -= X.memcycs - used;
                X.memcycs = 0;

                insc++;
                clockhardware();
                metapc_ins++;
        }
}
