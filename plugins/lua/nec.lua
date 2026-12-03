--[[
  nec.lua - NEC V20 (uPD70108) and V30 (uPD70116) CPU core for MetaPC, as a
  Lua component plugin.

  A new CPU for MetaPC: PCem has no V20/V30 core. This one is built on
  plugins/lua/186.lua (itself built on plugins/lua/808x.lua, the Lua port of
  src/cpu/808x.c, the 8088/8086 core of PCem): the prefetch queue, the bus
  and timer bookkeeping and the state it shares with the C core come from
  there; the instructions follow the V20/V30 as NEC documents them and as the
  hardware-generated SingleStepTests V20 suite shows them (see "Sources").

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
  8088 CPU list and the V30 models to the 8086 one, as two new CPU types (V20,
  set up like an 8088: 8-bit bus and a 4-byte prefetch queue; V30, set up like
  an 8086: 16-bit bus and a 6-byte queue).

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
  docs/lua-plugins.md):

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
  - Daniel Balsom, V20/V30 microcode disassembly (x86_microcode, v20): which
    instructions the 8080 mode has. https://github.com/dbalsom/x86_microcode

  For the 8080 emulation mode:

  - NEC V20/V30 user's manual (datasheets.chipdb.org, NEC section): the 8080
    register and flag correspondence, BRKEM, CALLN, RETEM, and the MD flag.
  - Intel, "8080 Microcomputer Systems User's Manual" (September 1975): the
    8080 instruction set, its flags (the auxiliary carry, DAA) and the clock
    states used for the 8080 instructions here.
  - The VCFed forum thread on running CP/M-80 programs on a V20 (22NICE,
    V2080): how PC software uses the mode. https://forum.vcfed.org/
  - Wikipedia, "NEC V20" (the mode's history and use) and "Half-carry flag"
    (the 8080's AC after subtractions).
  - Test programs for 8080 CP/M (not part of MetaPC; tests/test-nec runs them
    with "cpm", see tests/cpunec/README.md): Microcosm Associates' TST8080
    (1980), Ian Bartholomew's 8080PRE and 8080EXM (8080 version of Frank
    Cringle's Z80 instruction exerciser) and SuperSoft Associates' CPUTEST,
    as gathered in https://github.com/superzazu/8080 (cpu_tests). TST8080 and
    8080PRE pass with either AC_8080 setting; CPUTEST and all 25 groups of
    8080EXM pass with AC_8080 = true.

  ---------------------------------------------------------------------------

  How it works

  As 186.lua: a CPU plugin (kind "cpu", see src/lua/lua-cpu.c) whose init()
  binds the plugin API and returns the function MetaPC calls to run the CPU
  for a slice of time. The registers live in the emulator's cpu_state. Two
  bits of cpu_state.flags no x86 flag uses hold the V20's own state, so it
  survives save states and resets (which clear the flags): bit 15 set means
  emulation mode (MD = 0), bit 5 set means MD may be written (after BRKEM).

  To try changes, copy this file to the "lua" folder of your plugin path
  (~/.pcem/plugins/lua); a plugin there replaces the one that ships with
  MetaPC. Then run the tests: tests/test-nec (see tests/cpunec/README.md).
]]

-- ENABLED: whether MetaPC uses this plugin. true: the V20 and V30 models are
-- offered in the 8088 and 8086 CPU lists and run on this core. false: the
-- plugin is left out and the models are not offered. Change it and restart
-- MetaPC; nothing else needs to change.
local ENABLED = true

-- AC_8080: the auxiliary carry (AF) after the 8080 instructions that
-- subtract (SUB, SBB, CMP, their immediate forms, DCR) and after ANA, and DAA,
-- in emulation mode. false: as the V20's x86 instructions do (AC is a borrow
-- out of bit 3; ANA clears it; DAA is x86 DAA, which also adjusts the high
-- digit differently when AC is set: A > 9Fh instead of 99h). true: as a real
-- 8080 does (no borrow out of bit 3; ANA: bit 3 of either operand; DAA: the
-- 8080's, AC the carry out of bit 3 of its adjustment). Which one the V20 does is not known yet
-- (no tests from a real chip); this only matters to a program that looks at
-- AC itself (DAA after a subtraction is not valid on the 8080).
local AC_8080 = false

local ffi = require("ffi")
local bit = require("bit")

local band, bor, bxor, bnot = bit.band, bit.bor, bit.bxor, bit.bnot
local lshift, rshift, arshift, tobit = bit.lshift, bit.rshift, bit.arshift, bit.tobit
local floor = math.floor

-- Flags
local C_FLAG, P_FLAG, A_FLAG, Z_FLAG = 0x0001, 0x0004, 0x0010, 0x0040
local N_FLAG, T_FLAG, I_FLAG, D_FLAG, V_FLAG = 0x0080, 0x0100, 0x0200, 0x0400, 0x0800
local ARITH = 0x08d5 -- CF PF AF ZF SF OF
local NOT_ARITH = bnot(ARITH)
local NOT_IT = bnot(bor(I_FLAG, T_FLAG))
local FLAGS_MASK = 0x0fd5 -- the x86 flags
-- The V20's own state, in bits of cpu_state.flags no flag uses (see "How it
-- works" at the top): emulation mode (MD = 0), and MD write-enabled.
local EM_BIT, MDW_BIT = 0x8000, 0x0020
local NOT_EM = bnot(EM_BIT)

-- Clocks counted in a taken jump for fetching the first byte at the target,
-- which this core charges when it fetches that byte.
local JUMP_FETCH = 4

local function sx8(v)
        if v >= 0x80 then return v - 0x100 end
        return v
end
local function sx16(v)
        if v >= 0x8000 then return v - 0x10000 end
        return v
end
-- C integer division (truncating towards zero)
local function cdiv(a, b)
        local q = a / b
        if q >= 0 then return floor(q) end
        return -floor(-q)
end

-- Sign, zero and parity flags of a byte and of a word (the parity is the low
-- byte's).
local znp8, znp16 = {}, {}
for c = 0, 255 do
        local d = 0
        for i = 0, 7 do
                if band(c, lshift(1, i)) ~= 0 then d = d + 1 end
        end
        local v = (d % 2 == 1) and 0 or P_FLAG
        if c == 0 then v = bor(v, Z_FLAG) end
        if band(c, 0x80) ~= 0 then v = bor(v, N_FLAG) end
        znp8[c] = v
end
for c = 0, 65535 do
        local v = band(znp8[band(c, 0xff)], P_FLAG)
        if c == 0 then v = bor(v, Z_FLAG) end
        if band(c, 0x8000) ~= 0 then v = bor(v, N_FLAG) end
        znp16[c] = v
end

-- ModR/M addressing: base and index registers (BX=3 BP=5 SI=6 DI=7) and
-- whether the r/m value addresses the stack segment by default.
local ea_base = { [0] = 3, 3, 5, 5, 6, 7, 5, 3 }
local ea_index = { [0] = 6, 7, 6, 7 }
local ea_ss = { [2] = true, [3] = true, [6] = true }

-- Pointer to one field of a C structure, so hot code reads it as P[0]
local function field(s, ctype, name, ftype)
        return ffi.cast(ftype .. " *", ffi.cast("uint8_t *", s) + ffi.offsetof(ctype, name))
end

local function init(api)
        local M = pcem.bind(api.machine)   -- memory, ports, interrupts, clock
        local X86 = pcem.bind(api.x86)     -- the CPU state shared with the C cores
        local S = X86.cpu
        local X = X86.x808x        -- prefetch and timer state shared with 808x.c
        local R = S.regs           -- AX CX DX BX SP BP SI DI
        local PC = field(S, "cpu_state_t", "pc", "uint32_t")
        local OLDPC = field(S, "cpu_state_t", "oldpc", "uint32_t")
        local EA = field(S, "cpu_state_t", "eaaddr", "uint32_t")
        local FL = field(S, "cpu_state_t", "flags", "uint16_t")
        local SSEGS = field(S, "cpu_state_t", "ssegs", "int8_t")
        local CYC = field(S, "cpu_state_t", "_cycles", "int")
        local RMR = field(S, "cpu_state_t", "rm_data", "int8_t")   -- rm, mod, reg
        local SCS = field(S, "cpu_state_t", "seg_cs", "x86seg")
        local SDS = field(S, "cpu_state_t", "seg_ds", "x86seg")
        local SES = field(S, "cpu_state_t", "seg_es", "x86seg")
        local SSS = field(S, "cpu_state_t", "seg_ss", "x86seg")
        local EASEG, RMDAT = X86.easeg, X86.rmdat
        local IS8086, HASFPU = X86.is8086, X86.hasfpu
        local NMI, NMI_ENABLE, NMI_MASK = M.nmi, M.nmi_enable, M.nmi_mask
        local INS, INSC = M.ins, M.insc
        local PIC = M.pic
        local TSC, XT_MULTI, TIMER_TARGET = M.tsc, M.xt_cpu_multi, M.timer_target
        local RL, WL = M.readlookup2, M.writelookup2

        local readmembl, writemembl = M.readmembl, M.writemembl
        local inb, outb = M.inb, M.outb
        local loadseg, loadcs = X86.loadseg, X86.loadcs
        local picinterrupt, timer_process, fpu_op = M.picinterrupt, M.timer_process, X86.fpu_op_808x

        local int64 = ffi.typeof("int64_t")
        local NO_PAGE = ffi.cast("uint8_t *", ffi.cast("intptr_t", -1))
        local TWO32 = 4294967296ULL

        pcem.log("nec: NEC V20/V30 core loaded. Its clock counts are approximate (measured on a V20), " ..
                 "and its 8080 emulation mode is not yet checked against a real chip.\n")

        -- Per-slice copies of settings that only change between slices
        local is16 = 0       -- 1: V30 (16-bit bus), 0: V20 (8-bit bus)
        local hasfpu = 0
        -- Per-instruction state
        local tempc = 0                -- the carry flag when the instruction started
        local rmdat, cpu_mod, cpu_rm, cpu_reg = 0, 0, 0, 0
        local ea_seg, ea_off = 0, 0    -- segment base and offset of the memory operand (kept: LEA r,r)
        local seg_ovr = -1             -- base of the segment named by a prefix, or -1
        local rep_mode = 0             -- 0, or the REP prefix (F2, F3, 64 or 65)
        local ins_start = 0            -- IP of the instruction's first byte (its first prefix)
        local trap_after = 0           -- TF when the instruction started

        local function cyc(n) CYC[0] = CYC[0] - n end
        -- Clocks of the V20 (c); the V30 takes 4 less for each word that
        -- goes to or from memory (its bus moves a word at once).
        local function cycw(c, words)
                if is16 ~= 0 then c = c - 4 * words end
                CYC[0] = CYC[0] - c
        end

        ---------------------------------------------------------------------
        -- Memory. Guest RAM is only ever read and written as bytes: LuaJIT
        -- takes FFI accesses of different types for different memory.
        ---------------------------------------------------------------------

        local function rbyte(a) -- a physical address, no bus cycle counted
                local p = RL[0][rshift(a, 12)]
                if p == NO_PAGE then return readmembl(a) end
                return p[a]
        end
        local function wbyte(a, v)
                local p = WL[0][rshift(a, 12)]
                if p == NO_PAGE then writemembl(a, v) else p[a] = v end
        end

        -- Bus cycles, for the prefetch model: a byte takes one; a word takes
        -- one on the V30 at an even address, and two otherwise.
        local function wordbus(pa)
                if is16 ~= 0 and band(pa, 1) == 0 then
                        X.memcycs = X.memcycs + 4
                else
                        X.memcycs = X.memcycs + 8
                end
        end

        local function rmb(s, a)
                X.memcycs = X.memcycs + 4
                return rbyte(band(s + a, 0xfffff))
        end
        -- The second byte of a word at offset FFFFh is at offset 0 of the
        -- same segment, as on the 8086.
        local function rmw(s, a)
                local pa = band(s + a, 0xfffff)
                wordbus(pa)
                return bor(rbyte(pa), lshift(rbyte(band(s + band(a + 1, 0xffff), 0xfffff)), 8))
        end
        local function wmb(s, a, v)
                X.memcycs = X.memcycs + 4
                wbyte(band(s + a, 0xfffff), band(v, 0xff))
        end
        local function wmw(s, a, v)
                local pa = band(s + a, 0xfffff)
                wordbus(pa)
                wbyte(pa, band(v, 0xff))
                wbyte(band(s + band(a + 1, 0xffff), 0xfffff), band(rshift(v, 8), 0xff))
        end

        ---------------------------------------------------------------------
        -- Prefetch queue, as in 808x.c (6 bytes filled a word at a time on
        -- the V30, 4 bytes a byte at a time on the V20)
        ---------------------------------------------------------------------

        local function FETCH()
                local temp
                if X.prefetchw == 0 then
                        local d = 4 - band(X.fetchcycles, 3)
                        CYC[0] = CYC[0] - d
                        X.fetchclocks = X.fetchclocks + d
                        X.fetchcycles = 4
                        temp = rbyte(band(SCS.base + PC[0], 0xfffff))
                        local pc = band(PC[0] + 1, 0xffff)
                        PC[0] = pc
                        X.prefetchpc = pc
                        if is16 ~= 0 and band(pc, 1) ~= 0 then
                                X.prefetchqueue[0] = rbyte(band(SCS.base + pc, 0xfffff))
                                X.prefetchpc = band(pc + 1, 0xffff)
                                X.prefetchw = 1
                        end
                else
                        local q = X.prefetchqueue
                        temp = q[0]
                        q[0] = q[1]
                        q[1] = q[2]
                        q[2] = q[3]
                        q[3] = q[4]
                        q[4] = q[5]
                        X.prefetchw = X.prefetchw - 1
                        X.fetchcycles = X.fetchcycles - 4
                        PC[0] = band(PC[0] + 1, 0xffff)
                end
                return temp
        end

        local function prefetch_fill()
                if is16 ~= 0 and band(X.prefetchpc, 1) == 0 then
                        X.prefetchqueue[X.prefetchw] = rbyte(band(SCS.base + X.prefetchpc, 0xfffff))
                        X.prefetchpc = band(X.prefetchpc + 1, 0xffff)
                        X.prefetchw = X.prefetchw + 1
                end
                if X.prefetchw < 6 then
                        X.prefetchqueue[X.prefetchw] = rbyte(band(SCS.base + X.prefetchpc, 0xfffff))
                        X.prefetchpc = band(X.prefetchpc + 1, 0xffff)
                        X.prefetchw = X.prefetchw + 1
                end
        end

        -- c idle bus clocks: prefetch a bus cycle for every 4 of them, as
        -- 808x.c does (the loop written out; see FETCHADD in 808x.lua).
        local function FETCHADD(c)
                if c < 0 then return end
                if X.prefetchw > (is16 ~= 0 and 4 or 3) then return end
                local d = c + band(X.fetchcycles, 3)
                local limit = is16 ~= 0 and 6 or 4
                if d > 3 and X.prefetchw < limit then
                        d = d - 4
                        prefetch_fill()
                        if d > 3 and X.prefetchw < limit then
                                d = d - 4
                                prefetch_fill()
                                if d > 3 and X.prefetchw < limit then
                                        d = d - 4
                                        prefetch_fill()
                                        if d > 3 and X.prefetchw < limit then
                                                d = d - 4
                                                prefetch_fill()
                                                if d > 3 and X.prefetchw < limit then
                                                        d = d - 4
                                                        prefetch_fill()
                                                        if d > 3 and X.prefetchw < limit then
                                                                prefetch_fill()
                                                        end
                                                end
                                        end
                                end
                        end
                end
                local f = X.fetchcycles + c
                if f > 16 then f = 16 end
                X.fetchcycles = f
        end

        local function FETCHCLEAR()
                X.prefetchpc = band(PC[0], 0xffff)
                X.prefetchw = 0
                X.memcycs = X.cycdiff - CYC[0]
                X.fetchclocks = 0
        end

        local function getword()
                local lo = FETCH()
                return bor(lo, lshift(FETCH(), 8))
        end

        ---------------------------------------------------------------------
        -- Registers and ModR/M operands
        ---------------------------------------------------------------------

        local function getr8(r)
                if r >= 4 then return R[r - 4].b.h end
                return R[r].b.l
        end
        local function setr8(r, v)
                if r >= 4 then R[r - 4].b.h = band(v, 0xff) else R[r].b.l = band(v, 0xff) end
        end

        -- The segment of a data access that a prefix can override
        local function dseg()
                if seg_ovr >= 0 then return seg_ovr end
                return SDS.base
        end

        local function fetchea()
                rmdat = FETCH()
                cpu_reg = band(rshift(rmdat, 3), 7)
                cpu_mod = rshift(rmdat, 6)
                cpu_rm = band(rmdat, 7)
                if cpu_mod == 3 then return end
                local ea
                if cpu_mod == 0 and cpu_rm == 6 then
                        ea = getword()
                        ea_seg = SDS.base
                else
                        if cpu_mod == 0 then
                                ea = 0
                        elseif cpu_mod == 1 then
                                ea = sx8(FETCH())
                        else
                                ea = getword()
                        end
                        ea = ea + R[ea_base[cpu_rm]].w
                        local index = ea_index[cpu_rm]
                        if index then ea = ea + R[index].w end
                        ea_seg = ea_ss[cpu_rm] and SSS.base or SDS.base
                end
                if seg_ovr >= 0 then ea_seg = seg_ovr end
                ea_off = band(ea, 0xffff)
        end

        local function geteab()
                if cpu_mod == 3 then return getr8(cpu_rm) end
                return rmb(ea_seg, ea_off)
        end
        local function geteaw()
                if cpu_mod == 3 then return R[cpu_rm].w end
                return rmw(ea_seg, ea_off)
        end
        local function seteab(v)
                if cpu_mod == 3 then setr8(cpu_rm, v) else wmb(ea_seg, ea_off, v) end
        end
        local function seteaw(v)
                if cpu_mod == 3 then R[cpu_rm].w = band(v, 0xffff) else wmw(ea_seg, ea_off, v) end
        end
        -- The word after the memory operand (far pointers, BOUND)
        local function geteaw2()
                return rmw(ea_seg, band(ea_off + 2, 0xffff))
        end

        ---------------------------------------------------------------------
        -- Flags
        ---------------------------------------------------------------------

        local function setznp8(v) FL[0] = bor(band(FL[0], bnot(0xc4)), znp8[v]) end
        local function setznp16(v) FL[0] = bor(band(FL[0], bnot(0xc4)), znp16[v]) end

        -- The flags as the stack sees them: bits 12-14 set, bit 15 the MD
        -- flag (1 in native mode).
        local function psw()
                local f = FL[0]
                local v = bor(band(f, FLAGS_MASK), 0x7002)
                if band(f, EM_BIT) == 0 then v = bor(v, 0x8000) end
                return v
        end
        -- Load the flags from the stack (POPF, IRET): MD only changes when it
        -- is write-enabled (after BRKEM).
        local function set_psw(v)
                local f = FL[0]
                local keep = band(f, bor(EM_BIT, MDW_BIT))
                if band(f, MDW_BIT) ~= 0 then
                        keep = MDW_BIT
                        if band(v, 0x8000) == 0 then keep = bor(keep, EM_BIT) end
                end
                FL[0] = bor(band(v, FLAGS_MASK), 2, keep)
        end

        -- a + b (+ carry) = r: the flags of an addition, returns the result
        local function add8(a, b, r)
                local res = band(r, 0xff)
                local f = bor(band(FL[0], NOT_ARITH), znp8[res])
                if r > 0xff then f = bor(f, C_FLAG) end
                if band(band(bxor(a, res), bxor(b, res)), 0x80) ~= 0 then f = bor(f, V_FLAG) end
                if band(bxor(bxor(a, b), res), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
                return res
        end
        local function add16(a, b, r)
                local res = band(r, 0xffff)
                local f = bor(band(FL[0], NOT_ARITH), znp16[res])
                if r > 0xffff then f = bor(f, C_FLAG) end
                if band(band(bxor(a, res), bxor(b, res)), 0x8000) ~= 0 then f = bor(f, V_FLAG) end
                if band(bxor(bxor(a, b), res), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
                return res
        end
        -- a - b (- borrow) = r
        local function sub8(a, b, r)
                local res = band(r, 0xff)
                local f = bor(band(FL[0], NOT_ARITH), znp8[res])
                if r < 0 then f = bor(f, C_FLAG) end
                if band(band(bxor(a, b), bxor(a, res)), 0x80) ~= 0 then f = bor(f, V_FLAG) end
                if band(bxor(bxor(a, b), res), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
                return res
        end
        local function sub16(a, b, r)
                local res = band(r, 0xffff)
                local f = bor(band(FL[0], NOT_ARITH), znp16[res])
                if r < 0 then f = bor(f, C_FLAG) end
                if band(band(bxor(a, b), bxor(a, res)), 0x8000) ~= 0 then f = bor(f, V_FLAG) end
                if band(bxor(bxor(a, b), res), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
                return res
        end
        local function logic8(r)
                FL[0] = bor(band(FL[0], NOT_ARITH), znp8[r])
                return r
        end
        local function logic16(r)
                FL[0] = bor(band(FL[0], NOT_ARITH), znp16[r])
                return r
        end

        -- The eight ALU operations of opcodes 00-3F and 80-83. They set the
        -- flags and return the result, or nil for CMP.
        local alu8 = {
                [0] = function(a, b) return add8(a, b, a + b) end,
                function(a, b) return logic8(bor(a, b)) end,
                function(a, b) return add8(a, b, a + b + tempc) end,
                function(a, b) return sub8(a, b, a - b - tempc) end,
                function(a, b) return logic8(band(a, b)) end,
                function(a, b) return sub8(a, b, a - b) end,
                function(a, b) return logic8(bxor(a, b)) end,
                function(a, b) sub8(a, b, a - b) return nil end,
        }
        local alu16 = {
                [0] = function(a, b) return add16(a, b, a + b) end,
                function(a, b) return logic16(bor(a, b)) end,
                function(a, b) return add16(a, b, a + b + tempc) end,
                function(a, b) return sub16(a, b, a - b - tempc) end,
                function(a, b) return logic16(band(a, b)) end,
                function(a, b) return sub16(a, b, a - b) end,
                function(a, b) return logic16(bxor(a, b)) end,
                function(a, b) sub16(a, b, a - b) return nil end,
        }

        local function inc8(v)
                local c = band(FL[0], C_FLAG)
                local r = add8(v, 1, v + 1)
                FL[0] = bor(band(FL[0], bnot(C_FLAG)), c)
                return r
        end
        local function dec8(v)
                local c = band(FL[0], C_FLAG)
                local r = sub8(v, 1, v - 1)
                FL[0] = bor(band(FL[0], bnot(C_FLAG)), c)
                return r
        end
        local function inc16(v)
                local c = band(FL[0], C_FLAG)
                local r = add16(v, 1, v + 1)
                FL[0] = bor(band(FL[0], bnot(C_FLAG)), c)
                return r
        end
        local function dec16(v)
                local c = band(FL[0], C_FLAG)
                local r = sub16(v, 1, v - 1)
                FL[0] = bor(band(FL[0], bnot(C_FLAG)), c)
                return r
        end

        -- DAA and DAS of a byte, as on the 8086: with AF set, the second
        -- adjustment happens above 9Fh rather than 99h. Return the result,
        -- the carry and AF (the caller sets the flags).
        local function daa(al, cf, af)
                local r, c, a = al, false, false
                if band(al, 0xf) > 9 or af then
                        r = band(r + 6, 0xff)
                        a = true
                end
                if al > (af and 0x9f or 0x99) or cf then
                        r = band(r + 0x60, 0xff)
                        c = true
                end
                return r, c, a
        end
        local function das(al, cf, af)
                local r, c, a = al, false, false
                if band(al, 0xf) > 9 or af then
                        r = band(r - 6, 0xff)
                        a = true
                end
                if al > (af and 0x9f or 0x99) or cf then
                        r = band(r - 0x60, 0xff)
                        c = true
                end
                return r, c, a
        end

        -- Shifts and rotates (sub is the ModR/M reg field; 6 is SHL on the
        -- V20) of v, n times (1 to 255), on w bits; returns the result.
        local function shift(sub, v, n, w)
                local top = w == 8 and 0x80 or 0x8000
                local mask = w == 8 and 0xff or 0xffff
                local f = FL[0]
                local cf = band(f, C_FLAG)
                if sub == 0 then -- ROL
                        for _ = 1, n do
                                cf = band(v, top) ~= 0 and 1 or 0
                                v = bor(band(lshift(v, 1), mask), cf)
                        end
                        f = bor(band(f, bnot(bor(C_FLAG, V_FLAG))), cf)
                        if (band(v, top) ~= 0) ~= (cf ~= 0) then f = bor(f, V_FLAG) end
                elseif sub == 1 then -- ROR
                        for _ = 1, n do
                                cf = band(v, 1)
                                v = rshift(v, 1)
                                if cf ~= 0 then v = bor(v, top) end
                        end
                        f = bor(band(f, bnot(bor(C_FLAG, V_FLAG))), cf)
                        if (band(v, top) ~= 0) ~= (band(v, rshift(top, 1)) ~= 0) then f = bor(f, V_FLAG) end
                elseif sub == 2 then -- RCL
                        for _ = 1, n do
                                local out = band(v, top) ~= 0 and 1 or 0
                                v = bor(band(lshift(v, 1), mask), cf)
                                cf = out
                        end
                        f = bor(band(f, bnot(bor(C_FLAG, V_FLAG))), cf)
                        if (band(v, top) ~= 0) ~= (cf ~= 0) then f = bor(f, V_FLAG) end
                elseif sub == 3 then -- RCR
                        for _ = 1, n do
                                local out = band(v, 1)
                                v = rshift(v, 1)
                                if cf ~= 0 then v = bor(v, top) end
                                cf = out
                        end
                        f = bor(band(f, bnot(bor(C_FLAG, V_FLAG))), cf)
                        if (band(v, top) ~= 0) ~= (band(v, rshift(top, 1)) ~= 0) then f = bor(f, V_FLAG) end
                elseif sub == 4 or sub == 6 then -- SHL
                        for _ = 1, n do
                                cf = band(v, top) ~= 0 and 1 or 0
                                v = band(lshift(v, 1), mask)
                        end
                        f = bor(band(f, NOT_ARITH), w == 8 and znp8[v] or znp16[v], cf)
                        if (band(v, top) ~= 0) ~= (cf ~= 0) then f = bor(f, V_FLAG) end
                elseif sub == 5 then -- SHR: OF is the top bit of the operand
                        local of = band(v, top) ~= 0 and V_FLAG or 0
                        for _ = 1, n do
                                cf = band(v, 1)
                                v = rshift(v, 1)
                        end
                        f = bor(band(f, NOT_ARITH), w == 8 and znp8[v] or znp16[v], cf, of)
                else -- SAR
                        local sign = band(v, top)
                        for _ = 1, n do
                                cf = band(v, 1)
                                v = bor(rshift(v, 1), sign)
                        end
                        f = bor(band(f, NOT_ARITH), w == 8 and znp8[v] or znp16[v], cf)
                end
                FL[0] = f
                return v
        end

        -- Port reads and writes
        local function in16(port)
                local lo = inb(port)
                return bor(lo, lshift(inb(band(port + 1, 0xffff)), 8))
        end
        local function out16(port, v)
                outb(port, band(v, 0xff))
                outb(band(port + 1, 0xffff), rshift(v, 8))
        end

        ---------------------------------------------------------------------
        -- Timer, stack and interrupts
        ---------------------------------------------------------------------

        local function clockhardware()
                local diff = X.cycdiff - CYC[0] - X.current_diff
                X.current_diff = X.current_diff + diff
                local frac = X.tsc_frac + ffi.cast(int64, diff) * XT_MULTI[0]
                TSC[0] = TSC[0] + frac / TWO32
                X.tsc_frac = frac % TWO32
                if tobit(TIMER_TARGET[0] - tonumber(TSC[0] % TWO32)) <= 0 then timer_process() end
        end

        local function irq_pending()
                return (band(FL[0], I_FLAG) ~= 0 and band(PIC.pend, bnot(PIC.mask)) ~= 0) or
                       (NMI[0] ~= 0 and NMI_ENABLE[0] ~= 0 and NMI_MASK[0] ~= 0)
        end

        local function push(v)
                local sp = band(R[4].w - 2, 0xffff)
                wmw(SSS.base, sp, v)
                R[4].w = sp
        end
        local function pop()
                local sp = R[4].w
                local v = rmw(SSS.base, sp)
                R[4].w = band(sp + 2, 0xffff)
                return v
        end

        -- Push the flags, CS and the return address, and go to the vector.
        -- An interrupt in emulation mode runs its handler in native mode
        -- (the flags pushed keep MD = 0, so IRET goes back to emulation).
        local function interrupt(vector, ret)
                push(psw())
                push(SCS.seg)
                push(ret)
                FL[0] = band(FL[0], band(NOT_IT, NOT_EM))
                PC[0] = rmw(0, vector * 4)
                loadcs(rmw(0, vector * 4 + 2))
                FETCHCLEAR()
        end

        -- The V20 has no exceptions: the divide error and BOUND raise their
        -- interrupt with the next instruction as the return address.
        local function trap(vector)
                interrupt(vector, PC[0])
                cyc(57)
        end

        local function jump(ip, c)
                PC[0] = band(ip, 0xffff)
                cyc(c - JUMP_FETCH)
                FETCHCLEAR()
        end

        local function delta(n)
                if band(FL[0], D_FLAG) ~= 0 then return -n end
                return n
        end

        ---------------------------------------------------------------------
        -- Opcodes. Each handler gets the opcode byte.
        ---------------------------------------------------------------------

        local ops = {}

        -- reg/mem clocks; words is the number of word memory transfers when
        -- the operand is in memory (the V30 does each in one bus cycle)
        local function rm_cyc(reg_c, mem_c, words)
                if cpu_mod == 3 then cyc(reg_c) else cycw(mem_c, words) end
        end

        -- 00-3F: the ALU rows
        for op = 0, 7 do
                local f8, f16 = alu8[op], alu16[op]
                local is_cmp = op == 7
                local base = op * 8
                ops[base + 0] = function() -- op Eb,Gb
                        fetchea()
                        local r = f8(geteab(), getr8(cpu_reg))
                        if r then seteab(r) end
                        rm_cyc(2, is_cmp and 10 or 16, 0)
                end
                ops[base + 1] = function() -- op Ew,Gw
                        fetchea()
                        local r = f16(geteaw(), R[cpu_reg].w)
                        if r then seteaw(r) end
                        if is_cmp then rm_cyc(2, 14, 1) else rm_cyc(2, 24, 2) end
                end
                ops[base + 2] = function() -- op Gb,Eb
                        fetchea()
                        local r = f8(getr8(cpu_reg), geteab())
                        if r then setr8(cpu_reg, r) end
                        rm_cyc(2, 10, 0)
                end
                ops[base + 3] = function() -- op Gw,Ew
                        fetchea()
                        local r = f16(R[cpu_reg].w, geteaw())
                        if r then R[cpu_reg].w = r end
                        rm_cyc(2, 14, 1)
                end
                ops[base + 4] = function() -- op AL,imm8
                        local r = f8(R[0].b.l, FETCH())
                        if r then R[0].b.l = r end
                        cyc(2)
                end
                ops[base + 5] = function() -- op AX,imm16
                        local r = f16(R[0].w, getword())
                        if r then R[0].w = r end
                        cyc(2)
                end
        end

        local function push_seg(seg)
                push(seg.seg)
                cycw(12, 1)
        end
        local function pop_seg(seg)
                loadseg(pop(), seg)
                cycw(12, 1)
                X.noint = 1
        end

        ops[0x06] = function() push_seg(SES) end
        ops[0x07] = function() pop_seg(SES) end
        ops[0x0e] = function() push_seg(SCS) end
        ops[0x16] = function() push_seg(SSS) end
        ops[0x17] = function() pop_seg(SSS) end
        ops[0x1e] = function() push_seg(SDS) end
        ops[0x1f] = function() pop_seg(SDS) end

        ops[0x27] = function() -- DAA
                local r, c, a = daa(R[0].b.l, band(FL[0], C_FLAG) ~= 0, band(FL[0], A_FLAG) ~= 0)
                R[0].b.l = r
                local f = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                if a then f = bor(f, A_FLAG) end
                if c then f = bor(f, C_FLAG) end
                FL[0] = f
                setznp8(r)
                cyc(2)
        end
        ops[0x2f] = function() -- DAS
                local r, c, a = das(R[0].b.l, band(FL[0], C_FLAG) ~= 0, band(FL[0], A_FLAG) ~= 0)
                R[0].b.l = r
                local f = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                if a then f = bor(f, A_FLAG) end
                if c then f = bor(f, C_FLAG) end
                FL[0] = f
                setznp8(r)
                cyc(2)
        end
        ops[0x37] = function() -- AAA
                if band(R[0].b.l, 0xf) > 9 or band(FL[0], A_FLAG) ~= 0 then
                        R[0].b.l = band(R[0].b.l + 6, 0xff)
                        R[0].b.h = band(R[0].b.h + 1, 0xff)
                        FL[0] = bor(FL[0], A_FLAG, C_FLAG)
                else
                        FL[0] = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                end
                R[0].b.l = band(R[0].b.l, 0xf)
                cyc(5)
        end
        ops[0x3f] = function() -- AAS
                if band(R[0].b.l, 0xf) > 9 or band(FL[0], A_FLAG) ~= 0 then
                        R[0].b.l = band(R[0].b.l - 6, 0xff)
                        R[0].b.h = band(R[0].b.h - 1, 0xff)
                        FL[0] = bor(FL[0], A_FLAG, C_FLAG)
                else
                        FL[0] = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                end
                R[0].b.l = band(R[0].b.l, 0xf)
                cyc(5)
        end

        for r = 0, 7 do
                ops[0x40 + r] = function() -- INC r16
                        R[r].w = inc16(R[r].w)
                        cyc(2)
                end
                ops[0x48 + r] = function() -- DEC r16
                        R[r].w = dec16(R[r].w)
                        cyc(2)
                end
                ops[0x50 + r] = function() -- PUSH r16 (PUSH SP pushes the new SP, as on the 8086)
                        local sp = band(R[4].w - 2, 0xffff)
                        R[4].w = sp
                        wmw(SSS.base, sp, R[r].w)
                        cycw(12, 1)
                end
                ops[0x58 + r] = function() -- POP r16
                        R[r].w = pop()
                        cycw(12, 1)
                end
        end

        ops[0x60] = function() -- PUSHA
                local sp = R[4].w
                push(R[0].w)
                push(R[1].w)
                push(R[2].w)
                push(R[3].w)
                push(sp)
                push(R[5].w)
                push(R[6].w)
                push(R[7].w)
                cycw(82, 8)
        end
        ops[0x61] = function() -- POPA (the SP it pops is dropped)
                R[7].w = pop()
                R[6].w = pop()
                R[5].w = pop()
                pop()
                R[3].w = pop()
                R[2].w = pop()
                R[1].w = pop()
                R[0].w = pop()
                cycw(60, 8)
        end
        ops[0x62] = function() -- BOUND Gw,Ma
                fetchea()
                local low, high
                if cpu_mod == 3 then -- the real chip hangs; take the register as both bounds
                        low = sx16(R[cpu_rm].w)
                        high = low
                else
                        low, high = sx16(geteaw()), sx16(geteaw2())
                end
                local v = sx16(R[cpu_reg].w)
                cycw(85, 2)
                if v < low or v > high then trap(5) end
        end
        ops[0x63] = function() -- undefined: reads its ModR/M and does nothing
                fetchea()
                cyc(61)
        end
        ops[0x68] = function() -- PUSH imm16
                push(getword())
                cycw(12, 1)
        end
        ops[0x6a] = function() -- PUSH imm8, sign-extended
                push(band(sx8(FETCH()), 0xffff))
                cycw(12, 1)
        end
        local function imul_imm(b)
                local a = sx16(geteaw())
                local p = a * b
                R[cpu_reg].w = band(p, 0xffff)
                local hi = arshift(tobit(p), 15)
                local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG)))
                if hi ~= 0 and hi ~= -1 then f = bor(f, C_FLAG, V_FLAG) end
                FL[0] = f
        end
        ops[0x69] = function() -- IMUL Gw,Ew,imm16
                fetchea()
                imul_imm(sx16(getword()))
                rm_cyc(40, 53, 1)
        end
        ops[0x6b] = function() -- IMUL Gw,Ew,imm8
                fetchea()
                imul_imm(sx8(FETCH()))
                rm_cyc(40, 53, 1)
        end

        -- String instructions. Each element function does one element; rep()
        -- runs it CX times (or while ZF or CF says so), stopping at an
        -- interrupt or at the end of the slice and starting again from the
        -- first prefix, as the V20 does.
        local function movs8()
                local v = rmb(dseg(), R[6].w)
                wmb(SES.base, R[7].w, v)
                local d = delta(1)
                R[6].w = band(R[6].w + d, 0xffff)
                R[7].w = band(R[7].w + d, 0xffff)
        end
        local function movs16()
                local v = rmw(dseg(), R[6].w)
                wmw(SES.base, R[7].w, v)
                local d = delta(2)
                R[6].w = band(R[6].w + d, 0xffff)
                R[7].w = band(R[7].w + d, 0xffff)
        end
        local function cmps8()
                local a = rmb(dseg(), R[6].w)
                local b = rmb(SES.base, R[7].w)
                sub8(a, b, a - b)
                local d = delta(1)
                R[6].w = band(R[6].w + d, 0xffff)
                R[7].w = band(R[7].w + d, 0xffff)
        end
        local function cmps16()
                local a = rmw(dseg(), R[6].w)
                local b = rmw(SES.base, R[7].w)
                sub16(a, b, a - b)
                local d = delta(2)
                R[6].w = band(R[6].w + d, 0xffff)
                R[7].w = band(R[7].w + d, 0xffff)
        end
        local function stos8()
                wmb(SES.base, R[7].w, R[0].b.l)
                R[7].w = band(R[7].w + delta(1), 0xffff)
        end
        local function stos16()
                wmw(SES.base, R[7].w, R[0].w)
                R[7].w = band(R[7].w + delta(2), 0xffff)
        end
        local function lods8()
                R[0].b.l = rmb(dseg(), R[6].w)
                R[6].w = band(R[6].w + delta(1), 0xffff)
        end
        local function lods16()
                R[0].w = rmw(dseg(), R[6].w)
                R[6].w = band(R[6].w + delta(2), 0xffff)
        end
        local function scas8()
                local b = rmb(SES.base, R[7].w)
                sub8(R[0].b.l, b, R[0].b.l - b)
                R[7].w = band(R[7].w + delta(1), 0xffff)
        end
        local function scas16()
                local b = rmw(SES.base, R[7].w)
                sub16(R[0].w, b, R[0].w - b)
                R[7].w = band(R[7].w + delta(2), 0xffff)
        end
        local function ins8()
                local v = inb(R[2].w)
                wmb(SES.base, R[7].w, v)
                R[7].w = band(R[7].w + delta(1), 0xffff)
        end
        local function ins16()
                local v = in16(R[2].w)
                wmw(SES.base, R[7].w, v)
                R[7].w = band(R[7].w + delta(2), 0xffff)
        end
        local function outs8()
                local v = rmb(dseg(), R[6].w)
                outb(R[2].w, v)
                R[6].w = band(R[6].w + delta(1), 0xffff)
        end
        local function outs16()
                local v = rmw(dseg(), R[6].w)
                out16(R[2].w, v)
                R[6].w = band(R[6].w + delta(2), 0xffff)
        end

        -- Whether the repeat ends after an element: only CMPS and SCAS end
        -- early, on ZF for REPE/REPNE and on CF for REPC/REPNC. On the other
        -- string instructions every prefix is a plain REP (the V20 suite
        -- shows REPC and REPNC run them CX times whatever the carry).
        local function rep_ends(cmp)
                if not cmp then return false end
                if rep_mode == 0x65 then
                        return band(FL[0], C_FLAG) == 0
                elseif rep_mode == 0x64 then
                        return band(FL[0], C_FLAG) ~= 0
                end
                return (band(FL[0], Z_FLAG) ~= 0) ~= (rep_mode == 0xf3)
        end

        -- elem: one element; cmp: CMPS or SCAS; base, per: clocks
        -- "base + per * n"; words: word memory transfers per element
        local function rep(elem, cmp, base, per, words)
                cycw(base, 0)
                while R[1].w ~= 0 do
                        X.memcycs = 0
                        elem()
                        R[1].w = band(R[1].w - 1, 0xffff)
                        cycw(per, words)
                        clockhardware()
                        FETCHADD(per - X.memcycs)
                        if rep_ends(cmp) then break end
                        if R[1].w ~= 0 and (CYC[0] <= 0 or irq_pending()) then
                                PC[0] = ins_start
                                FETCHCLEAR()
                                return
                        end
                end
        end

        -- A string instruction: once, or repeated by a REP prefix
        local function string_op(elem, cmp, once, base, per, words)
                return function()
                        if rep_mode ~= 0 then
                                rep(elem, cmp, base, per, words)
                        else
                                elem()
                                cycw(once, words)
                        end
                end
        end
        ops[0x6c] = string_op(ins8, false, 12, 9, 8, 0)
        ops[0x6d] = string_op(ins16, false, 20, 8, 16, 2)
        ops[0x6e] = string_op(outs8, false, 12, 9, 8, 0)
        ops[0x6f] = string_op(outs16, false, 20, 8, 16, 2)
        ops[0xa4] = string_op(movs8, false, 12, 9, 8, 0)
        ops[0xa5] = string_op(movs16, false, 20, 8, 16, 2)
        ops[0xa6] = string_op(cmps8, true, 12, 11, 14, 0)
        ops[0xa7] = string_op(cmps16, true, 20, 11, 22, 2)
        ops[0xaa] = string_op(stos8, false, 8, 9, 4, 0)
        ops[0xab] = string_op(stos16, false, 12, 8, 8, 1)
        ops[0xac] = string_op(lods8, false, 8, 11, 9, 0)
        ops[0xad] = string_op(lods16, false, 12, 11, 13, 1)
        ops[0xae] = string_op(scas8, true, 9, 13, 10, 0)
        ops[0xaf] = string_op(scas16, true, 13, 13, 14, 1)

        -- 70-7F: conditional jumps
        local conditions = {
                [0] = function(f) return band(f, V_FLAG) ~= 0 end,
                function(f) return band(f, V_FLAG) == 0 end,
                function(f) return band(f, C_FLAG) ~= 0 end,
                function(f) return band(f, C_FLAG) == 0 end,
                function(f) return band(f, Z_FLAG) ~= 0 end,
                function(f) return band(f, Z_FLAG) == 0 end,
                function(f) return band(f, bor(C_FLAG, Z_FLAG)) ~= 0 end,
                function(f) return band(f, bor(C_FLAG, Z_FLAG)) == 0 end,
                function(f) return band(f, N_FLAG) ~= 0 end,
                function(f) return band(f, N_FLAG) == 0 end,
                function(f) return band(f, P_FLAG) ~= 0 end,
                function(f) return band(f, P_FLAG) == 0 end,
                function(f) return (band(f, N_FLAG) ~= 0) ~= (band(f, V_FLAG) ~= 0) end,
                function(f) return (band(f, N_FLAG) ~= 0) == (band(f, V_FLAG) ~= 0) end,
                function(f) return band(f, Z_FLAG) ~= 0 or ((band(f, N_FLAG) ~= 0) ~= (band(f, V_FLAG) ~= 0)) end,
                function(f) return not (band(f, Z_FLAG) ~= 0 or ((band(f, N_FLAG) ~= 0) ~= (band(f, V_FLAG) ~= 0))) end,
        }
        for cc = 0, 15 do
                local cond = conditions[cc]
                ops[0x70 + cc] = function()
                        local offset = sx8(FETCH())
                        if cond(FL[0]) then jump(PC[0] + offset, 11) else cyc(2) end
                end
        end

        -- 80-83: ALU with an immediate
        local function group80()
                fetchea()
                local t = geteab()
                local op = cpu_reg
                local r = alu8[op](t, FETCH())
                if r then seteab(r) end
                if op == 7 then rm_cyc(4, 13, 0) else rm_cyc(4, 20, 0) end
        end
        ops[0x80] = group80
        ops[0x82] = group80
        local function group81(imm)
                fetchea()
                local t = geteaw()
                local op = cpu_reg
                local r = alu16[op](t, imm())
                if r then seteaw(r) end
                if op == 7 then rm_cyc(4, 17, 1) else rm_cyc(4, 28, 2) end
        end
        local function imm16() return getword() end
        local function imm8s() return band(sx8(FETCH()), 0xffff) end
        ops[0x81] = function() group81(imm16) end
        ops[0x83] = function() group81(imm8s) end

        ops[0x84] = function() -- TEST Eb,Gb
                fetchea()
                logic8(band(geteab(), getr8(cpu_reg)))
                rm_cyc(2, 9, 0)
        end
        ops[0x85] = function() -- TEST Ew,Gw
                fetchea()
                logic16(band(geteaw(), R[cpu_reg].w))
                rm_cyc(2, 13, 1)
        end
        ops[0x86] = function() -- XCHG Eb,Gb
                fetchea()
                local t = geteab()
                seteab(getr8(cpu_reg))
                setr8(cpu_reg, t)
                rm_cyc(2, 16, 0)
        end
        ops[0x87] = function() -- XCHG Ew,Gw
                fetchea()
                local t = geteaw()
                seteaw(R[cpu_reg].w)
                R[cpu_reg].w = t
                rm_cyc(2, 24, 2)
        end
        ops[0x88] = function() -- MOV Eb,Gb
                fetchea()
                seteab(getr8(cpu_reg))
                rm_cyc(2, 8, 0)
        end
        ops[0x89] = function() -- MOV Ew,Gw
                fetchea()
                seteaw(R[cpu_reg].w)
                rm_cyc(2, 12, 1)
        end
        ops[0x8a] = function() -- MOV Gb,Eb
                fetchea()
                setr8(cpu_reg, geteab())
                rm_cyc(2, 10, 0)
        end
        ops[0x8b] = function() -- MOV Gw,Ew
                fetchea()
                R[cpu_reg].w = geteaw()
                rm_cyc(2, 14, 1)
        end
        local sregs = { [0] = SES, SCS, SSS, SDS }
        ops[0x8c] = function() -- MOV Ew,sreg (reg 4-7 are 0-3 again)
                fetchea()
                seteaw(sregs[band(cpu_reg, 3)].seg)
                rm_cyc(2, 12, 1)
        end
        ops[0x8d] = function() -- LEA (with a register operand: the last address computed)
                fetchea()
                R[cpu_reg].w = ea_off
                cyc(2)
        end
        ops[0x8e] = function() -- MOV sreg,Ew
                fetchea()
                local v = geteaw()
                local r = band(cpu_reg, 3)
                if r == 1 then
                        -- CS is loaded, but the queue is not flushed: what was
                        -- prefetched still runs, as on the real chip.
                        loadcs(v)
                else
                        loadseg(v, sregs[r])
                end
                rm_cyc(2, 13, 1)
                X.noint = 1
        end
        ops[0x8f] = function() -- POP Ew (the reg field is not looked at here)
                fetchea()
                local v = pop()
                seteaw(v)
                rm_cyc(12, 20, 2)
        end

        ops[0x90] = function() cyc(2) end -- NOP
        for r = 1, 7 do
                ops[0x90 + r] = function() -- XCHG AX,r16
                        local t = R[0].w
                        R[0].w = R[r].w
                        R[r].w = t
                        cyc(2)
                end
        end
        ops[0x98] = function() -- CBW
                R[0].b.h = band(R[0].b.l, 0x80) ~= 0 and 0xff or 0
                cyc(2)
        end
        ops[0x99] = function() -- CWD
                R[2].w = band(R[0].w, 0x8000) ~= 0 and 0xffff or 0
                cyc(3)
        end
        ops[0x9a] = function() -- CALL far
                local off = getword()
                local seg = getword()
                push(SCS.seg)
                push(PC[0])
                loadcs(seg)
                jump(off, is16 ~= 0 and 26 or 34)
        end
        ops[0x9b] = function() cyc(2) end -- WAIT (POLL is always active)
        ops[0x9c] = function() -- PUSHF
                push(psw())
                cycw(12, 1)
        end
        ops[0x9d] = function() -- POPF
                set_psw(pop())
                cycw(12, 1)
        end
        ops[0x9e] = function() -- SAHF
                FL[0] = bor(band(FL[0], bor(0xff00, MDW_BIT)), band(R[0].b.h, 0xd5), 2)
                cyc(2)
        end
        ops[0x9f] = function() -- LAHF
                R[0].b.h = bor(band(FL[0], 0xd5), 2)
                cyc(2)
        end

        ops[0xa0] = function() -- MOV AL,[addr]
                R[0].b.l = rmb(dseg(), getword())
                cyc(8)
        end
        ops[0xa1] = function() -- MOV AX,[addr]
                R[0].w = rmw(dseg(), getword())
                cycw(12, 1)
        end
        ops[0xa2] = function() -- MOV [addr],AL
                wmb(dseg(), getword(), R[0].b.l)
                cyc(8)
        end
        ops[0xa3] = function() -- MOV [addr],AX
                wmw(dseg(), getword(), R[0].w)
                cycw(12, 1)
        end
        ops[0xa8] = function() -- TEST AL,imm8
                logic8(band(R[0].b.l, FETCH()))
                cyc(2)
        end
        ops[0xa9] = function() -- TEST AX,imm16
                logic16(band(R[0].w, getword()))
                cyc(2)
        end

        for r = 0, 7 do
                ops[0xb0 + r] = function() -- MOV r8,imm8
                        setr8(r, FETCH())
                        cyc(2)
                end
                ops[0xb8 + r] = function() -- MOV r16,imm16
                        R[r].w = getword()
                        cyc(2)
                end
        end

        -- C0/C1, D0-D3: shifts and rotates. The count is not masked; a count
        -- of 0 leaves the operand (and memory) alone.
        local function shift_rm8(n, reg_c, mem_c)
                local t = geteab()
                if n ~= 0 then seteab(shift(cpu_reg, t, n, 8)) end
                rm_cyc(reg_c + n, mem_c + n, 0)
        end
        local function shift_rm16(n, reg_c, mem_c)
                local t = geteaw()
                if n ~= 0 then seteaw(shift(cpu_reg, t, n, 16)) end
                rm_cyc(reg_c + n, mem_c + n, 2)
        end
        ops[0xc0] = function()
                fetchea()
                shift_rm8(FETCH(), 7, 21)
        end
        ops[0xc1] = function()
                fetchea()
                shift_rm16(FETCH(), 7, 29)
        end
        ops[0xd0] = function()
                fetchea()
                shift_rm8(1, 3, 19)
        end
        ops[0xd1] = function()
                fetchea()
                shift_rm16(1, 3, 27)
        end
        ops[0xd2] = function()
                fetchea()
                shift_rm8(R[1].b.l, 7, 21)
        end
        ops[0xd3] = function()
                fetchea()
                shift_rm16(R[1].b.l, 7, 29)
        end

        ops[0xc2] = function() -- RET imm16
                local n = getword()
                local ip = pop()
                R[4].w = band(R[4].w + n, 0xffff)
                jump(ip, is16 ~= 0 and 15 or 19)
        end
        ops[0xc3] = function() -- RET
                jump(pop(), is16 ~= 0 and 15 or 19)
        end
        -- LES, LDS (with a register operand: from the last address computed)
        local function load_far(seg)
                fetchea()
                local off = rmw(ea_seg, ea_off)
                local s = geteaw2()
                R[cpu_reg].w = off
                loadseg(s, seg)
                cycw(24, 2)
        end
        ops[0xc4] = function() load_far(SES) end -- LES
        ops[0xc5] = function() load_far(SDS) end -- LDS
        ops[0xc6] = function() -- MOV Eb,imm8 (the reg field is ignored)
                fetchea()
                seteab(FETCH())
                rm_cyc(2, 12, 0)
        end
        ops[0xc7] = function() -- MOV Ew,imm16
                fetchea()
                seteaw(getword())
                rm_cyc(4, 16, 1)
        end
        ops[0xc8] = function() -- ENTER imm16,imm8 (the level is not masked)
                local size = getword()
                local level = FETCH()
                push(R[5].w)
                local frame = R[4].w
                if level > 0 then
                        for _ = 1, level - 1 do
                                R[5].w = band(R[5].w - 2, 0xffff)
                                push(rmw(SSS.base, R[5].w))
                        end
                        push(frame)
                end
                R[5].w = frame
                R[4].w = band(R[4].w - size, 0xffff)
                if level == 0 then cycw(12, 1) else cycw(8 + 16 * level, 2 * level) end
        end
        ops[0xc9] = function() -- LEAVE
                R[4].w = R[5].w
                R[5].w = pop()
                cycw(12, 1)
        end
        ops[0xca] = function() -- RETF imm16
                local n = getword()
                local ip = pop()
                loadcs(pop())
                R[4].w = band(R[4].w + n, 0xffff)
                jump(ip, is16 ~= 0 and 20 or 28)
        end
        ops[0xcb] = function() -- RETF
                local ip = pop()
                loadcs(pop())
                jump(ip, is16 ~= 0 and 20 or 28)
        end
        ops[0xcc] = function() -- INT 3
                interrupt(3, PC[0])
                cycw(61 - JUMP_FETCH, 5)
        end
        ops[0xcd] = function() -- INT imm8
                local vector = FETCH()
                interrupt(vector, PC[0])
                cycw(60 - JUMP_FETCH, 5)
        end
        ops[0xce] = function() -- INTO
                if band(FL[0], V_FLAG) ~= 0 then
                        interrupt(4, PC[0])
                        cycw(62 - JUMP_FETCH, 5)
                else
                        cyc(2)
                end
        end
        ops[0xcf] = function() -- IRET
                local ip = pop()
                loadcs(pop())
                set_psw(pop())
                jump(ip, is16 ~= 0 and 21 or 33)
                NMI_ENABLE[0] = 1
        end

        ops[0xd4] = function() -- AAM (by 0: AH = FFh, no interrupt)
                local base = FETCH()
                local al = R[0].b.l
                if base == 0 then
                        R[0].b.h = 0xff
                else
                        R[0].b.h = floor(al / base)
                        R[0].b.l = al % base
                end
                logic8(R[0].b.l)
                cyc(13)
        end
        ops[0xd5] = function() -- AAD (the immediate is ignored: always base 10)
                FETCH()
                R[0].b.l = band(R[0].b.h * 10 + R[0].b.l, 0xff)
                R[0].b.h = 0
                logic8(R[0].b.l)
                cyc(6)
        end
        local function xlat()
                R[0].b.l = rmb(dseg(), band(R[3].w + R[0].b.l, 0xffff))
        end
        ops[0xd6] = function() -- XLAT, the slow way (no SALC on the V20)
                xlat()
                cyc(23)
        end
        ops[0xd7] = function() -- XLAT
                xlat()
                cyc(8)
        end
        for op = 0xd8, 0xdf do -- ESC: to the 8087 (run by the C x87 code)
                ops[op] = function()
                        fetchea()
                        if hasfpu ~= 0 then
                                RMDAT[0] = rmdat
                                RMR[0] = cpu_rm
                                RMR[1] = cpu_mod
                                RMR[2] = cpu_reg
                                EASEG[0] = ea_seg
                                EA[0] = ea_off
                                fpu_op(op)
                        elseif cpu_mod ~= 3 then
                                rmb(ea_seg, ea_off) -- the operand is read for the coprocessor
                        end
                        rm_cyc(2, 13, 0)
                end
        end
        local function fpo2() -- 66, 67: FPO2, for NEC's own coprocessor (none here)
                fetchea()
                if cpu_mod ~= 3 then rmb(ea_seg, ea_off) end
                rm_cyc(2, 13, 0)
        end
        ops[0x66] = fpo2
        ops[0x67] = fpo2

        local function loop_op(cond, taken, not_taken)
                return function()
                        local offset = sx8(FETCH())
                        if cond() then jump(PC[0] + offset, taken) else cyc(not_taken) end
                end
        end
        ops[0xe0] = loop_op(function() -- LOOPNE
                R[1].w = band(R[1].w - 1, 0xffff)
                return R[1].w ~= 0 and band(FL[0], Z_FLAG) == 0
        end, 14, 3)
        ops[0xe1] = loop_op(function() -- LOOPE
                R[1].w = band(R[1].w - 1, 0xffff)
                return R[1].w ~= 0 and band(FL[0], Z_FLAG) ~= 0
        end, 14, 3)
        ops[0xe2] = loop_op(function() -- LOOP
                R[1].w = band(R[1].w - 1, 0xffff)
                return R[1].w ~= 0
        end, 13, 3)
        ops[0xe3] = loop_op(function() return R[1].w == 0 end, 13, 3) -- JCXZ

        ops[0xe4] = function() -- IN AL,imm8
                R[0].b.l = inb(FETCH())
                cyc(8)
        end
        ops[0xe5] = function() -- IN AX,imm8
                R[0].w = in16(FETCH())
                cycw(12, 1)
        end
        ops[0xe6] = function() -- OUT imm8,AL
                outb(FETCH(), R[0].b.l)
                cyc(8)
        end
        ops[0xe7] = function() -- OUT imm8,AX
                out16(FETCH(), R[0].w)
                cycw(12, 1)
        end
        ops[0xe8] = function() -- CALL rel16
                local rel = getword()
                push(PC[0])
                jump(PC[0] + rel, is16 ~= 0 and 16 or 20)
        end
        ops[0xe9] = function() -- JMP rel16
                local rel = getword()
                jump(PC[0] + rel, 11)
        end
        ops[0xea] = function() -- JMP far
                local off = getword()
                local seg = getword()
                loadcs(seg)
                jump(off, 14)
        end
        ops[0xeb] = function() -- JMP rel8
                local offset = sx8(FETCH())
                jump(PC[0] + offset, 10)
        end
        ops[0xec] = function() -- IN AL,DX
                R[0].b.l = inb(R[2].w)
                cyc(8)
        end
        ops[0xed] = function() -- IN AX,DX
                R[0].w = in16(R[2].w)
                cycw(12, 1)
        end
        ops[0xee] = function() -- OUT DX,AL
                outb(R[2].w, R[0].b.l)
                cyc(8)
        end
        ops[0xef] = function() -- OUT DX,AX
                out16(R[2].w, R[0].w)
                cycw(12, 1)
        end

        ops[0xf4] = function() -- HLT
                X.inhlt = 1
                cyc(2)
        end
        ops[0xf5] = function() -- CMC
                FL[0] = bxor(FL[0], C_FLAG)
                cyc(2)
        end

        -- F6/F7: TEST, NOT, NEG, MUL, IMUL, DIV, IDIV
        --
        -- MUL leaves SF, ZF, AF and PF as they were (the V20 suite shows it
        -- on every test); CPU detection programs ("xor al,al; mov al,40h;
        -- mul al; jz nec") tell the NEC chips from Intel's by ZF.
        local function divide_error()
                interrupt(0, PC[0])
        end
        local function mul_flags(high_set)
                local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG)))
                if high_set then f = bor(f, C_FLAG, V_FLAG) end
                FL[0] = f
        end
        ops[0xf6] = function()
                fetchea()
                local t = geteab()
                local sub = cpu_reg
                if sub == 0 or sub == 1 then -- TEST Eb,imm8
                        logic8(band(t, FETCH()))
                        rm_cyc(3, 12, 0)
                elseif sub == 2 then -- NOT
                        seteab(band(bnot(t), 0xff))
                        rm_cyc(2, 18, 0)
                elseif sub == 3 then -- NEG
                        seteab(sub8(0, t, -t))
                        rm_cyc(2, 18, 0)
                elseif sub == 4 then -- MUL
                        local p = R[0].b.l * t
                        R[0].w = p
                        mul_flags(R[0].b.h ~= 0)
                        rm_cyc(22, 31, 0)
                elseif sub == 5 then -- IMUL
                        local p = sx8(R[0].b.l) * sx8(t)
                        R[0].w = band(p, 0xffff)
                        mul_flags(p < -128 or p > 127)
                        rm_cyc(34, 43, 0)
                elseif sub == 6 then -- DIV
                        local ax = R[0].w
                        rm_cyc(69, 78, 0)
                        if t == 0 or floor(ax / t) > 0xff then return divide_error() end
                        R[0].b.h = ax % t
                        R[0].b.l = floor(ax / t)
                else -- IDIV
                        local a, d = sx16(R[0].w), sx8(t)
                        rm_cyc(80, 88, 0)
                        if d == 0 then return divide_error() end
                        local q = cdiv(a, d)
                        if q > 127 or q < -128 then return divide_error() end
                        R[0].b.h = band(a - q * d, 0xff)
                        R[0].b.l = band(q, 0xff)
                end
        end
        ops[0xf7] = function()
                fetchea()
                local t = geteaw()
                local sub = cpu_reg
                if sub == 0 or sub == 1 then -- TEST Ew,imm16
                        logic16(band(t, getword()))
                        rm_cyc(5, 16, 1)
                elseif sub == 2 then -- NOT
                        seteaw(band(bnot(t), 0xffff))
                        rm_cyc(2, 26, 2)
                elseif sub == 3 then -- NEG
                        seteaw(sub16(0, t, -t))
                        rm_cyc(2, 26, 2)
                elseif sub == 4 then -- MUL
                        local p = R[0].w * t
                        R[0].w = p % 65536
                        R[2].w = floor(p / 65536)
                        mul_flags(R[2].w ~= 0)
                        rm_cyc(29, 42, 1)
                elseif sub == 5 then -- IMUL
                        local p = sx16(R[0].w) * sx16(t)
                        R[0].w = band(p, 0xffff)
                        R[2].w = band(arshift(p, 16), 0xffff)
                        mul_flags(p < -32768 or p > 32767)
                        rm_cyc(41, 54, 1)
                elseif sub == 6 then -- DIV
                        local n = R[2].w * 65536 + R[0].w
                        rm_cyc(68, 81, 1)
                        if t == 0 or floor(n / t) > 0xffff then return divide_error() end
                        R[2].w = n % t
                        R[0].w = floor(n / t)
                else -- IDIV
                        local n = tobit(R[2].w * 65536 + R[0].w)
                        local d = sx16(t)
                        rm_cyc(80, 91, 1)
                        if d == 0 then return divide_error() end
                        local q = cdiv(n, d)
                        if q > 32767 or q < -32768 then return divide_error() end
                        R[2].w = band(n - q * d, 0xffff)
                        R[0].w = band(q, 0xffff)
                end
        end

        ops[0xf8] = function() FL[0] = band(FL[0], bnot(C_FLAG)) cyc(2) end -- CLC
        ops[0xf9] = function() FL[0] = bor(FL[0], C_FLAG) cyc(2) end -- STC
        ops[0xfa] = function() FL[0] = band(FL[0], bnot(I_FLAG)) cyc(2) end -- CLI
        ops[0xfb] = function() -- STI: interrupts wait for one more instruction
                if band(FL[0], I_FLAG) == 0 then X.noint = 1 end
                FL[0] = bor(FL[0], I_FLAG)
                cyc(2)
        end
        ops[0xfc] = function() FL[0] = band(FL[0], bnot(D_FLAG)) cyc(2) end -- CLD
        ops[0xfd] = function() FL[0] = bor(FL[0], D_FLAG) cyc(2) end -- STD

        -- FF: INC, DEC, CALL, CALL far, JMP, JMP far, PUSH (and /7, PUSH
        -- again). get() reads the operand: a word for FF; FE /2-/7 run the
        -- same with a byte operand (the real chip does so, how exactly is not
        -- known).
        local function group_ff(sub, get)
                if sub == 2 then -- CALL Ew
                        local target = get()
                        push(PC[0])
                        if cpu_mod == 3 then jump(target, 19) else cycw(0, 1) jump(target, 31) end
                elseif sub == 3 then -- CALL far Ep (with a register: the last address computed)
                        local off = rmw(ea_seg, ea_off)
                        local seg = geteaw2()
                        push(SCS.seg)
                        push(PC[0])
                        loadcs(seg)
                        cycw(0, 4)
                        jump(off, 55)
                elseif sub == 4 then -- JMP Ew
                        local target = get()
                        if cpu_mod == 3 then jump(target, 9) else cycw(0, 1) jump(target, 21) end
                elseif sub == 5 then -- JMP far Ep
                        local off = rmw(ea_seg, ea_off)
                        local seg = geteaw2()
                        loadcs(seg)
                        cycw(0, 2)
                        jump(off, 34)
                else -- PUSH Ew (PUSH SP pushes the new SP, as on the 8086)
                        local sp = band(R[4].w - 2, 0xffff)
                        R[4].w = sp
                        wmw(SSS.base, sp, get())
                        rm_cyc(14, 28, 2)
                end
        end
        ops[0xfe] = function() -- INC/DEC Eb
                fetchea()
                if cpu_reg >= 2 then return group_ff(cpu_reg, geteab) end
                local t = geteab()
                if cpu_reg == 0 then seteab(inc8(t)) else seteab(dec8(t)) end
                rm_cyc(2, 18, 0)
        end
        ops[0xff] = function()
                fetchea()
                local sub = cpu_reg
                if sub == 0 then -- INC Ew
                        seteaw(inc16(geteaw()))
                        rm_cyc(2, 26, 2)
                elseif sub == 1 then -- DEC Ew
                        seteaw(dec16(geteaw()))
                        rm_cyc(2, 26, 2)
                else
                        group_ff(sub, geteaw)
                end
        end

        ---------------------------------------------------------------------
        -- 0F: NEC's own instructions
        ---------------------------------------------------------------------

        local ext = {}

        -- TEST1, CLR1, SET1, NOT1: the bit is CL or an immediate, modulo
        -- the operand's width. TEST1 sets the flags as TEST (AND) of the
        -- operand and the bit's mask would: ZF set when the bit is clear; the
        -- others change no flag.
        local function bitop(kind, word, imm)
                return function()
                        fetchea()
                        local v = word and geteaw() or geteab()
                        local n = imm and FETCH() or R[1].b.l
                        local m = lshift(1, band(n, word and 15 or 7))
                        if kind == 0 then
                                if word then logic16(band(v, m)) else logic8(band(v, m)) end
                                rm_cyc(imm and 5 or 4, word and 17 or 13, word and 1 or 0)
                                return
                        end
                        if kind == 1 then
                                v = band(v, bnot(m))
                        elseif kind == 2 then
                                v = bor(v, m)
                        else
                                v = bxor(v, m)
                        end
                        if word then seteaw(v) else seteab(v) end
                        rm_cyc(5, word and 28 or 20, word and 2 or 0)
                end
        end
        for kind = 0, 3 do
                ext[0x10 + kind * 2] = bitop(kind, false, false)
                ext[0x11 + kind * 2] = bitop(kind, true, false)
                ext[0x18 + kind * 2] = bitop(kind, false, true)
                ext[0x19 + kind * 2] = bitop(kind, true, true)
        end

        -- ADD4S, SUB4S, CMP4S: the packed BCD string at ES:DI and the one at
        -- DS:SI (a prefix can name another segment), of CL digits; each byte
        -- is added or subtracted as by ADC/SBB and DAA/DAS. SI, DI and CL do
        -- not change. ZF: the whole result is zero; CF: the last carry.
        local function bcd_string(kind)
                return function()
                        local count = rshift(R[1].b.l + 1, 1)
                        if count == 0 then count = 0x80 end -- CL = FFh wraps
                        local si, di = R[6].w, R[7].w
                        local src = dseg()
                        local cf, zero = false, true
                        for i = 0, count - 1 do
                                local b = rmb(src, band(si + i, 0xffff))
                                local a = rmb(SES.base, band(di + i, 0xffff))
                                local r, c, af
                                if kind == 0 then
                                        local s = a + b + (cf and 1 or 0)
                                        af = band(a, 0xf) + band(b, 0xf) + (cf and 1 or 0) > 0xf
                                        r, c = daa(band(s, 0xff), s > 0xff, af)
                                else
                                        local s = a - b - (cf and 1 or 0)
                                        af = band(a, 0xf) - band(b, 0xf) - (cf and 1 or 0) < 0
                                        r, c = das(band(s, 0xff), s < 0, af)
                                end
                                cf = c
                                if r ~= 0 then zero = false end
                                if kind ~= 2 then wmb(SES.base, band(di + i, 0xffff), r) end
                        end
                        local f = band(FL[0], bnot(bor(C_FLAG, Z_FLAG)))
                        if cf then f = bor(f, C_FLAG) end
                        if zero then f = bor(f, Z_FLAG) end
                        FL[0] = f
                        cyc(10 + 22 * count)
                end
        end
        ext[0x20] = bcd_string(0)
        ext[0x22] = bcd_string(1)
        ext[0x26] = bcd_string(2)

        -- ROL4, ROR4: a BCD digit rotated through the low digit of AL. The
        -- high digit of AL (NEC: undefined) is, as the V20 suite shows, the
        -- old low digit of AL after ROL4, and AL is the old operand after
        -- ROR4.
        ext[0x28] = function() -- ROL4
                fetchea()
                local v = geteab()
                local al = R[0].b.l
                seteab(bor(band(lshift(v, 4), 0xf0), band(al, 0xf)))
                R[0].b.l = bor(band(lshift(al, 4), 0xf0), rshift(v, 4))
                rm_cyc(14, 26, 0)
        end
        ext[0x2a] = function() -- ROR4
                fetchea()
                local v = geteab()
                local al = R[0].b.l
                seteab(bor(lshift(band(al, 0xf), 4), rshift(v, 4)))
                R[0].b.l = v
                rm_cyc(18, 30, 0)
        end

        -- INS, EXT: a bit field of 1 to 16 bits. The r/m register holds the
        -- bit offset (0-15) from the word at ES:DI (INS) or DS:SI (EXT); the
        -- reg register or the immediate holds the length less 1. INS stores
        -- the low bits of AX there, EXT loads them into AX; both then move
        -- the offset past the field, and DI or SI to the next word when it
        -- crosses one.
        local function field_args(imm)
                fetchea()
                local off = band(getr8(cpu_rm), 15)
                local len = band(imm and FETCH() or getr8(cpu_reg), 15) + 1
                return off, len
        end
        local function field_next(off, len, idx)
                local e = off + len
                if e >= 16 then
                        R[idx].w = band(R[idx].w + 2, 0xffff)
                        e = e - 16
                end
                setr8(cpu_rm, e)
        end
        local function bitfield_ins(imm)
                return function()
                        local off, len = field_args(imm)
                        local di = R[7].w
                        -- The offset register is updated first: with AL or
                        -- AH as the offset, the field gets the new value.
                        field_next(off, len, 7)
                        local bits = band(R[0].w, lshift(1, len) - 1)
                        for i = 0, rshift(off + len - 1, 3) do
                                local lo = i * 8
                                if lo + 8 > off and lo < off + len then
                                        local a = band(di + i, 0xffff)
                                        local v = rmb(SES.base, a)
                                        local fmask = band(rshift(lshift(lshift(1, len) - 1, off), lo), 0xff)
                                        local fbits = band(rshift(lshift(bits, off), lo), 0xff)
                                        wmb(SES.base, a, bor(band(v, bnot(fmask)), fbits))
                                end
                        end
                        cyc(89)
                end
        end
        local function bitfield_ext(imm)
                return function()
                        local off, len = field_args(imm)
                        local si, src = R[6].w, dseg()
                        local v = 0
                        for i = 0, rshift(off + len - 1, 3) do
                                v = bor(v, lshift(rmb(src, band(si + i, 0xffff)), i * 8))
                        end
                        R[0].w = band(rshift(v, off), lshift(1, len) - 1)
                        field_next(off, len, 6)
                        cyc(50)
                end
        end
        ext[0x31] = bitfield_ins(false)
        ext[0x39] = bitfield_ins(true)
        ext[0x33] = bitfield_ext(false)
        ext[0x3b] = bitfield_ext(true)

        -- BRKEM imm8: the flags, CS and IP pushed, MD cleared (and made
        -- writable), and the 8080 code at the vector runs.
        ext[0xff] = function()
                local vector = FETCH()
                push(psw())
                push(SCS.seg)
                push(PC[0])
                FL[0] = bor(FL[0], EM_BIT, MDW_BIT)
                PC[0] = rmw(0, vector * 4)
                loadcs(rmw(0, vector * 4 + 2))
                FETCHCLEAR()
                cycw(50 - JUMP_FETCH, 5)
        end

        -- The rest of 0F xx: no microcode; taken as doing nothing.
        local function ext_none() cyc(2) end
        for op = 0, 255 do
                if not ext[op] then ext[op] = ext_none end
        end
        ops[0x0f] = function()
                local op = FETCH()
                return ext[op]()
        end

        -- Prefixes: each one fetches the next byte and runs it, as part of
        -- the same instruction.
        local function next_op()
                local opcode = FETCH()
                return ops[opcode](opcode)
        end
        local function seg_prefix(seg)
                return function()
                        seg_ovr = seg.base
                        cyc(2)
                        return next_op()
                end
        end
        ops[0x26] = seg_prefix(SES)
        ops[0x2e] = seg_prefix(SCS)
        ops[0x36] = seg_prefix(SSS)
        ops[0x3e] = seg_prefix(SDS)
        local function lock()
                cyc(2)
                return next_op()
        end
        ops[0xf0] = lock
        ops[0xf1] = lock
        local function rep_prefix(p)
                return function()
                        rep_mode = p
                        cyc(2)
                        return next_op()
                end
        end
        ops[0xf2] = rep_prefix(0xf2) -- REPNE
        ops[0xf3] = rep_prefix(0xf3) -- REP/REPE
        ops[0x64] = rep_prefix(0x64) -- REPNC
        ops[0x65] = rep_prefix(0x65) -- REPC

        for op = 0, 255 do
                assert(ops[op], string.format("nec: no handler for opcode %02X", op))
        end

        ---------------------------------------------------------------------
        -- 8080 emulation mode
        ---------------------------------------------------------------------

        local e80 = {}

        -- 8080 registers B C D E H L M A: CH CL DH DL BH BL (memory at DS:BX) AL
        local function r80(r)
                if r == 0 then return R[1].b.h
                elseif r == 1 then return R[1].b.l
                elseif r == 2 then return R[2].b.h
                elseif r == 3 then return R[2].b.l
                elseif r == 4 then return R[3].b.h
                elseif r == 5 then return R[3].b.l
                elseif r == 6 then return rmb(SDS.base, R[3].w)
                end
                return R[0].b.l
        end
        local function w80(r, v)
                v = band(v, 0xff)
                if r == 0 then R[1].b.h = v
                elseif r == 1 then R[1].b.l = v
                elseif r == 2 then R[2].b.h = v
                elseif r == 3 then R[2].b.l = v
                elseif r == 4 then R[3].b.h = v
                elseif r == 5 then R[3].b.l = v
                elseif r == 6 then wmb(SDS.base, R[3].w, v)
                else R[0].b.l = v
                end
        end
        -- Register pairs BC DE HL SP: CX DX BX BP
        local rp80 = { [0] = 1, 2, 3, 5 }
        -- The 8080 stack: SP is BP, in the DS segment
        local function push80(v)
                local sp = band(R[5].w - 2, 0xffff)
                wmw(SDS.base, sp, v)
                R[5].w = sp
        end
        local function pop80()
                local sp = R[5].w
                local v = rmw(SDS.base, sp)
                R[5].w = band(sp + 2, 0xffff)
                return v
        end
        local function imm80()
                return getword()
        end

        e80[0x00] = function() cyc(4) end -- NOP
        for _, op in ipairs({ 0x08, 0x10, 0x18, 0x20, 0x28, 0x30, 0x38 }) do
                e80[op] = e80[0x00] -- undefined: NOP, as on the 8080
        end
        for p = 0, 3 do
                local r = rp80[p]
                e80[0x01 + p * 16] = function() -- LXI rp,nn
                        R[r].w = imm80()
                        cyc(10)
                end
                e80[0x03 + p * 16] = function() -- INX rp
                        R[r].w = band(R[r].w + 1, 0xffff)
                        cyc(5)
                end
                e80[0x0b + p * 16] = function() -- DCX rp
                        R[r].w = band(R[r].w - 1, 0xffff)
                        cyc(5)
                end
                e80[0x09 + p * 16] = function() -- DAD rp: only CY changes
                        local s = R[3].w + R[r].w
                        R[3].w = band(s, 0xffff)
                        FL[0] = bor(band(FL[0], bnot(C_FLAG)), s > 0xffff and C_FLAG or 0)
                        cyc(10)
                end
        end
        e80[0x02] = function() wmb(SDS.base, R[1].w, R[0].b.l) cyc(7) end -- STAX B
        e80[0x12] = function() wmb(SDS.base, R[2].w, R[0].b.l) cyc(7) end -- STAX D
        e80[0x0a] = function() R[0].b.l = rmb(SDS.base, R[1].w) cyc(7) end -- LDAX B
        e80[0x1a] = function() R[0].b.l = rmb(SDS.base, R[2].w) cyc(7) end -- LDAX D
        e80[0x22] = function() wmw(SDS.base, imm80(), R[3].w) cyc(16) end -- SHLD
        e80[0x2a] = function() R[3].w = rmw(SDS.base, imm80()) cyc(16) end -- LHLD
        e80[0x32] = function() wmb(SDS.base, imm80(), R[0].b.l) cyc(13) end -- STA
        e80[0x3a] = function() R[0].b.l = rmb(SDS.base, imm80()) cyc(13) end -- LDA

        for r = 0, 7 do
                e80[0x04 + r * 8] = function() -- INR r: CY unchanged
                        w80(r, inc8(r80(r)))
                        cyc(r == 6 and 10 or 5)
                end
                e80[0x05 + r * 8] = function() -- DCR r
                        w80(r, dec8(r80(r)))
                        if AC_8080 then FL[0] = bxor(FL[0], A_FLAG) end
                        cyc(r == 6 and 10 or 5)
                end
                e80[0x06 + r * 8] = function() -- MVI r,n
                        w80(r, FETCH())
                        cyc(r == 6 and 10 or 7)
                end
        end

        -- Rotates of A: only CY changes
        local function setcy(c)
                FL[0] = bor(band(FL[0], bnot(C_FLAG)), c)
        end
        e80[0x07] = function() -- RLC
                local a = R[0].b.l
                local c = rshift(a, 7)
                R[0].b.l = bor(band(lshift(a, 1), 0xff), c)
                setcy(c)
                cyc(4)
        end
        e80[0x0f] = function() -- RRC
                local a = R[0].b.l
                local c = band(a, 1)
                R[0].b.l = bor(rshift(a, 1), lshift(c, 7))
                setcy(c)
                cyc(4)
        end
        e80[0x17] = function() -- RAL
                local a = R[0].b.l
                R[0].b.l = bor(band(lshift(a, 1), 0xff), band(FL[0], C_FLAG))
                setcy(rshift(a, 7))
                cyc(4)
        end
        e80[0x1f] = function() -- RAR
                local a = R[0].b.l
                R[0].b.l = bor(rshift(a, 1), lshift(band(FL[0], C_FLAG), 7))
                setcy(band(a, 1))
                cyc(4)
        end
        e80[0x27] = function() -- DAA
                if not AC_8080 then
                        ops[0x27]() -- the V20's x86 DAA (2 clocks)
                        cyc(2)      -- the 8080's 4
                        return
                end
                -- As on the 8080: the high digit is adjusted when A > 99h
                -- (x86 DAA checks A > 9Fh when AF is set), and AC is the carry
                -- out of bit 3 of the adjustment
                local a, f = R[0].b.l, FL[0]
                local corr, cy = 0, band(f, C_FLAG)
                if band(a, 0xf) > 9 or band(f, A_FLAG) ~= 0 then corr = 6 end
                if a > 0x99 or cy ~= 0 then corr, cy = corr + 0x60, C_FLAG end
                local ac = band(a, 0xf) + band(corr, 0xf) > 0xf and A_FLAG or 0
                local r = band(a + corr, 0xff)
                R[0].b.l = r
                FL[0] = bor(band(f, bnot(0xd5)), znp8[r], ac, cy)
                cyc(4)
        end
        e80[0x2f] = function() R[0].b.l = band(bnot(R[0].b.l), 0xff) cyc(4) end -- CMA
        e80[0x37] = function() FL[0] = bor(FL[0], C_FLAG) cyc(4) end -- STC
        e80[0x3f] = function() FL[0] = bxor(FL[0], C_FLAG) cyc(4) end -- CMC

        for d = 0, 7 do
                for s = 0, 7 do
                        local op = 0x40 + d * 8 + s
                        if op == 0x76 then
                                e80[op] = function() -- HLT
                                        X.inhlt = 1
                                        cyc(7)
                                end
                        else
                                e80[op] = function() -- MOV d,s
                                        w80(d, r80(s))
                                        cyc((d == 6 or s == 6) and 7 or 5)
                                end
                        end
                end
        end

        -- 80-BF and C6-FE: ADD ADC SUB SBB ANA XRA ORA CMP, on the V20's
        -- ALU (8080 ALU op order: ADD ADC SUB SBB AND XOR OR CMP)
        local alu80 = { [0] = 0, 2, 5, 3, 4, 6, 1, 7 }
        -- With AC_8080, AF as the 8080 has it (see the top of the file)
        local function ac80(f, op)
                if not AC_8080 then return f end
                if op == 2 or op == 3 or op == 7 then -- SUB SBB CMP: not a borrow
                        return function(a, b)
                                local r = f(a, b)
                                FL[0] = bxor(FL[0], A_FLAG)
                                return r
                        end
                elseif op == 4 then -- ANA: bit 3 of either operand
                        return function(a, b)
                                local r = f(a, b)
                                if band(bor(a, b), 8) ~= 0 then FL[0] = bor(FL[0], A_FLAG) end
                                return r
                        end
                end
                return f
        end
        for op = 0, 7 do
                local f = ac80(alu8[alu80[op]], op)
                for s = 0, 7 do
                        e80[0x80 + op * 8 + s] = function()
                                tempc = band(FL[0], C_FLAG)
                                local r = f(R[0].b.l, r80(s))
                                if r then R[0].b.l = r end
                                cyc(s == 6 and 7 or 4)
                        end
                end
                e80[0xc6 + op * 8] = function() -- ADI ACI SUI SBI ANI XRI ORI CPI
                        tempc = band(FL[0], C_FLAG)
                        local r = f(R[0].b.l, FETCH())
                        if r then R[0].b.l = r end
                        cyc(7)
                end
        end

        -- Conditions NZ Z NC C PO PE P M
        local cond80 = {
                [0] = function(f) return band(f, Z_FLAG) == 0 end,
                function(f) return band(f, Z_FLAG) ~= 0 end,
                function(f) return band(f, C_FLAG) == 0 end,
                function(f) return band(f, C_FLAG) ~= 0 end,
                function(f) return band(f, P_FLAG) == 0 end,
                function(f) return band(f, P_FLAG) ~= 0 end,
                function(f) return band(f, N_FLAG) == 0 end,
                function(f) return band(f, N_FLAG) ~= 0 end,
        }
        local function ret80(c) jump(pop80(), c) end
        local function call80(target, c)
                push80(PC[0])
                jump(target, c)
        end
        for cc = 0, 7 do
                local cond = cond80[cc]
                e80[0xc0 + cc * 8] = function() -- Rcc
                        if cond(FL[0]) then ret80(11) else cyc(5) end
                end
                e80[0xc2 + cc * 8] = function() -- Jcc
                        local t = imm80()
                        if cond(FL[0]) then jump(t, 10) else cyc(10) end
                end
                e80[0xc4 + cc * 8] = function() -- Ccc
                        local t = imm80()
                        if cond(FL[0]) then call80(t, 17) else cyc(11) end
                end
                e80[0xc7 + cc * 8] = function() -- RST n
                        call80(cc * 8, 11)
                end
        end
        for p = 0, 2 do
                local r = rp80[p]
                e80[0xc1 + p * 16] = function() R[r].w = pop80() cyc(10) end -- POP rp
                e80[0xc5 + p * 16] = function() push80(R[r].w) cyc(11) end -- PUSH rp
        end
        e80[0xf1] = function() -- POP PSW: A and the low byte of the flags
                local v = pop80()
                R[0].b.l = rshift(v, 8)
                FL[0] = bor(band(FL[0], bor(0xff00, MDW_BIT)), band(v, 0xd5), 2)
                cyc(10)
        end
        e80[0xf5] = function() -- PUSH PSW
                push80(bor(lshift(R[0].b.l, 8), band(FL[0], 0xd5), 2))
                cyc(11)
        end
        e80[0xc3] = function() jump(imm80(), 10) end -- JMP
        e80[0xcb] = e80[0xc3] -- undefined: JMP, as on the 8080
        e80[0xc9] = function() ret80(10) end -- RET
        e80[0xd9] = e80[0xc9] -- undefined: RET, as on the 8080
        e80[0xcd] = function() call80(imm80(), 17) end -- CALL
        e80[0xdd] = e80[0xcd] -- undefined: CALL, as on the 8080
        e80[0xfd] = e80[0xcd]
        e80[0xd3] = function() outb(FETCH(), R[0].b.l) cyc(10) end -- OUT n
        e80[0xdb] = function() R[0].b.l = inb(FETCH()) cyc(10) end -- IN n
        e80[0xe3] = function() -- XTHL
                local v = rmw(SDS.base, R[5].w)
                wmw(SDS.base, R[5].w, R[3].w)
                R[3].w = v
                cyc(18)
        end
        e80[0xe9] = function() jump(R[3].w, 5 + JUMP_FETCH) end -- PCHL
        e80[0xeb] = function() -- XCHG
                local t = R[2].w
                R[2].w = R[3].w
                R[3].w = t
                cyc(4)
        end
        e80[0xf3] = function() FL[0] = band(FL[0], bnot(I_FLAG)) cyc(4) end -- DI
        e80[0xfb] = function() -- EI
                if band(FL[0], I_FLAG) == 0 then X.noint = 1 end
                FL[0] = bor(FL[0], I_FLAG)
                cyc(4)
        end
        e80[0xf9] = function() R[5].w = R[3].w cyc(5) end -- SPHL

        -- ED: CALLN imm8 (ED ED) and RETEM (ED FD), the V20's own
        e80[0xed] = function()
                local op = FETCH()
                if op == 0xed then -- CALLN: a native routine, MD = 0 pushed
                        local vector = FETCH()
                        push(psw())
                        push(SCS.seg)
                        push(PC[0])
                        FL[0] = band(FL[0], NOT_EM)
                        PC[0] = rmw(0, vector * 4)
                        loadcs(rmw(0, vector * 4 + 2))
                        FETCHCLEAR()
                        cycw(58 - JUMP_FETCH, 5)
                elseif op == 0xfd then -- RETEM: back to native mode, MD write-protected
                        local ip = pop()
                        loadcs(pop())
                        local v = pop()
                        FL[0] = bor(band(v, FLAGS_MASK), 2)
                        jump(ip, is16 ~= 0 and 27 or 39)
                else
                        cyc(4)
                end
        end

        for op = 0, 255 do
                assert(e80[op], string.format("nec: no 8080 handler for opcode %02X", op))
        end

        -- One instruction, with its prefixes
        local function run_one()
                ins_start = PC[0]
                seg_ovr = -1
                rep_mode = 0
                local f = FL[0]
                tempc = band(f, C_FLAG)
                trap_after = band(f, T_FLAG)
                if band(f, EM_BIT) ~= 0 then
                        local opcode = FETCH()
                        return e80[opcode]()
                end
                return next_op()
        end

        ---------------------------------------------------------------------
        -- The main loop
        ---------------------------------------------------------------------

        local function exec(cycs)
                is16 = IS8086[0]
                hasfpu = HASFPU[0]
                SSEGS[0] = 0
                CYC[0] = CYC[0] + cycs
                while CYC[0] > 0 do
                        X.cycdiff = CYC[0]
                        X.current_diff = 0
                        CYC[0] = CYC[0] - X.nextcyc
                        X.nextcyc = 0
                        X.fetchclocks = 0

                        -- At the instruction boundary: the single-step trap of
                        -- the last instruction, an NMI, or an interrupt
                        -- request, unless the last instruction holds them off.
                        local taken = false
                        if X.noint == 0 then
                                if trap_after ~= 0 and band(FL[0], T_FLAG) ~= 0 then
                                        interrupt(1, PC[0])
                                        taken = true
                                elseif NMI[0] ~= 0 and NMI_ENABLE[0] ~= 0 and NMI_MASK[0] ~= 0 then
                                        interrupt(2, PC[0])
                                        NMI_ENABLE[0] = 0
                                        taken = true
                                elseif band(FL[0], I_FLAG) ~= 0 and band(PIC.pend, bnot(PIC.mask)) ~= 0 then
                                        local vector = picinterrupt()
                                        if vector ~= 0xff then
                                                interrupt(vector, PC[0])
                                                taken = true
                                        end
                                end
                        end
                        X.noint = 0
                        trap_after = 0

                        if taken then
                                X.inhlt = 0
                                cycw(61 - JUMP_FETCH, 5)
                        elseif X.inhlt ~= 0 then
                                -- An interrupt request ends HLT even with IF
                                -- clear (it is not taken then).
                                if band(PIC.pend, bnot(PIC.mask)) ~= 0 then X.inhlt = 0 end
                                cyc(2)
                        else
                                OLDPC[0] = PC[0]
                                run_one()
                                PC[0] = band(PC[0], 0xffff)
                        end

                        FETCHADD(((X.cycdiff - CYC[0]) - X.memcycs) - X.fetchclocks)
                        local used = X.cycdiff - CYC[0]
                        if used < X.memcycs then CYC[0] = CYC[0] - (X.memcycs - used) end
                        X.memcycs = 0

                        INSC[0] = INSC[0] + 1
                        clockhardware()
                        INS[0] = INS[0] + 1
                end
        end

        return exec
end

return {
        name = "nec",
        kind = "cpu",
        api = 2,
        enabled = ENABLED, -- see the top of the file
        description = "NEC V20/V30 CPU core with 8080 emulation mode (approximate timings)",
        types = {
                { name = "V20", like = "8088" },
                { name = "V30", like = "8086" },
        },
        implements = { "V20", "V30" },
        models = {
                { table = "8088", like = "8088/8", name = "V20/8", type = "V20" },
                { table = "8088", like = "8088/10", name = "V20/10", type = "V20" },
                { table = "8088", like = "8088/12", name = "V20/12", type = "V20" },
                { table = "8088", like = "8088/16", name = "V20/16", type = "V20" },
                { table = "8086", like = "8086/8", name = "V30/8", type = "V30" },
                { table = "8086", like = "8086/10", name = "V30/10", type = "V30" },
                { table = "8086", like = "8086/12", name = "V30/12", type = "V30" },
                { table = "8086", like = "8086/16", name = "V30/16", type = "V30" },
        },
        init = init,
}
