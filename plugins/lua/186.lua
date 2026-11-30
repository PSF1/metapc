--[[
  186.lua - Intel 80186/80188 CPU core for MetaPC, as a Lua component plugin.

  A new CPU for MetaPC: PCem has no 80186/80188 core. This one is built on
  plugins/lua/808x.lua, the Lua port of src/cpu/808x.c (the 8088/8086 core of
  PCem): the prefetch queue, the bus and timer bookkeeping and the state it
  shares with the C core come from there; the instructions follow the
  80186/80188 as Intel documents it and as the hardware-generated
  SingleStepTests suites show it (see "Sources" below).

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
  8088. The 80186 has a 16-bit bus and a 6-byte prefetch queue, the 80188 an
  8-bit bus and a 4-byte queue, as the 8086 and the 8088.

  The instruction set is the NMOS 80186/80188 one: the 8086 instructions;
  PUSHA, POPA, BOUND, PUSH imm, IMUL imm, INS, OUTS, shifts and rotates by an
  immediate count, ENTER and LEAVE; shift counts masked to 5 bits; the
  invalid opcode exception (interrupt 6) for 0F, 63-67, F1, FE /7 and FF /7;
  integer divides that accept the quotients 80h and 8000h; interrupted REP
  string instructions that resume from their first prefix; word accesses at
  offset FFFFh that go on to the next byte past the segment rather than
  wrapping to offset 0.

  WARNINGS (also written to the machine's log when the plugin loads, and in
  docs/lua-plugins.md):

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

  This file is a CPU plugin (kind "cpu", see src/lua/lua-cpu.c). Its init()
  binds the machine part of the plugin API (memory, ports, interrupts,
  clock) and the x86 part (the CPU state, and the 808x C core's internals
  for the prefetch queue and the timer bookkeeping), and returns the
  function MetaPC calls to run the CPU for a slice of time. The registers
  live in the emulator's cpu_state, so the rest of MetaPC (the debugger, the
  save states, the C core if this one fails) sees them as usual.

  To try changes, copy this file to the "lua" folder of your plugin path
  (~/.pcem/plugins/lua); a plugin there replaces the one that ships with
  MetaPC. Then run the tests: tests/test-186 (see tests/cpu186/README.md).
]]

-- ENABLED: whether MetaPC uses this plugin. true: the 80186 and 80188 models
-- are offered in the 8086 and 8088 CPU lists and run on this core. false: the
-- plugin is left out and the models are not offered. Change it and restart
-- MetaPC; nothing else needs to change.
local ENABLED = true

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
local FLAGS_MASK = 0x0fd5 -- the flags that exist; bit 1 always reads 1, bits 12-15 always 1 when pushed

-- Clocks the datasheet counts in a taken jump for fetching the first byte at
-- the target, which this core charges when it fetches that byte.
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

        pcem.log("186: 80186/80188 core loaded. Its clock counts are approximate (from the Intel datasheet), " ..
                 "and the integrated peripherals (DMA, timers, interrupt controller, chip selects) are not " ..
                 "emulated: only their registers at I/O FF00h-FFFFh, which do nothing.\n")

        -- Per-slice copies of settings that only change between slices
        local is16 = 0       -- 1: 80186 (16-bit bus), 0: 80188 (8-bit bus)
        local hasfpu = 0
        -- Per-instruction state
        local tempc = 0                -- the carry flag when the instruction started
        local rmdat, cpu_mod, cpu_rm, cpu_reg = 0, 0, 0, 0
        local ea_seg, ea_off = 0, 0    -- segment base and offset of the memory operand
        local seg_ovr = -1             -- base of the segment named by a prefix, or -1
        local rep_mode = 0             -- 0, or the REP prefix (F2 or F3)
        local ins_start = 0            -- IP of the instruction's first byte (its first prefix)
        local trap_after = 0           -- TF when the instruction started

        local function cyc(n) CYC[0] = CYC[0] - n end
        -- Clocks where the datasheet gives the 80186 and the 80188 apart
        local function cyc2(c186, c188)
                if is16 ~= 0 then CYC[0] = CYC[0] - c186 else CYC[0] = CYC[0] - c188 end
        end
        -- Clocks of a "*" entry: the 80188 takes 4 more for each word that
        -- goes to or from memory.
        local function cycw(c, words)
                if is16 == 0 then c = c + 4 * words end
                CYC[0] = CYC[0] - c
        end

        local function setflag(mask, on)
                if on then FL[0] = bor(FL[0], mask) else FL[0] = band(FL[0], bnot(mask)) end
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
        -- one on the 80186 at an even address, and two otherwise.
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
        -- The second byte of a word at offset FFFFh is at offset 10000h: the
        -- 80186 does not wrap within the segment (the 8086 does).
        local function rmw(s, a)
                local pa = band(s + a, 0xfffff)
                wordbus(pa)
                return bor(rbyte(pa), lshift(rbyte(band(pa + 1, 0xfffff)), 8))
        end
        local function wmb(s, a, v)
                X.memcycs = X.memcycs + 4
                wbyte(band(s + a, 0xfffff), band(v, 0xff))
        end
        local function wmw(s, a, v)
                local pa = band(s + a, 0xfffff)
                wordbus(pa)
                wbyte(pa, band(v, 0xff))
                wbyte(band(pa + 1, 0xfffff), band(rshift(v, 8), 0xff))
        end

        ---------------------------------------------------------------------
        -- Prefetch queue, as in 808x.c (6 bytes filled a word at a time on
        -- the 80186, 4 bytes a byte at a time on the 80188)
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

        -- Shifts and rotates (sub is the ModR/M reg field) of v, n times
        -- (1 to 31), on w bits; returns the result.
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
                elseif sub == 4 then -- SHL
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

        ---------------------------------------------------------------------
        -- The integrated peripherals' register block (see the warnings at the
        -- top): registers that read back what was written, and the relocation
        -- register, which moves the block and holds the ESC trap bit.
        ---------------------------------------------------------------------

        local pcb = {}
        local pcb_port = 0xff00 -- first I/O port of the block
        local esc_trap = false
        local warned_memory_pcb = false

        local function pcb_reset()
                for c = 0, 127 do pcb[c] = 0 end
                pcb[0x7f] = 0x20ff -- relocation register (FEh)
                pcb[0x50] = 0xfffb -- UMCS (A0h)
                pcb_port = 0xff00
                esc_trap = false
        end
        pcb_reset()

        local function in_pcb(port) return band(port, 0xff00) == pcb_port end

        local function pcb_write(port, v)
                local r = rshift(band(port, 0xfe), 1)
                pcb[r] = v
                if r == 0x7f then
                        esc_trap = band(v, 0x8000) ~= 0
                        if band(v, 0x1000) ~= 0 and not warned_memory_pcb then
                                pcem.log("186: the peripheral control block cannot be moved into memory space; " ..
                                         "it stays in I/O space\n")
                                warned_memory_pcb = true
                        end
                        -- In I/O space only R15-R8 count: a port is 16 bits.
                        pcb_port = band(lshift(v, 8), 0xff00)
                end
        end

        -- Port reads and writes, with the block taking its ports
        local function in8(port)
                if in_pcb(port) then
                        local v = pcb[rshift(band(port, 0xfe), 1)]
                        if band(port, 1) ~= 0 then return rshift(v, 8) end
                        return band(v, 0xff)
                end
                return inb(port)
        end
        local function in16(port)
                if in_pcb(port) then return pcb[rshift(band(port, 0xfe), 1)] end
                local lo = inb(port)
                return bor(lo, lshift(inb(band(port + 1, 0xffff)), 8))
        end
        -- A byte write to the block writes the whole register: v16 is what
        -- the CPU has on its internal bus (AX for OUT AL).
        local function out8(port, v, v16)
                if in_pcb(port) then pcb_write(port, v16) return end
                outb(port, v)
        end
        local function out16(port, v)
                if in_pcb(port) then pcb_write(port, v) return end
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
        local function interrupt(vector, ret)
                push(bor(FL[0], 0xf000))
                push(SCS.seg)
                push(ret)
                FL[0] = band(FL[0], NOT_IT)
                PC[0] = rmw(0, vector * 4)
                loadcs(rmw(0, vector * 4 + 2))
                FETCHCLEAR()
        end

        -- Exceptions. Intel's 80C186 manuals (80C186XL/80C188XL User's
        -- Manual, 2.3.1.3) make the ESC opcode exception (7) a fault, whose
        -- return address is the faulting instruction (its first prefix, says
        -- the Hardware Reference Manual), and the divide error (0), array
        -- bounds (5) and invalid opcode (6) exceptions traps, whose return
        -- address is the next instruction: here, the byte after what the CPU
        -- has fetched of the instruction (the V20 suite shows the same for
        -- BOUND).
        local function fault(vector)
                interrupt(vector, ins_start)
                cyc(45)
        end
        local function trap(vector)
                interrupt(vector, PC[0])
                cyc(45)
        end
        local function invalid() trap(6) end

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
        -- the operand is in memory (the 80188's "*")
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
                        rm_cyc(3, 10, 0)
                end
                ops[base + 1] = function() -- op Ew,Gw
                        fetchea()
                        local r = f16(geteaw(), R[cpu_reg].w)
                        if r then seteaw(r) end
                        rm_cyc(3, 10, is_cmp and 1 or 2)
                end
                ops[base + 2] = function() -- op Gb,Eb
                        fetchea()
                        local r = f8(getr8(cpu_reg), geteab())
                        if r then setr8(cpu_reg, r) end
                        rm_cyc(3, 10, 0)
                end
                ops[base + 3] = function() -- op Gw,Ew
                        fetchea()
                        local r = f16(R[cpu_reg].w, geteaw())
                        if r then R[cpu_reg].w = r end
                        rm_cyc(3, 10, 1)
                end
                ops[base + 4] = function() -- op AL,imm8
                        local r = f8(R[0].b.l, FETCH())
                        if r then R[0].b.l = r end
                        cyc(3)
                end
                ops[base + 5] = function() -- op AX,imm16
                        local r = f16(R[0].w, getword())
                        if r then R[0].w = r end
                        cyc(4)
                end
        end

        local function push_seg(seg)
                push(seg.seg)
                cyc2(9, 13)
        end
        local function pop_seg(seg)
                loadseg(pop(), seg)
                cyc2(8, 12)
                X.noint = 1
        end

        ops[0x06] = function() push_seg(SES) end
        ops[0x07] = function() pop_seg(SES) end
        ops[0x0e] = function() push_seg(SCS) end
        ops[0x0f] = invalid -- POP CS on the 8086
        ops[0x16] = function() push_seg(SSS) end
        ops[0x17] = function() pop_seg(SSS) end
        ops[0x1e] = function() push_seg(SDS) end
        ops[0x1f] = function() pop_seg(SDS) end

        -- DAA and DAS as on the 8086: with AF set, the second adjustment
        -- happens above 9Fh rather than 99h.
        ops[0x27] = function() -- DAA
                local al, cf, af = R[0].b.l, band(FL[0], C_FLAG), band(FL[0], A_FLAG)
                local f = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                if band(al, 0xf) > 9 or af ~= 0 then
                        R[0].b.l = band(R[0].b.l + 6, 0xff)
                        f = bor(f, A_FLAG)
                end
                if al > (af ~= 0 and 0x9f or 0x99) or cf ~= 0 then
                        R[0].b.l = band(R[0].b.l + 0x60, 0xff)
                        f = bor(f, C_FLAG)
                end
                FL[0] = f
                setznp8(R[0].b.l)
                cyc(4)
        end
        ops[0x2f] = function() -- DAS
                local al, cf, af = R[0].b.l, band(FL[0], C_FLAG), band(FL[0], A_FLAG)
                local f = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                if band(al, 0xf) > 9 or af ~= 0 then
                        R[0].b.l = band(R[0].b.l - 6, 0xff)
                        f = bor(f, A_FLAG)
                end
                if al > (af ~= 0 and 0x9f or 0x99) or cf ~= 0 then
                        R[0].b.l = band(R[0].b.l - 0x60, 0xff)
                        f = bor(f, C_FLAG)
                end
                FL[0] = f
                setznp8(R[0].b.l)
                cyc(4)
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
                cyc(8)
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
                cyc(7)
        end

        for r = 0, 7 do
                ops[0x40 + r] = function() -- INC r16
                        R[r].w = inc16(R[r].w)
                        cyc(3)
                end
                ops[0x48 + r] = function() -- DEC r16
                        R[r].w = dec16(R[r].w)
                        cyc(3)
                end
                ops[0x50 + r] = function() -- PUSH r16 (PUSH SP pushes the new SP, as on the 8086)
                        local sp = band(R[4].w - 2, 0xffff)
                        R[4].w = sp
                        wmw(SSS.base, sp, R[r].w)
                        cyc2(10, 14)
                end
                ops[0x58 + r] = function() -- POP r16
                        R[r].w = pop()
                        cyc2(10, 14)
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
                cyc2(36, 68)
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
                cyc2(51, 83)
        end
        ops[0x62] = function() -- BOUND Gw,Ma
                fetchea()
                if cpu_mod == 3 then return invalid() end
                local low, high = sx16(geteaw()), sx16(geteaw2())
                local v = sx16(R[cpu_reg].w)
                cycw(34, 2)
                if v < low or v > high then trap(5) end
        end
        for op = 0x63, 0x67 do ops[op] = invalid end
        ops[0x68] = function() -- PUSH imm16
                push(getword())
                cyc2(10, 14)
        end
        ops[0x6a] = function() -- PUSH imm8, sign-extended
                push(band(sx8(FETCH()), 0xffff))
                cyc2(10, 14)
        end
        local function imul_imm(b)
                local a = sx16(geteaw())
                local p = a * b
                R[cpu_reg].w = band(p, 0xffff)
                local hi = arshift(tobit(p), 15)
                local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG, Z_FLAG)))
                if hi ~= 0 and hi ~= -1 then f = bor(f, C_FLAG, V_FLAG) end
                if p == 0 then f = bor(f, Z_FLAG) end
                FL[0] = f
        end
        ops[0x69] = function() -- IMUL Gw,Ew,imm16
                fetchea()
                imul_imm(sx16(getword()))
                rm_cyc(24, 31, 1)
        end
        ops[0x6b] = function() -- IMUL Gw,Ew,imm8
                fetchea()
                imul_imm(sx8(FETCH()))
                rm_cyc(24, 31, 1)
        end

        -- String instructions. Each element function does one element; rep()
        -- runs it CX times (or while ZF says so), stopping at an interrupt or
        -- at the end of the slice and starting again from the first prefix,
        -- as the 80186 does.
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
                local v = in8(R[2].w)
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
                out8(R[2].w, v, v)
                R[6].w = band(R[6].w + delta(1), 0xffff)
        end
        local function outs16()
                local v = rmw(dseg(), R[6].w)
                out16(R[2].w, v)
                R[6].w = band(R[6].w + delta(2), 0xffff)
        end

        -- elem: one element; cmp: whether ZF ends the repeat (CMPS, SCAS);
        -- base, per: the datasheet's "base + per * n"; words: word memory
        -- transfers per element (for the 80188)
        local function rep(elem, cmp, base, per, words)
                cycw(base, 0)
                while R[1].w ~= 0 do
                        X.memcycs = 0
                        elem()
                        R[1].w = band(R[1].w - 1, 0xffff)
                        cycw(per, words)
                        clockhardware()
                        FETCHADD(per - X.memcycs)
                        if cmp and (band(FL[0], Z_FLAG) ~= 0) ~= (rep_mode == 0xf3) then break end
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
        ops[0x6c] = string_op(ins8, false, 14, 8, 8, 0)
        ops[0x6d] = string_op(ins16, false, 14, 8, 8, 1)
        ops[0x6e] = string_op(outs8, false, 14, 8, 8, 0)
        ops[0x6f] = string_op(outs16, false, 14, 8, 8, 1)
        ops[0xa4] = string_op(movs8, false, 14, 8, 8, 0)
        ops[0xa5] = string_op(movs16, false, 14, 8, 8, 2)
        ops[0xa6] = string_op(cmps8, true, 22, 5, 22, 0)
        ops[0xa7] = string_op(cmps16, true, 22, 5, 22, 2)
        ops[0xaa] = string_op(stos8, false, 10, 6, 9, 0)
        ops[0xab] = string_op(stos16, false, 10, 6, 9, 1)
        ops[0xac] = string_op(lods8, false, 12, 6, 11, 0)
        ops[0xad] = string_op(lods16, false, 12, 6, 11, 1)
        ops[0xae] = string_op(scas8, true, 15, 5, 15, 0)
        ops[0xaf] = string_op(scas16, true, 15, 5, 15, 1)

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
                        if cond(FL[0]) then jump(PC[0] + offset, 13) else cyc(4) end
                end
        end

        -- 80-83: ALU with an immediate
        local function group80()
                fetchea()
                local t = geteab()
                local op = cpu_reg
                local r = alu8[op](t, FETCH())
                if r then seteab(r) end
                if op == 7 then rm_cyc(3, 10, 0) else rm_cyc(4, 16, 0) end
        end
        ops[0x80] = group80
        ops[0x82] = group80
        local function group81(imm)
                fetchea()
                local t = geteaw()
                local op = cpu_reg
                local r = alu16[op](t, imm())
                if r then seteaw(r) end
                if op == 7 then rm_cyc(3, 10, 1) else rm_cyc(4, 16, 2) end
        end
        local function imm16() return getword() end
        local function imm8s() return band(sx8(FETCH()), 0xffff) end
        ops[0x81] = function() group81(imm16) end
        ops[0x83] = function() group81(imm8s) end

        ops[0x84] = function() -- TEST Eb,Gb
                fetchea()
                logic8(band(geteab(), getr8(cpu_reg)))
                rm_cyc(3, 10, 0)
        end
        ops[0x85] = function() -- TEST Ew,Gw
                fetchea()
                logic16(band(geteaw(), R[cpu_reg].w))
                rm_cyc(3, 10, 1)
        end
        ops[0x86] = function() -- XCHG Eb,Gb
                fetchea()
                local t = geteab()
                seteab(getr8(cpu_reg))
                setr8(cpu_reg, t)
                rm_cyc(4, 17, 0)
        end
        ops[0x87] = function() -- XCHG Ew,Gw
                fetchea()
                local t = geteaw()
                seteaw(R[cpu_reg].w)
                R[cpu_reg].w = t
                rm_cyc(4, 17, 2)
        end
        ops[0x88] = function() -- MOV Eb,Gb
                fetchea()
                seteab(getr8(cpu_reg))
                rm_cyc(2, 12, 0)
        end
        ops[0x89] = function() -- MOV Ew,Gw
                fetchea()
                seteaw(R[cpu_reg].w)
                rm_cyc(2, 12, 1)
        end
        ops[0x8a] = function() -- MOV Gb,Eb
                fetchea()
                setr8(cpu_reg, geteab())
                rm_cyc(2, 9, 0)
        end
        ops[0x8b] = function() -- MOV Gw,Ew
                fetchea()
                R[cpu_reg].w = geteaw()
                rm_cyc(2, 9, 1)
        end
        local sregs = { [0] = SES, SCS, SSS, SDS }
        ops[0x8c] = function() -- MOV Ew,sreg (reg 4-7 are 0-3 again)
                fetchea()
                seteaw(sregs[band(cpu_reg, 3)].seg)
                if cpu_mod == 3 then cyc(2) else cyc2(11, 15) end
        end
        ops[0x8d] = function() -- LEA
                fetchea()
                if cpu_mod == 3 then return invalid() end
                R[cpu_reg].w = ea_off
                cyc(6)
        end
        ops[0x8e] = function() -- MOV sreg,Ew (as on the 8086, CS too)
                fetchea()
                local v = geteaw()
                local r = band(cpu_reg, 3)
                if r == 1 then
                        loadcs(v)
                        FETCHCLEAR()
                else
                        loadseg(v, sregs[r])
                end
                if cpu_mod == 3 then cyc(2) else cyc2(9, 13) end
                X.noint = 1
        end
        ops[0x8f] = function() -- POP Ew
                fetchea()
                local v = pop()
                seteaw(v)
                if cpu_mod == 3 then cyc2(10, 14) else cyc2(20, 24) end
        end

        ops[0x90] = function() cyc(3) end -- NOP
        for r = 1, 7 do
                ops[0x90 + r] = function() -- XCHG AX,r16
                        local t = R[0].w
                        R[0].w = R[r].w
                        R[r].w = t
                        cyc(3)
                end
        end
        ops[0x98] = function() -- CBW
                R[0].b.h = band(R[0].b.l, 0x80) ~= 0 and 0xff or 0
                cyc(2)
        end
        ops[0x99] = function() -- CWD
                R[2].w = band(R[0].w, 0x8000) ~= 0 and 0xffff or 0
                cyc(4)
        end
        ops[0x9a] = function() -- CALL far
                local off = getword()
                local seg = getword()
                push(SCS.seg)
                push(PC[0])
                loadcs(seg)
                jump(off, is16 ~= 0 and 23 or 31)
        end
        ops[0x9b] = function() cyc(6) end -- WAIT (TEST is always active)
        ops[0x9c] = function() -- PUSHF
                push(bor(FL[0], 0xf000))
                cyc2(9, 13)
        end
        ops[0x9d] = function() -- POPF
                FL[0] = bor(band(pop(), FLAGS_MASK), 2)
                cyc2(8, 12)
        end
        ops[0x9e] = function() -- SAHF
                FL[0] = bor(band(FL[0], 0xff00), band(R[0].b.h, 0xd5), 2)
                cyc(3)
        end
        ops[0x9f] = function() -- LAHF
                R[0].b.h = band(FL[0], 0xff)
                cyc(2)
        end

        ops[0xa0] = function() -- MOV AL,[addr]
                R[0].b.l = rmb(dseg(), getword())
                cyc(8)
        end
        ops[0xa1] = function() -- MOV AX,[addr]
                R[0].w = rmw(dseg(), getword())
                cycw(8, 1)
        end
        ops[0xa2] = function() -- MOV [addr],AL
                wmb(dseg(), getword(), R[0].b.l)
                cyc(9)
        end
        ops[0xa3] = function() -- MOV [addr],AX
                wmw(dseg(), getword(), R[0].w)
                cycw(9, 1)
        end
        ops[0xa8] = function() -- TEST AL,imm8
                logic8(band(R[0].b.l, FETCH()))
                cyc(3)
        end
        ops[0xa9] = function() -- TEST AX,imm16
                logic16(band(R[0].w, getword()))
                cyc(4)
        end

        for r = 0, 7 do
                ops[0xb0 + r] = function() -- MOV r8,imm8
                        setr8(r, FETCH())
                        cyc(3)
                end
                ops[0xb8 + r] = function() -- MOV r16,imm16
                        R[r].w = getword()
                        cyc(4)
                end
        end

        -- C0/C1, D0-D3: shifts and rotates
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
        -- D0-D3 /6 (SETMO on the 8086) is not documented for the 80186
        local function shift_ok()
                if cpu_reg == 6 then
                        invalid()
                        return false
                end
                return true
        end
        ops[0xc0] = function()
                fetchea()
                if not shift_ok() then return end
                shift_rm8(band(FETCH(), 0x1f), 5, 17)
        end
        ops[0xc1] = function()
                fetchea()
                if not shift_ok() then return end
                shift_rm16(band(FETCH(), 0x1f), 5, 17)
        end
        ops[0xd0] = function()
                fetchea()
                if not shift_ok() then return end
                shift_rm8(1, 1, 14)
        end
        ops[0xd1] = function()
                fetchea()
                if not shift_ok() then return end
                shift_rm16(1, 1, 14)
        end
        ops[0xd2] = function()
                fetchea()
                if not shift_ok() then return end
                shift_rm8(band(R[1].b.l, 0x1f), 5, 17)
        end
        ops[0xd3] = function()
                fetchea()
                if not shift_ok() then return end
                shift_rm16(band(R[1].b.l, 0x1f), 5, 17)
        end

        ops[0xc2] = function() -- RET imm16
                local n = getword()
                local ip = pop()
                R[4].w = band(R[4].w + n, 0xffff)
                jump(ip, is16 ~= 0 and 18 or 22)
        end
        ops[0xc3] = function() -- RET
                jump(pop(), is16 ~= 0 and 16 or 20)
        end
        local function load_far(seg)
                fetchea()
                if cpu_mod == 3 then return invalid() end
                local off = geteaw()
                local s = geteaw2()
                R[cpu_reg].w = off
                loadseg(s, seg)
                cyc2(18, 26)
        end
        ops[0xc4] = function() load_far(SES) end -- LES
        ops[0xc5] = function() load_far(SDS) end -- LDS
        ops[0xc6] = function() -- MOV Eb,imm8 (the reg field is ignored)
                fetchea()
                seteab(FETCH())
                cyc(12)
        end
        ops[0xc7] = function() -- MOV Ew,imm16
                fetchea()
                seteaw(getword())
                cyc(13)
        end
        ops[0xc8] = function() -- ENTER imm16,imm8
                local size = getword()
                local level = band(FETCH(), 0x1f)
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
                if level == 0 then
                        cyc2(15, 19)
                elseif level == 1 then
                        cyc2(25, 29)
                else
                        cyc2(22 + 16 * (level - 1), 26 + 20 * (level - 1))
                end
        end
        ops[0xc9] = function() -- LEAVE
                R[4].w = R[5].w
                R[5].w = pop()
                cyc(8)
        end
        ops[0xca] = function() -- RETF imm16
                local n = getword()
                local ip = pop()
                loadcs(pop())
                R[4].w = band(R[4].w + n, 0xffff)
                jump(ip, is16 ~= 0 and 25 or 33)
        end
        ops[0xcb] = function() -- RETF
                local ip = pop()
                loadcs(pop())
                jump(ip, is16 ~= 0 and 22 or 30)
        end
        ops[0xcc] = function() -- INT 3
                interrupt(3, PC[0])
                cyc(45 - JUMP_FETCH)
        end
        ops[0xcd] = function() -- INT imm8
                local vector = FETCH()
                interrupt(vector, PC[0])
                cyc(47 - JUMP_FETCH)
        end
        ops[0xce] = function() -- INTO
                if band(FL[0], V_FLAG) ~= 0 then
                        interrupt(4, PC[0])
                        cyc(48 - JUMP_FETCH)
                else
                        cyc(4)
                end
        end
        ops[0xcf] = function() -- IRET
                local ip = pop()
                loadcs(pop())
                FL[0] = bor(band(pop(), FLAGS_MASK), 2)
                jump(ip, 28)
                NMI_ENABLE[0] = 1
        end

        ops[0xd4] = function() -- AAM
                local base = FETCH()
                if base == 0 then
                        interrupt(0, PC[0])
                        cyc(19)
                        return
                end
                local al = R[0].b.l
                R[0].b.h = floor(al / base)
                R[0].b.l = al % base
                logic8(R[0].b.l)
                cyc(19)
        end
        ops[0xd5] = function() -- AAD
                local base = FETCH()
                R[0].b.l = band(R[0].b.h * base + R[0].b.l, 0xff)
                R[0].b.h = 0
                logic8(R[0].b.l)
                cyc(15)
        end
        ops[0xd6] = function() -- SALC
                R[0].b.l = band(FL[0], C_FLAG) ~= 0 and 0xff or 0
                cyc(3)
        end
        ops[0xd7] = function() -- XLAT
                R[0].b.l = rmb(dseg(), band(R[3].w + R[0].b.l, 0xffff))
                cyc2(11, 15)
        end
        for op = 0xd8, 0xdf do -- ESC: to the 8087 (run by the C x87 code), or interrupt 7
                ops[op] = function()
                        if esc_trap then return fault(7) end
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
                        cyc(6)
                end
        end

        local function loop_op(cond, taken, not_taken)
                return function()
                        local offset = sx8(FETCH())
                        if cond() then jump(PC[0] + offset, taken) else cyc(not_taken) end
                end
        end
        ops[0xe0] = loop_op(function() -- LOOPNE
                R[1].w = band(R[1].w - 1, 0xffff)
                return R[1].w ~= 0 and band(FL[0], Z_FLAG) == 0
        end, 16, 6)
        ops[0xe1] = loop_op(function() -- LOOPE
                R[1].w = band(R[1].w - 1, 0xffff)
                return R[1].w ~= 0 and band(FL[0], Z_FLAG) ~= 0
        end, 16, 6)
        ops[0xe2] = loop_op(function() -- LOOP
                R[1].w = band(R[1].w - 1, 0xffff)
                return R[1].w ~= 0
        end, 16, 6)
        ops[0xe3] = loop_op(function() return R[1].w == 0 end, 15, 5) -- JCXZ

        ops[0xe4] = function() -- IN AL,imm8
                R[0].b.l = in8(FETCH())
                cyc(10)
        end
        ops[0xe5] = function() -- IN AX,imm8
                R[0].w = in16(FETCH())
                cycw(10, 1)
        end
        ops[0xe6] = function() -- OUT imm8,AL
                out8(FETCH(), R[0].b.l, R[0].w)
                cyc(9)
        end
        ops[0xe7] = function() -- OUT imm8,AX
                out16(FETCH(), R[0].w)
                cycw(9, 1)
        end
        ops[0xe8] = function() -- CALL rel16
                local rel = getword()
                push(PC[0])
                jump(PC[0] + rel, is16 ~= 0 and 15 or 19)
        end
        ops[0xe9] = function() -- JMP rel16
                local rel = getword()
                jump(PC[0] + rel, 14)
        end
        ops[0xea] = function() -- JMP far
                local off = getword()
                local seg = getword()
                loadcs(seg)
                jump(off, 14)
        end
        ops[0xeb] = function() -- JMP rel8
                local offset = sx8(FETCH())
                jump(PC[0] + offset, 14)
        end
        ops[0xec] = function() -- IN AL,DX
                R[0].b.l = in8(R[2].w)
                cyc(8)
        end
        ops[0xed] = function() -- IN AX,DX
                R[0].w = in16(R[2].w)
                cycw(8, 1)
        end
        ops[0xee] = function() -- OUT DX,AL
                out8(R[2].w, R[0].b.l, R[0].w)
                cyc(7)
        end
        ops[0xef] = function() -- OUT DX,AX
                out16(R[2].w, R[0].w)
                cycw(7, 1)
        end

        ops[0xf1] = invalid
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
        -- Intel leaves SF, ZF, AF and PF undefined after MUL and IMUL,
        -- but the Intel chips do change ZF, and the NEC V20/V30 leave it as it
        -- was. CPU detection programs (CheckIt, and the classic "xor al,al;
        -- mov al,40h; mul al; jz nec" test) tell the NEC chips apart that way,
        -- so the 80186 sets ZF from the whole product, as the 808x core does.
        local function divide_error()
                interrupt(0, PC[0])
        end
        ops[0xf6] = function()
                fetchea()
                local t = geteab()
                local sub = cpu_reg
                if sub == 0 or sub == 1 then -- TEST Eb,imm8
                        logic8(band(t, FETCH()))
                        rm_cyc(4, 10, 0)
                elseif sub == 2 then -- NOT
                        seteab(band(bnot(t), 0xff))
                        rm_cyc(3, 10, 0)
                elseif sub == 3 then -- NEG
                        seteab(sub8(0, t, -t))
                        rm_cyc(3, 10, 0)
                elseif sub == 4 then -- MUL
                        local p = R[0].b.l * t
                        R[0].w = p
                        local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG, Z_FLAG)))
                        if R[0].b.h ~= 0 then f = bor(f, C_FLAG, V_FLAG) end
                        if p == 0 then f = bor(f, Z_FLAG) end
                        FL[0] = f
                        rm_cyc(27, 33, 0)
                elseif sub == 5 then -- IMUL
                        local p = sx8(R[0].b.l) * sx8(t)
                        R[0].w = band(p, 0xffff)
                        local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG, Z_FLAG)))
                        if p < -128 or p > 127 then f = bor(f, C_FLAG, V_FLAG) end
                        if p == 0 then f = bor(f, Z_FLAG) end
                        FL[0] = f
                        rm_cyc(27, 33, 0)
                elseif sub == 6 then -- DIV
                        local ax = R[0].w
                        rm_cyc(29, 35, 0)
                        if t == 0 or floor(ax / t) > 0xff then return divide_error() end
                        R[0].b.h = ax % t
                        R[0].b.l = floor(ax / t)
                else -- IDIV
                        local a, d = sx16(R[0].w), sx8(t)
                        rm_cyc(48, 54, 0)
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
                        rm_cyc(4, 10, 1)
                elseif sub == 2 then -- NOT
                        seteaw(band(bnot(t), 0xffff))
                        rm_cyc(3, 10, 2)
                elseif sub == 3 then -- NEG
                        seteaw(sub16(0, t, -t))
                        rm_cyc(3, 10, 2)
                elseif sub == 4 then -- MUL
                        local p = R[0].w * t
                        R[0].w = p % 65536
                        R[2].w = floor(p / 65536)
                        local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG, Z_FLAG)))
                        if R[2].w ~= 0 then f = bor(f, C_FLAG, V_FLAG) end
                        if p == 0 then f = bor(f, Z_FLAG) end
                        FL[0] = f
                        rm_cyc(36, 42, 1)
                elseif sub == 5 then -- IMUL
                        local p = sx16(R[0].w) * sx16(t)
                        R[0].w = band(p, 0xffff)
                        R[2].w = band(arshift(p, 16), 0xffff)
                        local f = band(FL[0], bnot(bor(C_FLAG, V_FLAG, Z_FLAG)))
                        if p < -32768 or p > 32767 then f = bor(f, C_FLAG, V_FLAG) end
                        if p == 0 then f = bor(f, Z_FLAG) end
                        FL[0] = f
                        rm_cyc(36, 42, 1)
                elseif sub == 6 then -- DIV
                        local n = R[2].w * 65536 + R[0].w
                        rm_cyc(38, 44, 1)
                        if t == 0 or floor(n / t) > 0xffff then return divide_error() end
                        R[2].w = n % t
                        R[0].w = floor(n / t)
                else -- IDIV
                        local n = tobit(R[2].w * 65536 + R[0].w)
                        local d = sx16(t)
                        rm_cyc(57, 63, 1)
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

        ops[0xfe] = function() -- INC/DEC Eb
                fetchea()
                if cpu_reg >= 2 then return invalid() end
                local t = geteab()
                if cpu_reg == 0 then seteab(inc8(t)) else seteab(dec8(t)) end
                rm_cyc(3, 15, 0)
        end
        ops[0xff] = function()
                fetchea()
                local sub = cpu_reg
                if sub == 0 then -- INC Ew
                        seteaw(inc16(geteaw()))
                        rm_cyc(3, 15, 2)
                elseif sub == 1 then -- DEC Ew
                        seteaw(dec16(geteaw()))
                        rm_cyc(3, 15, 2)
                elseif sub == 2 then -- CALL Ew
                        local target = geteaw()
                        push(PC[0])
                        if cpu_mod == 3 then
                                jump(target, is16 ~= 0 and 13 or 17)
                        else
                                jump(target, is16 ~= 0 and 19 or 27)
                        end
                elseif sub == 3 then -- CALL far Ep
                        if cpu_mod == 3 then return invalid() end
                        local off = geteaw()
                        local seg = geteaw2()
                        push(SCS.seg)
                        push(PC[0])
                        loadcs(seg)
                        jump(off, is16 ~= 0 and 38 or 54)
                elseif sub == 4 then -- JMP Ew
                        local target = geteaw()
                        if cpu_mod == 3 then jump(target, 11) else jump(target, is16 ~= 0 and 17 or 21) end
                elseif sub == 5 then -- JMP far Ep
                        if cpu_mod == 3 then return invalid() end
                        local off = geteaw()
                        local seg = geteaw2()
                        loadcs(seg)
                        jump(off, is16 ~= 0 and 26 or 34)
                elseif sub == 6 then -- PUSH Ew (PUSH SP pushes the new SP, as on the 8086)
                        local sp = band(R[4].w - 2, 0xffff)
                        R[4].w = sp
                        wmw(SSS.base, sp, geteaw())
                        if cpu_mod == 3 then cyc2(10, 14) else cyc2(16, 20) end
                else
                        invalid()
                end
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
        ops[0xf0] = function() -- LOCK
                cyc2(2, 3)
                return next_op()
        end
        ops[0xf2] = function() -- REPNE
                rep_mode = 0xf2
                return next_op()
        end
        ops[0xf3] = function() -- REP/REPE
                rep_mode = 0xf3
                return next_op()
        end

        for op = 0, 255 do
                assert(ops[op], string.format("186: no handler for opcode %02X", op))
        end

        -- One instruction, with its prefixes
        local function run_one()
                ins_start = PC[0]
                seg_ovr = -1
                rep_mode = 0
                local f = FL[0]
                tempc = band(f, C_FLAG)
                trap_after = band(f, T_FLAG)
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
                                cyc(45 - JUMP_FETCH)
                        elseif X.inhlt ~= 0 then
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
        name = "186",
        kind = "cpu",
        api = 2,
        enabled = ENABLED, -- see the top of the file
        description = "Intel 80186/80188 CPU core (approximate timings, no integrated peripherals)",
        types = {
                { name = "80186", like = "8086" },
                { name = "80188", like = "8088" },
        },
        implements = { "80186", "80188" },
        models = {
                { table = "8088", like = "8088/8", name = "80188/8", type = "80188" },
                { table = "8088", like = "8088/10", name = "80188/10", type = "80188" },
                { table = "8088", like = "8088/12", name = "80188/12", type = "80188" },
                { table = "8088", like = "8088/16", name = "80188/16", type = "80188" },
                { table = "8086", like = "8086/8", name = "80186/8", type = "80186" },
                { table = "8086", like = "8086/10", name = "80186/10", type = "80186" },
                { table = "8086", like = "8086/12", name = "80186/12", type = "80186" },
                { table = "8086", like = "8086/16", name = "80186/16", type = "80186" },
        },
        init = init,
}
