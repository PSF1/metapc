--[[
  k6.lua - AMD K6-2+ CPU core for MetaPC, as a Lua component plugin.

  Lua port of the 386-and-later dynamic recompiler of PCem
  (src/cpu/386_dynarec.c and src/codegen), for the AMD K6-2+.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors
    Contributors to src/cpu/386_dynarec.c and src/codegen: Michael J. Manley,
    pghvlaans.

  Lua port and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  How it works

  This file is a CPU plugin (kind "cpu", see src/lua/lua-cpu.c) that runs
  the K6-2+ instead of the C core. It works on the emulator's own CPU state
  (cpu_state, through the x86 part of the plugin API), so it behaves as the
  C core does and the C core can take over at any point.

  exec(cycles) is exec386_dynarec(): it runs the CPU in blocks of
  instructions and, between blocks, delivers exceptions, SMIs, NMIs and
  interrupts and runs the timers.

  A block is translated to Lua source the first time it runs, and LuaJIT
  compiles that to machine code once it is hot. In the translated code the
  lazy flags (cpu_state.flags_op/res/op1/op2, kept in the same form as the C
  core keeps them) live in Lua locals, which LuaJIT keeps in host
  registers, and are written back to cpu_state whenever the block leaves or
  calls C; the x86 registers are read and written in cpu_state itself,
  which LuaJIT turns into register accesses within a trace (see MEMREGS).
  Values are kept as 32-bit integers (bit.tobit and friends), which LuaJIT
  compiles to plain integer instructions.

  Instructions the translator does not know run through the C core's
  instruction function for them, exactly as the C interpreter would run
  them: everything works, and each instruction translated to Lua is a
  speed-up. Each one does exactly what the C instruction function does,
  including the segment checks the C function makes and the order in which
  it reads, writes and sets flags (so a fault leaves the same state).

  Code is watched for writes as the C dynarec does: a page with translated
  code is kept off the direct write path, so writes to it mark the 64-byte
  regions written in the page's dirty_mask, and a block that overlaps a
  written region is translated again.

  The aim is the same behaviour as the C core: the same registers, flags,
  memory and port accesses and exceptions, which tests/cpu386 checks on
  random programs. Cycle counts are allowed to differ.
]]

-- ENABLED: whether MetaPC uses this plugin. true: the K6-2 and K6-2+ run on
-- this Lua core. false: the plugin is left out and they run on the C core
-- (the C dynarec), as before there were plugins. Change it and restart
-- MetaPC; nothing else needs to change.
-- Off for now: it behaves as the C core does (tests/cpu386) and is as fast
-- or faster on hot code, but far slower where LuaJIT does not manage to
-- compile the code (Windows 95's desktop runs at ~5% of real time).
local ENABLED = false

local ffi = require("ffi")
local bit = require("bit")

local band, bor, bxor, bnot = bit.band, bit.bor, bit.bxor, bit.bnot
local lshift, rshift, arshift, tobit = bit.lshift, bit.rshift, bit.arshift, bit.tobit
local format, concat = string.format, table.concat

-- Flags
local C_FLAG, P_FLAG, A_FLAG, Z_FLAG, N_FLAG = 0x0001, 0x0004, 0x0010, 0x0040, 0x0080
local T_FLAG, I_FLAG, D_FLAG, V_FLAG = 0x0100, 0x0200, 0x0400, 0x0800
-- cpu_state.abrt
local ABRT_MASK, ABRT_GPF = 0x7f, 13

local MIN = -2147483648 -- 0x80000000 as an int32
local TWO32 = 4294967296

---------------------------------------------------------------------------
-- Lazy flags, as in x86_flags.h. flags_op numbers the operations in groups
-- of three widths (8, 16, 32 bits). Values are int32; 8- and 16-bit
-- operations keep zero-extended values, as the C core does.

local F_ZN, F_ADD, F_SUB, F_SHL, F_SHR, F_SAR = 1, 4, 7, 10, 13, 16
local F_ROL, F_ROR, F_INC, F_DEC, F_ADC, F_SBC = 19, 22, 25, 28, 31, 34

local FG, FSIGN, FMAX = {}, {}, {}
for fop = 1, 36 do
        local w = (fop - 1) % 3
        FG[fop] = math.floor((fop - 1) / 3)
        FSIGN[fop] = (w == 0) and 0x80 or ((w == 1) and 0x8000 or MIN)
        FMAX[fop] = (w == 0) and 0xff or ((w == 1) and 0xffff or -1)
end
FG[0] = -1
local G_ZN, G_ADD, G_SUB, G_SHL, G_SHR, G_SAR, G_ROL, G_ROR, G_INC, G_DEC, G_ADC, G_SBC = 0, 1, 2, 3, 4, 5, 6, 7,
        8, 9, 10, 11

local PARITY = {}
for c = 0, 255 do
        local n = 0
        for i = 0, 7 do
                if band(c, lshift(1, i)) ~= 0 then n = n + 1 end
        end
        PARITY[c] = (n % 2 == 0)
end

-- Unsigned 32-bit a < b
-- The flag helpers, as source: the main code loads them once, and every
-- translated region loads its own copy. LuaJIT blacklists a function
-- whose traces keep aborting, and then aborts every trace that calls it;
-- with one shared copy, one block it cannot compile would leave all
-- blocks interpreted.
local HELPERS_SRC = [==[
local T = ...
local band, bor, bxor, lshift, rshift, arshift = T.band, T.bor, T.bxor, T.lshift, T.rshift, T.arshift
local FG, FSIGN, FMAX, PARITY = T.FG, T.FSIGN, T.FMAX, T.PARITY
local C_FLAG, P_FLAG, A_FLAG, Z_FLAG, N_FLAG, V_FLAG = 0x0001, 0x0004, 0x0010, 0x0040, 0x0080, 0x0800
local MIN = -2147483648
local F_ZN, F_ADD, F_SUB, F_SHL, F_SHR, F_SAR = 1, 4, 7, 10, 13, 16
local F_ROL, F_ROR, F_INC, F_DEC, F_ADC, F_SBC = 19, 22, 25, 28, 31, 34
local G_ZN, G_ADD, G_SUB, G_SHL, G_SHR, G_SAR, G_ROL, G_ROR, G_INC, G_DEC, G_ADC, G_SBC = 0, 1, 2, 3, 4, 5, 6, 7,
        8, 9, 10, 11
local function ult(a, b) return bxor(a, MIN) < bxor(b, MIN) end

local function sx8(v) return v >= 0x80 and v - 0x100 or v end
local function sx16(v) return v >= 0x8000 and v - 0x10000 or v end

local function CF(fop, res, o1, o2, fl)
        local g = FG[fop]
        if g == G_ADD then
                if fop == F_ADD then return band(o1 + o2, 0x100) ~= 0 end
                if fop == F_ADD + 1 then return band(o1 + o2, 0x10000) ~= 0 end
                return ult(res, o1)
        elseif g == G_ADC then
                return ult(res, o1) or (res == o1 and o2 == FMAX[fop])
        elseif g == G_SUB then
                return ult(o1, o2)
        elseif g == G_SBC then
                return ult(o1, o2) or (o1 == o2 and res ~= 0)
        elseif g == G_SHL then
                return band(lshift(o1, o2 - 1), FSIGN[fop]) ~= 0
        elseif g == G_SHR then
                return band(rshift(o1, o2 - 1), 1) ~= 0
        elseif g == G_SAR then
                local v = o1
                if fop == F_SAR then v = sx8(o1) elseif fop == F_SAR + 1 then v = sx16(o1) end
                return band(arshift(v, o2 - 1), 1) ~= 0
        elseif g == G_ZN then
                return false
        elseif g == G_ROL then
                return band(res, 1) ~= 0
        elseif g == G_ROR then
                return band(res, FSIGN[fop]) ~= 0
        end
        return band(fl, C_FLAG) ~= 0 -- INC, DEC, unknown
end

local function ZF(fop, res, o1, o2, fl)
        local g = FG[fop]
        if g < 0 or g == G_ROL or g == G_ROR then return band(fl, Z_FLAG) ~= 0 end
        return res == 0
end

local function SF(fop, res, o1, o2, fl)
        local g = FG[fop]
        if g < 0 or g == G_ROL or g == G_ROR then return band(fl, N_FLAG) ~= 0 end
        return band(res, FSIGN[fop]) ~= 0
end

local function PF(fop, res, o1, o2, fl)
        local g = FG[fop]
        if g < 0 or g == G_ROL or g == G_ROR then return band(fl, P_FLAG) ~= 0 end
        return PARITY[band(res, 0xff)]
end

local function AF(fop, res, o1, o2, fl)
        local g = FG[fop]
        if g == G_ZN or g == G_SHL or g == G_SHR or g == G_SAR then
                return false
        elseif g == G_ADD or g == G_INC then
                return band(band(o1, 0xf) + band(o2, 0xf), 0x10) ~= 0
        elseif g == G_ADC then
                local r, a = band(res, 0xf), band(o1, 0xf)
                return r < a or (r == a and o2 == FMAX[fop])
        elseif g == G_SUB or g == G_DEC then
                return band(band(o1, 0xf) - band(o2, 0xf), 0x10) ~= 0
        elseif g == G_SBC then
                local a, b = band(o1, 0xf), band(o2, 0xf)
                return a < b or (a == b and band(res, 0xf) ~= 0)
        end
        return band(fl, A_FLAG) ~= 0
end

local function OF(fop, res, o1, o2, fl)
        local g = FG[fop]
        local s = FSIGN[fop]
        if g == G_ZN or g == G_SAR then
                return false
        elseif g == G_ADD or g == G_ADC or g == G_INC then
                return band(bxor(o1, o2), s) == 0 and band(bxor(o1, res), s) ~= 0
        elseif g == G_SUB or g == G_SBC or g == G_DEC then
                return band(band(bxor(o1, o2), bxor(o1, res)), s) ~= 0
        elseif g == G_SHL then
                return band(bxor(lshift(o1, o2), lshift(o1, o2 - 1)), s) ~= 0
        elseif g == G_SHR then
                return o2 == 1 and band(o1, s) ~= 0
        elseif g == G_ROL then
                local sh = (fop == F_ROL) and 7 or ((fop == F_ROL + 1) and 15 or 31)
                return band(bxor(res, rshift(res, sh)), 1) ~= 0
        elseif g == G_ROR then
                local m = (fop == F_ROR) and 0x40 or ((fop == F_ROR + 1) and 0x4000 or 0x40000000)
                return band(bxor(res, rshift(res, 1)), m) ~= 0
        end
        return band(fl, V_FLAG) ~= 0
end

-- flags_rebuild(): the flags word with the lazy flags written into it
local function REBUILD(fop, res, o1, o2, fl)
        if fop == 0 then return fl end
        local f = 0
        if CF(fop, res, o1, o2, fl) then f = f + C_FLAG end
        if PF(fop, res, o1, o2, fl) then f = f + P_FLAG end
        if AF(fop, res, o1, o2, fl) then f = f + A_FLAG end
        if ZF(fop, res, o1, o2, fl) then f = f + Z_FLAG end
        if SF(fop, res, o1, o2, fl) then f = f + N_FLAG end
        if OF(fop, res, o1, o2, fl) then f = f + V_FLAG end
        return bor(band(fl, 0xf72a), f)
end

-- The conditions of Jcc/SETcc/CMOVcc (cond_* in x86_ops_jump.h)
local function COND(cc, fop, res, o1, o2, fl)
        if cc == 0 then return OF(fop, res, o1, o2, fl)
        elseif cc == 1 then return not OF(fop, res, o1, o2, fl)
        elseif cc == 2 then return CF(fop, res, o1, o2, fl)
        elseif cc == 3 then return not CF(fop, res, o1, o2, fl)
        elseif cc == 4 then return ZF(fop, res, o1, o2, fl)
        elseif cc == 5 then return not ZF(fop, res, o1, o2, fl)
        elseif cc == 6 then return CF(fop, res, o1, o2, fl) or ZF(fop, res, o1, o2, fl)
        elseif cc == 7 then return not CF(fop, res, o1, o2, fl) and not ZF(fop, res, o1, o2, fl)
        elseif cc == 8 then return SF(fop, res, o1, o2, fl)
        elseif cc == 9 then return not SF(fop, res, o1, o2, fl)
        elseif cc == 10 then return PF(fop, res, o1, o2, fl)
        elseif cc == 11 then return not PF(fop, res, o1, o2, fl)
        elseif cc == 12 then return SF(fop, res, o1, o2, fl) ~= OF(fop, res, o1, o2, fl)
        elseif cc == 13 then return SF(fop, res, o1, o2, fl) == OF(fop, res, o1, o2, fl)
        elseif cc == 14 then return SF(fop, res, o1, o2, fl) ~= OF(fop, res, o1, o2, fl) or ZF(fop, res, o1, o2, fl)
        end
        return SF(fop, res, o1, o2, fl) == OF(fop, res, o1, o2, fl) and not ZF(fop, res, o1, o2, fl)
end
return { ult = ult, sx8 = sx8, sx16 = sx16, CF = CF, ZF = ZF, SF = SF, PF = PF, AF = AF, OF = OF,
        REBUILD = REBUILD, COND = COND }
]==]
local HELPER_TABLES = { band = band, bor = bor, bxor = bxor, lshift = lshift, rshift = rshift, arshift = arshift,
        FG = FG, FSIGN = FSIGN, FMAX = FMAX, PARITY = PARITY }
-- helper_chunks: every copy loaded, for reenable_jit() (in init)
local helper_chunks = {}
local function load_helpers()
        local chunk = assert(load(HELPERS_SRC, "=k6 flags", "t"))
        helper_chunks[chunk] = true
        return chunk(HELPER_TABLES)
end
local H = load_helpers()
-- The translated regions share copies of the helpers, a new one every 32
-- regions: LuaJIT gives up on a function that keeps failing to compile, and
-- then on every trace through it, so a copy for all would let one bad region
-- slow them all; a copy each made every translation load it again.
local shared_helpers, shared_uses = nil, 0
local function region_helpers()
        if not shared_helpers or shared_uses >= 32 then
                shared_helpers, shared_uses = load_helpers(), 0
        end
        shared_uses = shared_uses + 1
        return shared_helpers
end
local ult, sx8, sx16, CF, ZF, SF, PF, AF, OF, REBUILD, COND = H.ult, H.sx8, H.sx16, H.CF, H.ZF, H.SF, H.PF, H.AF,
        H.OF, H.REBUILD, H.COND

---------------------------------------------------------------------------
-- Decoder: prefixes, opcode, ModR/M, SIB, displacement and immediates, for
-- every instruction whose length can be told from its bytes. Returns nil
-- for the rest (they still run, through the C core, but end the block).

local M_ = true -- has a ModR/M byte
-- One-byte opcodes: { modrm, immediate }. Immediates: "b" 1 byte, "w" 2,
-- "z" 2 or 4 by operand size, "a" 2 or 4 by address size (moffs), "p" far
-- pointer, "e" ENTER (3), "f6"/"f7" TEST's immediate when reg is 0 or 1.
local OP1 = {}
local function op1(lo, hi, modrm, imm)
        for o = lo, hi do OP1[o] = { modrm, imm } end
end
for g = 0, 7 do
        local b = g * 8
        op1(b, b + 3, M_, nil)
        op1(b + 4, b + 4, false, "b")
        op1(b + 5, b + 5, false, "z")
end
op1(0x06, 0x07, false, nil) op1(0x0e, 0x0e, false, nil) op1(0x16, 0x17, false, nil) op1(0x1e, 0x1f, false, nil)
op1(0x27, 0x27, false, nil) op1(0x2f, 0x2f, false, nil) op1(0x37, 0x37, false, nil) op1(0x3f, 0x3f, false, nil)
op1(0x40, 0x61, false, nil)
op1(0x62, 0x63, M_, nil)
op1(0x68, 0x68, false, "z") op1(0x69, 0x69, M_, "z") op1(0x6a, 0x6a, false, "b") op1(0x6b, 0x6b, M_, "b")
op1(0x6c, 0x6f, false, nil)
op1(0x70, 0x7f, false, "b")
op1(0x80, 0x80, M_, "b") op1(0x81, 0x81, M_, "z") op1(0x82, 0x83, M_, "b")
op1(0x84, 0x8f, M_, nil)
op1(0x90, 0x99, false, nil)
op1(0x9a, 0x9a, false, "p")
op1(0x9b, 0x9f, false, nil)
op1(0xa0, 0xa3, false, "a")
op1(0xa4, 0xa7, false, nil) op1(0xa8, 0xa8, false, "b") op1(0xa9, 0xa9, false, "z") op1(0xaa, 0xaf, false, nil)
op1(0xb0, 0xb7, false, "b") op1(0xb8, 0xbf, false, "z")
op1(0xc0, 0xc1, M_, "b") op1(0xc2, 0xc2, false, "w") op1(0xc3, 0xc3, false, nil)
op1(0xc4, 0xc5, M_, nil) op1(0xc6, 0xc6, M_, "b") op1(0xc7, 0xc7, M_, "z")
op1(0xc8, 0xc8, false, "e") op1(0xc9, 0xc9, false, nil) op1(0xca, 0xca, false, "w") op1(0xcb, 0xcc, false, nil)
op1(0xcd, 0xcd, false, "b") op1(0xce, 0xcf, false, nil)
op1(0xd0, 0xd3, M_, nil) op1(0xd4, 0xd5, false, "b") op1(0xd6, 0xd7, false, nil)
op1(0xd8, 0xdf, M_, nil)
op1(0xe0, 0xe7, false, "b") op1(0xe8, 0xe9, false, "z") op1(0xea, 0xea, false, "p") op1(0xeb, 0xeb, false, "b")
op1(0xec, 0xef, false, nil)
op1(0xf1, 0xf1, false, nil) op1(0xf4, 0xf5, false, nil)
op1(0xf6, 0xf6, M_, "f6") op1(0xf7, 0xf7, M_, "f7")
op1(0xf8, 0xfd, false, nil) op1(0xfe, 0xff, M_, nil)

-- Two-byte (0F) opcodes
local OP2 = {}
local function op2(lo, hi, modrm, imm)
        for o = lo, hi do OP2[o] = { modrm, imm } end
end
op2(0x00, 0x03, M_, nil) op2(0x06, 0x06, false, nil) op2(0x08, 0x09, false, nil) op2(0x0b, 0x0b, false, nil)
op2(0x0d, 0x0d, M_, nil) op2(0x0e, 0x0e, false, nil)
op2(0x20, 0x23, M_, nil) op2(0x30, 0x33, false, nil)
op2(0x60, 0x6f, M_, nil) op2(0x71, 0x73, M_, "b") op2(0x74, 0x76, M_, nil) op2(0x77, 0x77, false, nil)
op2(0x7e, 0x7f, M_, nil)
op2(0x80, 0x8f, false, "z")
op2(0x90, 0x9f, M_, nil)
op2(0xa0, 0xa2, false, nil) op2(0xa3, 0xa3, M_, nil) op2(0xa4, 0xa4, M_, "b") op2(0xa5, 0xa5, M_, nil)
op2(0xa8, 0xaa, false, nil) op2(0xab, 0xab, M_, nil) op2(0xac, 0xac, M_, "b") op2(0xad, 0xad, M_, nil)
op2(0xaf, 0xaf, M_, nil)
op2(0xb0, 0xb7, M_, nil) op2(0xba, 0xba, M_, "b") op2(0xbb, 0xbf, M_, nil)
op2(0xc0, 0xc1, M_, nil) op2(0xc7, 0xc7, M_, nil) op2(0xc8, 0xcf, false, nil)
op2(0xd1, 0xd3, M_, nil) op2(0xd5, 0xd5, M_, nil) op2(0xd8, 0xd9, M_, nil) op2(0xdb, 0xdd, M_, nil)
op2(0xdf, 0xdf, M_, nil) op2(0xe1, 0xe2, M_, nil) op2(0xe5, 0xe5, M_, nil) op2(0xe8, 0xe9, M_, nil)
op2(0xeb, 0xed, M_, nil) op2(0xef, 0xef, M_, nil) op2(0xf1, 0xf3, M_, nil) op2(0xf5, 0xf5, M_, nil)
op2(0xf8, 0xfa, M_, nil) op2(0xfc, 0xfe, M_, nil)

-- Most instructions in a block; K6_MAXINS=1 makes every instruction a
-- block of its own, which the tests use to find the one that goes wrong.
local MAX_INS = tonumber(os.getenv("K6_MAXINS") or "") or 100
-- K6_NOCACHE=1 translates every block each time it runs (to tell problems
-- with the block cache from problems with the translation)
local NOCACHE = os.getenv("K6_NOCACHE") ~= nil
-- The x86 registers stay in cpu_state, read and written there by the
-- translated code (LuaJIT forwards the loads and stores within a trace).
-- Keeping them in Lua locals is as fast in loops, but leaves so many live
-- values at every exit of a block that LuaJIT cannot link the traces
-- ("register coalescing too complex"). K6_LOCALREGS=1 keeps them in locals.
local MEMREGS = os.getenv("K6_LOCALREGS") == nil

-- The lazy flags and the effective address, written back to cpu_state.
-- With the registers in cpu_state this is all a block writes back, and
-- goes in as it is; with K6_LOCALREGS the registers are added once the
-- block is done (@SYNC@), after the pass that renames them.
local FLAGS_SYNC = "S.flags_op = fop S.flags_res = fres S.flags_op1 = f1 S.flags_op2 = f2 FL[0] = fl S.eaaddr = eaa E.EASEG[0] = eas"
local SYNC_CODE = MEMREGS and FLAGS_SYNC or "@SYNC@"
-- flags_rebuild() as the C instructions call it: the lazy flags into
-- cpu_state, the C function itself (a port of it, with all its branches,
-- was a function LuaJIT could give up on, and then on every block that
-- called it), the flags word back
local REBUILD_CODE = "if fop ~= 0 then S.flags_op = fop S.flags_res = fres S.flags_op1 = f1 S.flags_op2 = f2 FL[0] = fl E.FLAGS_REBUILD() fl = FL[0] fop = 0 end"

local SEG_ES, SEG_CS, SEG_SS, SEG_DS, SEG_FS, SEG_GS = 0, 1, 2, 3, 4, 5
local SEG_PREFIX = { [0x26] = SEG_ES, [0x2e] = SEG_CS, [0x36] = SEG_SS, [0x3e] = SEG_DS, [0x64] = SEG_FS,
        [0x65] = SEG_GS }
local SEG_NAME = { [0] = "seg_es", "seg_cs", "seg_ss", "seg_ds", "seg_fs", "seg_gs" }

local function is_string_op(op) return (op >= 0xa4 and op <= 0xa7) or (op >= 0xaa and op <= 0xaf) end
-- A REP-prefixed string instruction (decoded)
local function is_rep_string(d) return d.rep ~= nil and d.map == 1 and is_string_op(d.op) end

-- byte(i) gives the i-th byte from the start of the instruction, or nil
-- past the end of the page. use32 is the code segment's default (0x300 for
-- 32-bit, 0 for 16-bit), as cpu_state.op32 holds it.
local function decode(byte, use32)
        local i = 0
        local d = { o32 = band(use32, 0x100) ~= 0, a32 = band(use32, 0x200) ~= 0 }
        while true do
                local b = byte(i)
                if not b then return nil end
                if b == 0x66 then
                        d.o32 = band(use32, 0x100) == 0
                elseif b == 0x67 then
                        d.a32 = band(use32, 0x200) == 0
                elseif SEG_PREFIX[b] then
                        d.seg = SEG_PREFIX[b]
                elseif b == 0xf0 then
                        d.lock = true
                elseif b == 0xf2 or b == 0xf3 then
                        d.rep = b
                else
                        break
                end
                i = i + 1
                if i >= 14 then return nil end
        end
        d.prefixes = i
        local op = byte(i)
        i = i + 1
        local info
        if op == 0x0f then
                op = byte(i)
                if not op then return nil end
                i = i + 1
                d.map = 2
                info = OP2[op]
        else
                d.map = 1
                info = OP1[op]
        end
        d.op = op
        if not info then return nil end

        if info[1] then
                local m = byte(i)
                if not m then return nil end
                i = i + 1
                d.mod, d.reg, d.rm = rshift(m, 6), band(rshift(m, 3), 7), band(m, 7)
                if d.mod ~= 3 then
                        local disp = 0
                        if d.a32 then
                                local base = d.rm
                                if d.rm == 4 then
                                        local s = byte(i)
                                        if not s then return nil end
                                        i = i + 1
                                        d.scale, d.index, base = rshift(s, 6), band(rshift(s, 3), 7), band(s, 7)
                                        if d.index == 4 then d.index = nil end
                                end
                                d.base = base
                                if d.mod == 1 then
                                        disp = 1
                                elseif d.mod == 2 or (d.mod == 0 and base == 5) then
                                        disp = 4
                                        if d.mod == 0 then d.base = nil end
                                end
                        else
                                if d.mod == 1 then
                                        disp = 1
                                elseif d.mod == 2 or (d.mod == 0 and d.rm == 6) then
                                        disp = 2
                                end
                        end
                        local v = 0
                        for k = 0, disp - 1 do
                                local b = byte(i + k)
                                if not b then return nil end
                                v = v + lshift(b, 8 * k)
                        end
                        if disp == 1 then v = sx8(v) elseif disp == 2 then v = sx16(v) end
                        d.disp = tobit(v)
                        i = i + disp
                end
        end

        local imm = info[2]
        local n = 0
        if imm == "b" then n = 1
        elseif imm == "w" then n = 2
        elseif imm == "z" then n = d.o32 and 4 or 2
        elseif imm == "a" then n = d.a32 and 4 or 2
        elseif imm == "p" then n = d.o32 and 6 or 4
        elseif imm == "e" then n = 3
        elseif imm == "f6" then n = (d.reg <= 1) and 1 or 0
        elseif imm == "f7" then n = (d.reg <= 1) and (d.o32 and 4 or 2) or 0
        end
        local v = 0
        for k = 0, math.min(n, 4) - 1 do
                local b = byte(i + k)
                if not b then return nil end
                v = v + lshift(b, 8 * k)
        end
        for k = 4, n - 1 do
                if not byte(i + k) then return nil end
        end
        d.imm = tobit(v)
        d.immlen = n
        i = i + n
        d.len = i
        return d
end

---------------------------------------------------------------------------
-- Code generation. A block becomes the source of a Lua function. Most
-- of what an instruction does that is the same each time is in functions
-- the block makes once (PROLOGUE, AFTERC) and exits it shares (FAULT,
-- SMC): the time goes into making and parsing the text, so the shorter
-- the better, and LuaJIT compiles a call to them as it would the code.

-- Names the generated code uses, set up from the environment table E.
local PROLOGUE = [[
local E, DM, MLO, MHI, DM2 = ... -- MLO, MHI: the 64-byte regions of the page this code is in; DM2: the next page's dirty_mask, for code that runs on into its first region
local band, bor, bxor, bnot, lshift, rshift, arshift, tobit = E.band, E.bor, E.bxor, E.bnot, E.lshift, E.rshift, E.arshift, E.tobit
local RI, S, FL, PC, OLDPC, ABRT, CYC = E.RI, E.S, E.FL, E.PC, E.OLDPC, E.ABRT, E.CYC
local RL, WL, NOPAGE, cast, i32p, u16p, u8p, ptr = E.RL, E.WL, E.NOPAGE, E.cast, E.i32p, E.u16p, E.u8p, E.ptr
local SEGP = E.SEGP
local H = E.load_helpers()
local ult, COND, CF = H.ult, H.COND, H.CF
local CHAIN = E.CHAIN
local readmembl, readmemwl, readmemll = E.readmembl, E.readmemwl, E.readmemll
local writemembl, writememwl, writememll = E.writemembl, E.writememwl, E.writememll
local function CALLC(fn, pc, op32, fetchdat, cc, fop, fres, f1, f2, fl, eaa, eas)
        S.flags_op = fop S.flags_res = fres S.flags_op1 = f1 S.flags_op2 = f2 FL[0] = fl S.eaaddr = eaa E.EASEG[0] = eas
        OLDPC[0] = pc E.OP32[0] = op32 S.ea_seg = SEGP[3] E.SSEGS[0] = 0 PC[0] = pc + 1 E.TRAP[0] = 0 CYC[0] = CYC[0] - cc
        fn(fetchdat)
        return S.flags_op, tobit(S.flags_res), tobit(S.flags_op1), tobit(S.flags_op2), FL[0], S.eaaddr, tobit(E.EASEG[0])
end
local function SEGL(i)
        local sp = SEGP[i]
        local acc = sp.access
        local pm = band(E.CR0[0], 1) ~= 0 and band(S.eflags, 2) == 0
        return tobit(sp.base), tobit(sp.limit_low), tobit(sp.limit_high), pm and band(acc, 10) == 8,
                band(acc, 2) == 0 or (pm and band(acc, 8) ~= 0)
end
]]

local function reg_get(size, r)
        if size == 4 then return "RI[" .. r .. "]" end
        if size == 2 then return "band(RI[" .. r .. "], 65535)" end
        if r < 4 then return "band(RI[" .. r .. "], 255)" end
        return "band(rshift(RI[" .. (r - 4) .. "], 8), 255)"
end

local function reg_set(size, r, v)
        if size == 4 then return format("RI[%d] = %s", r, v) end
        if size == 2 then return format("RI[%d] = bor(band(RI[%d], -65536), band(%s, 65535))", r, r, v) end
        if r < 4 then return format("RI[%d] = bor(band(RI[%d], -256), band(%s, 255))", r, r, v) end
        r = r - 4
        return format("RI[%d] = bor(band(RI[%d], -65281), lshift(band(%s, 255), 8))", r, r, v)
end

-- Mask a result to the operand size (int32 for 32 bits)
local function wrap(size, e)
        if size == 4 then return "tobit(" .. e .. ")" end
        if size == 2 then return "band(" .. e .. ", 65535)" end
        return "band(" .. e .. ", 255)"
end

local function imm_value(size, v)
        if size == 4 then return tobit(v) end
        if size == 2 then return band(v, 0xffff) end
        return band(v, 0xff)
end

local function fop_of(base, size)
        return base + ((size == 1) and 0 or ((size == 2) and 1 or 2))
end

-- Conditions from known flags (see kf in translate()): code for CF and
-- for the conditions of Jcc/SETcc when the flags operation (fop) is a
-- constant, as CF() and COND() work them out
local KEEP = "keep" -- see kf in translate()
local MINS = "-2147483648"
local function NOT(e) return "not (" .. e .. ")" end
-- unsigned a < b for values of width w (0, 1, 2: 8, 16, 32 bits);
-- 8- and 16-bit values are kept zero-extended
local function ul(w, a, b)
        if w == 2 then return format("bxor(%s, %s) < bxor(%s, %s)", a, MINS, b, MINS) end
        return a .. " < " .. b
end
-- CF for the known fop, as CF() in the helpers works it out, or nil
local function known_cf(fop)
        if fop == 0 then return "band(fl, 1) ~= 0" end
        local g, w = FG[fop], (fop - 1) % 3
        if g == G_ZN then return "false"
        elseif g == G_ADD then
                if w == 0 then return "band(f1 + f2, 256) ~= 0" end
                if w == 1 then return "band(f1 + f2, 65536) ~= 0" end
                return ul(2, "fres", "f1")
        elseif g == G_SUB then return ul(w, "f1", "f2")
        elseif g == G_ADC then
                return format("(%s) or (fres == f1 and f2 == %d)", ul(w, "fres", "f1"), FMAX[fop])
        elseif g == G_SBC then
                return format("(%s) or (f1 == f2 and fres ~= 0)", ul(w, "f1", "f2"))
        elseif g == G_INC or g == G_DEC then return "band(fl, 1) ~= 0"
        end
        return nil
end
-- condition cc (as COND()) for the known fop, or nil
local function known_cond(cc, fop)
        if not fop or fop == 0 or cc == 10 or cc == 11 then return nil end
        local g, w, s = FG[fop], (fop - 1) % 3, FSIGN[fop]
        if not (g == G_ZN or g == G_ADD or g == G_SUB or g == G_INC or g == G_DEC) then return nil end
        local Z = "fres == 0"
        local S = (w == 2) and "fres < 0" or format("band(fres, %d) ~= 0", s)
        if g == G_SUB then
                -- f1 - f2: the comparisons themselves
                local x = (w == 0) and 128 or ((w == 1) and 32768 or nil)
                local a, b = "f1", "f2"
                if x then a, b = format("bxor(f1, %d)", x), format("bxor(f2, %d)", x) end
                if cc == 2 then return ul(w, "f1", "f2")
                elseif cc == 3 then return NOT(ul(w, "f1", "f2"))
                elseif cc == 6 then return NOT(ul(w, "f2", "f1"))
                elseif cc == 7 then return ul(w, "f2", "f1")
                elseif cc == 12 then return a .. " < " .. b
                elseif cc == 13 then return a .. " >= " .. b
                elseif cc == 14 then return a .. " <= " .. b
                elseif cc == 15 then return a .. " > " .. b
                end
        end
        local C, O
        if g == G_ZN then
                C, O = "false", "false"
        elseif g == G_ADD or g == G_INC then
                C = known_cf(fop)
                O = format("band(bxor(f1, f2), %d) == 0 and band(bxor(f1, fres), %d) ~= 0", s, s)
        else -- SUB, DEC
                C = known_cf(fop)
                O = format("band(band(bxor(f1, f2), bxor(f1, fres)), %d) ~= 0", s)
        end
        if cc == 0 then return O
        elseif cc == 1 then return NOT(O)
        elseif cc == 2 then return C
        elseif cc == 3 then return NOT(C)
        elseif cc == 4 then return Z
        elseif cc == 5 then return NOT(Z)
        elseif cc == 8 then return S
        elseif cc == 9 then return NOT(S)
        end
        local CZ = format("(%s) or (%s)", C, Z)
        local L_ = (O == "false") and S or format("(%s) ~= (%s)", S, O)
        if cc == 6 then return CZ
        elseif cc == 7 then return NOT(CZ)
        elseif cc == 12 then return L_
        elseif cc == 13 then return NOT(L_)
        elseif cc == 14 then return format("(%s) or (%s)", L_, Z)
        end
        return NOT(format("(%s) or (%s)", L_, Z))
end
-- whether fop is an INC or DEC (CF then stays in the flags word)
local function is_incdec(fop) return fop ~= nil and fop ~= 0 and (FG[fop] == G_INC or FG[fop] == G_DEC) end

local function init(api)
        if os.getenv("K6_NOJIT") then jit.off() end -- debugging: no JIT compilation
        -- A whole operating system makes far more traces and machine code than
        -- LuaJIT's defaults hold (1000 traces, 512 KB), and a full trace cache
        -- is flushed and everything compiled again, over and over: room for
        -- 50000 traces in up to 1 GB of machine code, in 4 MB areas.
        jit.opt.start("maxtrace=50000", "maxmcode=1048576", "sizemcode=4096")
        -- K6_JITOPT=opt,opt,...: LuaJIT optimisation parameters (as -O)
        if os.getenv("K6_JITOPT") then
                local opts = {}
                for o in os.getenv("K6_JITOPT"):gmatch("[^,]+") do opts[#opts + 1] = o end
                jit.opt.start(unpack(opts))
        end
        if os.getenv("K6_JITV") then require("jit.v").start(os.getenv("K6_JITV")) end
        local M = pcem.bind(api.machine)
        local X86 = pcem.bind(api.x86)
        local S = X86.cpu

        local function field(s, ctype, name, ftype)
                return ffi.cast(ftype .. " *", ffi.cast("uint8_t *", s) + ffi.offsetof(ctype, name))
        end
        local PC = field(S, "cpu_state_t", "pc", "uint32_t")
        local OLDPC = field(S, "cpu_state_t", "oldpc", "uint32_t")
        local OP32 = field(S, "cpu_state_t", "op32", "uint32_t")
        local FL = field(S, "cpu_state_t", "flags", "uint16_t")
        local SSEGS = field(S, "cpu_state_t", "ssegs", "int8_t")
        local ABRT = field(S, "cpu_state_t", "abrt", "int8_t")
        local SMI = field(S, "cpu_state_t", "smi_pending", "int8_t")
        local CYC = field(S, "cpu_state_t", "_cycles", "int")
        local CR0 = field(S, "cpu_state_t", "CR0", "uint32_t")
        local SCS = field(S, "cpu_state_t", "seg_cs", "x86seg")
        local SDS = field(S, "cpu_state_t", "seg_ds", "x86seg")
        local RI = ffi.cast("int32_t *", S.regs)
        local SEGP = {}
        for i = 0, 5 do SEGP[i] = field(S, "cpu_state_t", SEG_NAME[i], "x86seg") end

        local NMI, NMI_ENABLE, NMI_MASK = M.nmi, M.nmi_enable, M.nmi_mask
        local NMI_AUTO_CLEAR = X86.nmi_auto_clear
        local PIC_INTPENDING = M.pic_intpending
        local INS, INSC = M.ins, M.insc
        local TSC, TIMER_TARGET = M.tsc, M.timer_target
        -- the 64-bit TSC as two 32-bit halves (little-endian): arithmetic on the
        -- uint64_t itself boxes a new cdata each time outside compiled code
        local TSCW = ffi.cast("uint32_t *", M.tsc)
        local RAMMASK, MEM_SIZE = M.rammask, M.mem_size
        local USE32, STACK32, CUR_STATUS = X86.use32, X86.stack32, X86.cpu_cur_status
        local TRAP = X86.trap
        local ABRT_ERROR = X86.abrt_error
        local CPU_BLOCK_END = X86.cpu_block_end
        local X86_WAS_RESET = X86.x86_was_reset
        local END_AFTER = X86.cpu_end_block_after_ins
        local TEST_HOOK = X86.test_hook

        local fetchl, flags_rebuild, get_phys, get_phys_noabrt = X86.fetchl, X86.flags_rebuild, X86.get_phys, X86.get_phys_noabrt
        local x86_doabrt, x86_int, pmodeint = X86.x86_doabrt, X86.x86_int, X86.pmodeint
        local x86_smi_enter, softresetx86, cpu_set_edx = X86.x86_smi_enter, X86.softresetx86, X86.cpu_set_edx
        local picinterrupt, timer_process = M.picinterrupt, M.timer_process
        local mem_flush_write_page = M.mem_flush_write_page

        local NOPAGE = ffi.cast("uint8_t *", ffi.cast("intptr_t", -1))
        local NO_DIRTY = ffi.new("uint32_t[2]") -- for code outside the RAM pages
        local u32p = ffi.typeof("uint32_t *")
        local PAGE_SIZE = ffi.sizeof("page_t")
        local DIRTY_OFF = ffi.offsetof("page_t", "dirty_mask")
        local EXT_OFF = ffi.offsetof("page_t", "ext_code")

        -- Host pointer for a lookup table entry and a linear address (int32)
        local function ptr(p, a)
                if a < 0 then return p + (a + TWO32) end
                return p + a
        end

        local E = {
                band = band, bor = bor, bxor = bxor, bnot = bnot, lshift = lshift, rshift = rshift, arshift = arshift,
                tobit = tobit, RI = RI, S = S, FL = FL, PC = PC, OLDPC = OLDPC, ABRT = ABRT, CYC = CYC,
                NOPAGE = NOPAGE, cast = ffi.cast,
                i32p = ffi.typeof("int32_t *"), u16p = ffi.typeof("uint16_t *"), u8p = ffi.typeof("uint8_t *"),
                ptr = ptr, load_helpers = region_helpers, SEGP = SEGP,
                readmembl = M.readmembl, readmemwl = M.readmemwl, readmemll = M.readmemll,
                writemembl = M.writemembl, writememwl = M.writememwl, writememll = M.writememll,
                -- used by fallbacks
                OP32 = OP32, SSEGS = SSEGS, TRAP = TRAP, ABRT_ERROR = ABRT_ERROR, CPU_BLOCK_END = CPU_BLOCK_END,
                X86_WAS_RESET = X86_WAS_RESET, END_AFTER = END_AFTER, SMI = SMI, NMI = NMI,
                NMI_ENABLE = NMI_ENABLE, NMI_MASK = NMI_MASK, CR0 = CR0, DYNAREC = X86.cpu_use_dynarec, EASEG = X86.easeg,
                CUR_STATUS = CUR_STATUS, PIC_INTPENDING = PIC_INTPENDING, FLAGS_REBUILD = X86.flags_rebuild,
        }

        -----------------------------------------------------------------
        -- The translator

        local DUMP = os.getenv("K6_DUMP")
        local stats = { blocks = 0, native = 0, fallback = 0, dispatch = 0, interp = 0, ttime = 0, tnew = 0 }
        -- K6_STATS=1 logs counters every 50 slices: blocks, real time, MIPS
        local STATS = os.getenv("K6_STATS")
        if STATS then
                -- LuaJIT flushes all its traces when its trace cache is full
                stats.flush, stats.traces = 0, 0
                jit.attach(function(what)
                        if what == "flush" then stats.flush = stats.flush + 1 end
                end, "trace")
        end

        -- dm: the dirty_mask of the code's page, as two 32-bit words
        local fb_sites, fb_count -- K6_STATS (see E.FBX)
        -- bytes: nil, or the 64-byte region of the page the code is tracked
        -- in a byte at a time (see new_block): then the block keeps to it, and
        -- mlo, mhi are its bytes instead of the page's regions
        local function translate(lin, eip, use32, stack32, dm, bytes)
                local page_off = band(lin, 4095)
                -- the CPU status the code is translated for (code and stack size,
                -- protected and V86 mode, SMM): the key of the block, as for the
                -- C dynarec
                local status = band(CUR_STATUS[0], 0xff)
                -- The next page, for an instruction that runs on into it (as the C
                -- dynarec's blocks do): its physical address, if a page of the RAM
                -- the core tracks is mapped there (false if not), looked up without
                -- a page fault; never by byte (the code keeps to one region then).
                -- The function then also depends on that page's first region.
                local lin2 = (lin - page_off + 4096) % TWO32
                local phys2, uses2 = nil, false
                local function next_page()
                        if phys2 == nil then
                                phys2 = false
                                if not bytes and dm ~= NO_DIRTY then
                                        local p = get_phys_noabrt(lin2)
                                        if p ~= 0xffffffff and rshift(p, 12) < rshift((MEM_SIZE[0] + 384) * 1024, 12) then phys2 = p end
                                end
                        end
                        return phys2
                end
                local function byte_at(off)
                        -- off: from the block start; nil outside the page (and the next
                        -- one, when code may run on into it)
                        local o = page_off + off
                        if o < 0 then return nil end
                        if o >= 4096 then
                                if o >= 4096 + 15 or not next_page() then return nil end
                                return band(fetchl((lin + off) % TWO32), 0xff)
                        end
                        -- a 4-byte fetch from the last 3 bytes would touch the next page
                        -- (and set its accessed bit): read those from the dword before
                        if o <= 4092 then return band(fetchl((lin + off) % TWO32), 0xff) end
                        return band(rshift(fetchl((lin + off - (o - 4092)) % TWO32), 8 * (o - 4092)), 0xff)
                end

                local L = {}            -- lines of the block body
                local segs = {}         -- segments the code uses: [i] = "base" or "check"
                local fallbacks = {}    -- C instruction functions the block calls
                local nfall = 0
                local region = {}       -- offsets of the instructions the function holds
                local off = 0           -- of the instruction being translated, from the block start
                local mlo, mhi = 0, 0   -- 64-byte regions of the page the code was translated from (or bytes)
                local count = 0


                local function emit(s) L[#L + 1] = s end

                -- The lazy flags as the translator knows them. Where the
                -- instruction that last set them is the one just before (in
                -- straight-line code), their operation (fop) is a constant,
                -- and a condition can be worked out from the operands directly
                -- (CMP then JL is f1 < f2) instead of through COND(), whose
                -- branches on fop make long traces with many exits.
                -- kf: the fop known in force as the instruction starts, or nil.
                -- kfo: what the instruction being translated leaves there: a
                -- fop, KEEP (it does not touch the flags), or nil (unknown).
                local kf, kfo = nil, nil
                -- the code for condition cc, now
                local function cond(cc)
                        local e = known_cond(cc, kf)
                        if e then return "(" .. e .. ")" end
                        return format("COND(%d, fop, fres, f1, f2, fl)", cc)
                end
                -- the code for CF, now
                local function cf_now()
                        local e = kf and known_cf(kf)
                        if e then return "(" .. e .. ")" end
                        return "CF(fop, fres, f1, f2, fl)"
                end

                local segsites = {} -- lines of L that read the segments again (after C code)
                local function seg_use(i, check)
                        if check or not segs[i] then segs[i] = check and "check" or (segs[i] or "base") end
                end

                -- the address, as an int32, of the memory operand of d
                local function ea(d)
                        local seg = d.seg
                        local e
                        if d.a32 then
                                local parts = {}
                                if d.base then
                                        parts[#parts + 1] = "RI[" .. d.base .. "]"
                                        if not seg and (d.base == 4 or d.base == 5) then seg = SEG_SS end
                                end
                                if d.index then
                                        if d.scale > 0 then
                                                parts[#parts + 1] = format("lshift(RI[%d], %d)", d.index, d.scale)
                                        else
                                                parts[#parts + 1] = "RI[" .. d.index .. "]"
                                        end
                                end
                                parts[#parts + 1] = tostring(d.disp)
                                e = "tobit(" .. concat(parts, " + ") .. ")"
                        else
                                local rm, mod = d.rm, d.mod
                                local parts
                                if mod == 0 and rm == 6 then
                                        parts = {}
                                else
                                        local a16 = {
                                                [0] = { 3, 6 }, { 3, 7 }, { 5, 6 }, { 5, 7 }, { 6 }, { 7 }, { 5 }, { 3 },
                                        }
                                        parts = {}
                                        for _, r in ipairs(a16[rm]) do parts[#parts + 1] = format("band(RI[%d], 65535)", r) end
                                        if not seg and (rm == 2 or rm == 3 or rm == 6) then seg = SEG_SS end
                                end
                                parts[#parts + 1] = tostring(d.disp)
                                e = "band(" .. concat(parts, " + ") .. ", 65535)"
                        end
                        return e, seg or SEG_DS
                end

                -- an instruction that faults leaves through the block's one fault
                -- exit (::FAULT::, at its end): the state written back, at most
                -- a few of them per instruction, is most of the text otherwise,
                -- and LuaJIT spends its time parsing it
                local function fault(pc)
                        return format("do xpc = %d goto FAULT end", pc)
                end
                local function gpf(pc)
                        return format("do xpc = %d goto GPF end", pc)
                end

                -- Segment checks, as the C instruction does them:
                -- "seg" SEG_CHECK_READ/WRITE, "read" CHECK_READ, "write" CHECK_WRITE
                local function check(kind, size, seg, o, pc)
                        local s = {}
                        seg_use(seg, kind ~= "seg")
                        s[#s + 1] = format("if b%d == -1 then %s end", seg, gpf(pc))
                        if kind == "read" then
                                s[#s + 1] = format("if ult(%s, ll%d) or ult(lh%d, tobit(%s + %d)) or xo%d then %s end", o, seg,
                                        seg, o, size - 1, seg, gpf(pc))
                        elseif kind == "write" then
                                s[#s + 1] = format("if ult(%s, ll%d) or ult(lh%d, tobit(%s + %d)) or nw%d then %s end", o, seg,
                                        seg, o, size - 1, seg, gpf(pc))
                        end
                        return concat(s, " ")
                end

                -- Guest RAM is read and written a byte at a time, through one C
                -- type: LuaJIT takes accesses of different C types to never
                -- overlap, and would forward a stale word over a byte just
                -- written (with the JIT only, so depending on what it compiled).
                --
                -- Read size bytes at linear address la (an int32 local) into v
                -- onfault: code that runs first when the read faults (or none)
                local function mem_read(size, la, v, pc, onfault)
                        local flt = (onfault and onfault .. " " or "") .. fault(pc)
                        if size == 4 then
                                return format("do local p = RL[rshift(%s, 12)] if p ~= NOPAGE and band(%s, 4095) <= 4092 then local q = cast(u8p, ptr(p, %s)) %s = bor(q[0], lshift(q[1], 8), lshift(q[2], 16), lshift(q[3], 24)) else %s = tobit(readmemll(%s)) if ABRT[0] ~= 0 then %s end end end",
                                        la, la, la, v, v, la, flt)
                        elseif size == 2 then
                                return format("do local p = RL[rshift(%s, 12)] if p ~= NOPAGE and band(%s, 4095) <= 4094 then local q = cast(u8p, ptr(p, %s)) %s = bor(q[0], lshift(q[1], 8)) else %s = readmemwl(%s) if ABRT[0] ~= 0 then %s end end end",
                                        la, la, la, v, v, la, flt)
                        end
                        return format("do local p = RL[rshift(%s, 12)] if p ~= NOPAGE then %s = cast(u8p, ptr(p, %s))[0] else %s = readmembl(%s) if ABRT[0] ~= 0 then %s end end end",
                                la, v, la, v, la, flt)
                end

                local wrote = false -- the instruction being translated writes memory
                local function mem_write(size, la, v, pc)
                        wrote = true
                        -- WRn: 0 written, 1 written over this code, 2 faulted
                        local SM = uses2 and "if band(DM[0], MLO) ~= 0 or band(DM[1], MHI) ~= 0 or band(DM2[0], 1) ~= 0 then smc = true end"
                                or "if band(DM[0], MLO) ~= 0 or band(DM[1], MHI) ~= 0 then smc = true end"
                        if size == 4 then
                                return format("do local p = WL[rshift(%s, 12)] if p ~= NOPAGE and band(%s, 4095) <= 4092 then local q, w = cast(u8p, ptr(p, %s)), %s q[0] = band(w, 255) q[1] = band(rshift(w, 8), 255) q[2] = band(rshift(w, 16), 255) q[3] = rshift(w, 24) else writememll(%s, %s) if ABRT[0] ~= 0 then %s end %s end end",
                                        la, la, la, v, la, v, fault(pc), SM)
                        elseif size == 2 then
                                return format("do local p = WL[rshift(%s, 12)] if p ~= NOPAGE and band(%s, 4095) <= 4094 then local q, w = cast(u8p, ptr(p, %s)), %s q[0] = band(w, 255) q[1] = band(rshift(w, 8), 255) else writememwl(%s, %s) if ABRT[0] ~= 0 then %s end %s end end",
                                        la, la, la, v, la, v, fault(pc), SM)
                        end
                        return format("do local p = WL[rshift(%s, 12)] if p ~= NOPAGE then cast(u8p, ptr(p, %s))[0] = %s else writemembl(%s, %s) if ABRT[0] ~= 0 then %s end %s end end",
                                la, la, v, la, v, fault(pc), SM)
                end

                -- The memory operand of d: code setting locals o (offset) and a
                -- (linear address), after the checks.
                local function mem_operand(d, kind, size, pc)
                        local e, seg = ea(d)
                        seg_use(seg, false)
                        return format("local o = %s eaa, eas = o, b%d local a = tobit(b%d + o) %s", e, seg, seg, check(kind, size, seg, "o", pc)),
                                seg
                end

                -- Each exit has a link slot of its own (LK[n], see chain()): the
                -- block it went to last, which it goes to again when that is
                -- still valid, without looking it up
                local nlk = 0
                local function link_slot()
                        nlk = nlk + 1
                        return nlk
                end
                local function exit_to(pc)
                        return format("do " .. SYNC_CODE .. " PC[0] = %d return CHAIN(%d, ic, cc, LK, %d) end", pc, pc, link_slot())
                end

                -- Push and pop, as PUSH_W/PUSH_L/POP_W/POP_L do
                local function push(size, v, pc)
                        seg_use(SEG_SS, false)
                        if stack32 then
                                return format("do local o = tobit(RI[4] - %d) local a = tobit(b2 + o) %s RI[4] = o end", size,
                                        mem_write(size, "a", v, pc))
                        end
                        return format("do local o = band(RI[4] - %d, 65535) local a = tobit(b2 + o) %s RI[4] = bor(band(RI[4], -65536), o) end",
                                size, mem_write(size, "a", v, pc))
                end
                -- leaves the value in local v (declared by the caller); onfault as
                -- for mem_read()
                local function pop(size, pc, onfault)
                        seg_use(SEG_SS, false)
                        if stack32 then
                                return format("do local a = tobit(b2 + RI[4]) %s RI[4] = tobit(RI[4] + %d) end", mem_read(size, "a", "v", pc, onfault), size)
                        end
                        return format("do local o = band(RI[4], 65535) local a = tobit(b2 + o) %s RI[4] = bor(band(RI[4], -65536), band(o + %d, 65535)) end",
                                mem_read(size, "a", "v", pc, onfault), size)
                end

                -- An ALU operation: sets res from dst and src and the lazy flags,
                -- as OP_ARITH and ARITH_MULTI do. Returns code to compute res (and
                -- tempc first, for ADC/SBB) and code to set the flags.
                local function alu(op, size, dst, src)
                        local pre, res, flags = "", nil, nil
                        kfo = fop_of(({ [0] = F_ADD, F_ZN, F_ADC, F_SBC, F_ZN, F_SUB, F_ZN, F_SUB })[op], size)
                        if op == 0 then
                                res = wrap(size, dst .. " + " .. src)
                                flags = format("fop, f1, f2, fres = %d, %s, %s, res", fop_of(F_ADD, size), dst, src)
                        elseif op == 1 then
                                res = format("bor(%s, %s)", dst, src)
                                flags = format("fop, fres = %d, res", fop_of(F_ZN, size))
                        elseif op == 2 then
                                pre = "local tc = " .. cf_now() .. " and 1 or 0 "
                                res = wrap(size, dst .. " + " .. src .. " + tc")
                                flags = format("fop, f1, f2, fres = %d, %s, %s, res", fop_of(F_ADC, size), dst, src)
                        elseif op == 3 then
                                pre = "local tc = " .. cf_now() .. " and 1 or 0 "
                                res = wrap(size, dst .. " - (" .. src .. " + tc)")
                                flags = format("fop, f1, f2, fres = %d, %s, %s, res", fop_of(F_SBC, size), dst, src)
                        elseif op == 4 then
                                res = format("band(%s, %s)", dst, src)
                                flags = format("fop, fres = %d, res", fop_of(F_ZN, size))
                        elseif op == 5 or op == 7 then
                                res = wrap(size, dst .. " - " .. src)
                                flags = format("fop, f1, f2, fres = %d, %s, %s, res", fop_of(F_SUB, size), dst, src)
                        else
                                res = format("bxor(%s, %s)", dst, src)
                                flags = format("fop, fres = %d, res", fop_of(F_ZN, size))
                        end
                        return pre .. "local res = " .. res, flags
                end

                -- r/m operand of size: a register, or memory with the given check
                -- kind. For memory, code that leaves o and a set is returned too.
                local function rm_value(d, size, kind, pc)
                        if d.mod == 3 then return nil, reg_get(size, d.rm) end
                        local code = mem_operand(d, kind, size, pc)
                        return code, nil
                end

                -- Translate one instruction; returns false if it must run in C.
                -- pc: its EIP; nxt: the EIP after it.
                -- REP MOVS and REP STOS, as opREP_MOVS*/opREP_STOS* do (REPNE runs
                -- them the same): with a count, the segments are checked once
                -- (SEG_CHECK); then each iteration checks the destination limit
                -- (CHECK_WRITE_REP: the first byte only for MOVS), reads, writes,
                -- steps the pointers and the count. A fault leaves the work done
                -- so far. Each iteration costs cycles as in C (is486 ? 3 : 4 for
                -- MOVS, is486 ? 4 : 5 for STOS; the K6-2 is a 486 or later), taken
                -- from the cycles counter C uses (cpu_state._cycles, less what the
                -- block has run so far), so the memory functions' own costs count
                -- too; once 1000 cycles (100 without a dynarec) have gone the pass
                -- ends with EIP on the instruction, to carry on later.
                local function rep_string(d, pc)
                        local op = d.op
                        local sz = (band(op, 1) == 0) and 1 or (d.o32 and 4 or 2)
                        local a32 = d.a32
                        local function reg(r) return a32 and ("RI[" .. r .. "]") or format("band(RI[%d], 65535)", r) end
                        local function step(r, delta)
                                if a32 then return format("RI[%d] = tobit(RI[%d] + %s)", r, r, delta) end
                                return format("RI[%d] = bor(band(RI[%d], -65536), band(RI[%d] + %s, 65535))", r, r, r, delta)
                        end
                        local movs = (op == 0xa4 or op == 0xa5)
                        local src = d.seg or SEG_DS
                        seg_use(SEG_ES, true)
                        local s = { format("local cnt = %s if cnt ~= 0 then", reg(1)) }
                        if movs then
                                seg_use(src, false)
                                s[#s + 1] = format("if b%d == -1 then %s end", src, gpf(pc))
                        end
                        s[#s + 1] = format("if b0 == -1 then %s end", gpf(pc))
                        s[#s + 1] = format("local cend = CYC[0] - cc - (E.DYNAREC[0] ~= 0 and 1000 or 100) local d = band(fl, 1024) ~= 0 and %d or %d",
                                -sz, sz)
                        if not movs then s[#s + 1] = "local v = " .. reg_get(sz, 0) end
                        s[#s + 1] = "while true do"
                        s[#s + 1] = format("local o = %s if ult(o, ll0) or ult(lh0, tobit(o + %d)) then %s end", reg(7),
                                movs and 0 or (sz - 1), gpf(pc))
                        s[#s + 1] = "local a = tobit(b0 + o)"
                        if movs then
                                s[#s + 1] = format("local sa = tobit(b%d + %s) local v %s", src, reg(6), mem_read(sz, "sa", "v", pc))
                        end
                        s[#s + 1] = mem_write(sz, "a", "v", pc)
                        s[#s + 1] = step(7, "d")
                        if movs then s[#s + 1] = step(6, "d") end
                        s[#s + 1] = step(1, "-1")
                        s[#s + 1] = format("cc = cc + %d if %s == 0 then break end", movs and 3 or 4, reg(1))
                        s[#s + 1] = format("if CYC[0] - cc < cend then do " .. SYNC_CODE .. " PC[0] = %d return ic, cc, true end end", pc)
                        s[#s + 1] = "end end"
                        emit(concat(s, " "))
                        return true
                end

                -- MOVS, STOS, LODS without REP (opMOVS*/opSTOS*/opLODS*): the
                -- segments checked (SEG_CHECK, no limits), the read, the write,
                -- then the pointers stepped
                local function string_op(d, pc)
                        local op = d.op
                        local sz = (band(op, 1) == 0) and 1 or (d.o32 and 4 or 2)
                        local a32 = d.a32
                        local function reg(r) return a32 and ("RI[" .. r .. "]") or format("band(RI[%d], 65535)", r) end
                        local function step(r)
                                local delta = format("(band(fl, 1024) ~= 0 and %d or %d)", -sz, sz)
                                if a32 then return format("RI[%d] = tobit(RI[%d] + %s)", r, r, delta) end
                                return format("RI[%d] = bor(band(RI[%d], -65536), band(RI[%d] + %s, 65535))", r, r, r, delta)
                        end
                        local src = d.seg or SEG_DS
                        local s = {}
                        if op == 0xa4 or op == 0xa5 then
                                seg_use(src, false)
                                seg_use(SEG_ES, false)
                                s[#s + 1] = format("if b%d == -1 then %s end if b0 == -1 then %s end", src, gpf(pc), gpf(pc))
                                s[#s + 1] = format("local sa = tobit(b%d + %s) local v %s", src, reg(6), mem_read(sz, "sa", "v", pc))
                                s[#s + 1] = format("local a = tobit(b0 + %s) %s", reg(7), mem_write(sz, "a", "v", pc))
                                s[#s + 1] = step(7) .. " " .. step(6)
                        elseif op == 0xaa or op == 0xab then
                                seg_use(SEG_ES, false)
                                s[#s + 1] = format("if b0 == -1 then %s end", gpf(pc))
                                s[#s + 1] = format("local a = tobit(b0 + %s) %s", reg(7), mem_write(sz, "a", reg_get(sz, 0), pc))
                                s[#s + 1] = step(7)
                        else
                                seg_use(src, false)
                                s[#s + 1] = format("if b%d == -1 then %s end", src, gpf(pc))
                                s[#s + 1] = format("local sa = tobit(b%d + %s) local v %s", src, reg(6), mem_read(sz, "sa", "v", pc))
                                s[#s + 1] = reg_set(sz, 0, "v") .. " " .. step(6)
                        end
                        emit(concat(s, " "))
                        return true
                end

                local function native(d, pc, nxt)
                        local op, size = d.op, d.o32 and 4 or 2
                        if d.map == 1 and d.rep and not d.lock and (op == 0xa4 or op == 0xa5 or op == 0xaa or op == 0xab) then
                                kfo = KEEP
                                return rep_string(d, pc)
                        end
                        if d.map == 1 and not d.rep and not d.lock and (op == 0xa4 or op == 0xa5 or (op >= 0xaa and op <= 0xad)) then
                                kfo = KEEP
                                return string_op(d, pc)
                        end
                        if d.lock or d.rep then return false end
                        -- An instruction the C core does not have for this operand or
                        -- address size (it raises #UD there): leave it to the C core.
                        if d.map == 2 then
                                local t = X86.opcodes_0f[0]
                                local idx = op + (d.o32 and 0x100 or 0) + (d.a32 and 0x200 or 0)
                                if t[idx] == t[0xff] then return false end
                        end

                        if d.map == 1 then
                                -- ALU r/m, r and r, r/m; AL/eAX, imm
                                if op < 0x40 and band(op, 7) < 6 then
                                        local alu_op, form = rshift(op, 3), band(op, 7)
                                        local sz = (form == 0 or form == 2 or form == 4) and 1 or size
                                        if form == 4 or form == 5 then
                                                local src = tostring(imm_value(sz, d.imm))
                                                local c, fl = alu(alu_op, sz, reg_get(sz, 0), src)
                                                emit(c .. " " .. fl)
                                                if alu_op ~= 7 then emit(reg_set(sz, 0, "res")) end
                                                return true
                                        end
                                        if form <= 1 then -- r/m op= r
                                                if d.mod == 3 then
                                                        local c, fl = alu(alu_op, sz, reg_get(sz, d.rm), reg_get(sz, d.reg))
                                                        emit(c .. " " .. fl)
                                                        if alu_op ~= 7 then emit(reg_set(sz, d.rm, "res")) end
                                                        return true
                                                end
                                                local kind = "seg"
                                                local code = mem_operand(d, kind, sz, pc)
                                                local c, fl = alu(alu_op, sz, "dst", reg_get(sz, d.reg))
                                                local s = code .. " local dst " .. mem_read(sz, "a", "dst", pc) .. " " .. c
                                                if alu_op ~= 7 then s = s .. " " .. mem_write(sz, "a", "res", pc) end
                                                emit(s .. " " .. fl)
                                                return true
                                        end
                                        -- r op= r/m
                                        if d.mod == 3 then
                                                local c, fl = alu(alu_op, sz, reg_get(sz, d.reg), reg_get(sz, d.rm))
                                                emit(c .. " " .. fl)
                                                if alu_op ~= 7 then emit(reg_set(sz, d.reg, "res")) end
                                                return true
                                        end
                                        local code = mem_operand(d, "seg", sz, pc)
                                        local c, fl = alu(alu_op, sz, reg_get(sz, d.reg), "src")
                                        emit(code .. " local src " .. mem_read(sz, "a", "src", pc) .. " " .. c .. " " .. fl)
                                        if alu_op ~= 7 then emit(reg_set(sz, d.reg, "res")) end
                                        return true
                                end

                                -- group 1: ALU r/m, imm
                                if op == 0x80 or op == 0x81 or op == 0x83 then
                                        local sz = (op == 0x80) and 1 or size
                                        local imm = d.imm
                                        if op == 0x83 then imm = sx8(band(imm, 0xff)) end
                                        local src = tostring(imm_value(sz, imm))
                                        local alu_op = d.reg
                                        if d.mod == 3 then
                                                local c, fl = alu(alu_op, sz, reg_get(sz, d.rm), src)
                                                emit(c .. " " .. fl)
                                                if alu_op ~= 7 then emit(reg_set(sz, d.rm, "res")) end
                                                return true
                                        end
                                        local code = mem_operand(d, "seg", sz, pc)
                                        local c, fl = alu(alu_op, sz, "dst", src)
                                        local s = code .. " local dst " .. mem_read(sz, "a", "dst", pc) .. " " .. c
                                        if alu_op ~= 7 then s = s .. " " .. mem_write(sz, "a", "res", pc) end
                                        emit(s .. " " .. fl)
                                        return true
                                end

                                -- Shifts and rotates (OP_SHIFT_b/w/l): the operand is read
                                -- first, then nothing happens for a count of 0; otherwise the
                                -- flags are rebuilt, the result written, the flags set.
                                -- RCL/RCR run in C.
                                if op == 0xc0 or op == 0xc1 or (op >= 0xd0 and op <= 0xd3) then
                                        local sub = d.reg
                                        if sub == 2 or sub == 3 then return false end
                                        local sz = (band(op, 1) == 0) and 1 or size
                                        local bits = sz * 8
                                        local mask = (sz == 4) and -1 or (lshift(1, bits) - 1)
                                        local count
                                        if op <= 0xc1 then
                                                count = tostring(band(d.imm, 31))
                                        elseif op <= 0xd1 then
                                                count = "1"
                                        else
                                                count = "band(RI[1], 31)"
                                        end
                                        local res, flags
                                        local function m(e)
                                                if sz == 4 then return "tobit(" .. e .. ")" end
                                                return format("band(%s, %d)", e, mask)
                                        end
                                        if sub == 0 or sub == 1 then
                                                local n = (sz == 4) and "c" or format("band(c, %d)", bits - 1)
                                                if sub == 0 then
                                                        res = m(format("bor(lshift(t, %s), rshift(t, %d - %s))", n, bits, n))
                                                else
                                                        res = m(format("bor(rshift(t, %s), lshift(t, %d - %s))", n, bits, n))
                                                end
                                                flags = format("fop, fres = %d, res", fop_of(sub == 0 and F_ROL or F_ROR, sz))
                                        else
                                                if sub == 4 or sub == 6 then
                                                        res = m("lshift(t, c)")
                                                        flags = format("fop, f1, f2, fres = %d, t, c, res", fop_of(F_SHL, sz))
                                                elseif sub == 5 then
                                                        res = "rshift(t, c)"
                                                        flags = format("fop, f1, f2, fres = %d, t, c, res", fop_of(F_SHR, sz))
                                                else
                                                        local sx = (sz == 1) and "((t >= 128) and (t - 256) or t)" or
                                                                ((sz == 2) and "((t >= 32768) and (t - 65536) or t)" or "t")
                                                        res = m("arshift(" .. sx .. ", c)")
                                                        flags = format("fop, f1, f2, fres = %d, t, c, res", fop_of(F_SAR, sz))
                                                end
                                        end
                                        local rebuild = REBUILD_CODE
                                        if d.mod == 3 then
                                                emit(format("local c = %s if c ~= 0 then local t = %s %s local res = %s %s %s end", count,
                                                        reg_get(sz, d.rm), rebuild, res, reg_set(sz, d.rm, "res"), flags))
                                                return true
                                        end
                                        local code = mem_operand(d, "seg", sz, pc)
                                        emit(format("%s local c = %s local t %s if c ~= 0 then %s local res = %s %s %s end", code, count,
                                                mem_read(sz, "a", "t", pc), rebuild, res, mem_write(sz, "a", "res", pc), flags))
                                        return true
                                end

                                -- TEST r/m, r
                                if op == 0x84 or op == 0x85 then
                                        local sz = (op == 0x84) and 1 or size
                                        kfo = fop_of(F_ZN, sz)
                                        if d.mod == 3 then
                                                emit(format("fop, fres = %d, band(%s, %s)", fop_of(F_ZN, sz), reg_get(sz, d.rm),
                                                        reg_get(sz, d.reg)))
                                                return true
                                        end
                                        local code = mem_operand(d, "seg", sz, pc)
                                        emit(code .. " local dst " .. mem_read(sz, "a", "dst", pc) ..
                                                format(" fop, fres = %d, band(dst, %s)", fop_of(F_ZN, sz), reg_get(sz, d.reg)))
                                        return true
                                end
                                if op == 0xa8 or op == 0xa9 then
                                        local sz = (op == 0xa8) and 1 or size
                                        kfo = fop_of(F_ZN, sz)
                                        emit(format("fop, fres = %d, band(%s, %d)", fop_of(F_ZN, sz), reg_get(sz, 0),
                                                imm_value(sz, d.imm)))
                                        return true
                                end

                                -- MOV
                                if op >= 0x88 and op <= 0x8b then
                                        kfo = KEEP
                                        local sz = (op == 0x88 or op == 0x8a) and 1 or size
                                        if op <= 0x89 then -- r/m <- r
                                                if d.mod == 3 then
                                                        emit(reg_set(sz, d.rm, reg_get(sz, d.reg)))
                                                        return true
                                                end
                                                local code = mem_operand(d, "write", sz, pc)
                                                emit(code .. " " .. mem_write(sz, "a", reg_get(sz, d.reg), pc))
                                                return true
                                        end
                                        if d.mod == 3 then
                                                emit(reg_set(sz, d.reg, reg_get(sz, d.rm)))
                                                return true
                                        end
                                        local code = mem_operand(d, "read", sz, pc)
                                        emit(code .. " local v " .. mem_read(sz, "a", "v", pc) .. " " .. reg_set(sz, d.reg, "v"))
                                        return true
                                end
                                if op >= 0xb0 and op <= 0xbf then kfo = KEEP end
                                if op >= 0xb0 and op <= 0xb7 then
                                        emit(reg_set(1, op - 0xb0, tostring(band(d.imm, 0xff))))
                                        return true
                                end
                                if op >= 0xb8 and op <= 0xbf then
                                        emit(reg_set(size, op - 0xb8, tostring(imm_value(size, d.imm))))
                                        return true
                                end
                                if op == 0xc6 or op == 0xc7 then
                                        if d.reg ~= 0 then return false end
                                        kfo = KEEP
                                        local sz = (op == 0xc6) and 1 or size
                                        local v = tostring(imm_value(sz, d.imm))
                                        if d.mod == 3 then
                                                -- the C core checks the segment even for a
                                                -- register; the a16 byte form also checks the
                                                -- limit of an address it has not worked out
                                                if op == 0xc6 and not d.a32 then return false end
                                                local seg = d.seg or SEG_DS
                                                emit(check("seg", sz, seg, "0", pc) .. " " .. reg_set(sz, d.rm, v))
                                                return true
                                        end
                                        -- the a16 byte form also checks the limit, the others do not
                                        local kind = (op == 0xc6 and not d.a32) and "write" or "seg"
                                        local code = mem_operand(d, kind, sz, pc)
                                        emit(code .. " " .. mem_write(sz, "a", v, pc))
                                        return true
                                end

                                -- LEA
                                if op == 0x8d then
                                        if d.mod == 3 then return false end
                                        kfo = KEEP
                                        -- the address only (masked to 16 bits for a 16-bit
                                        -- register), which C also leaves in eaaddr
                                        local e, seg = ea(d)
                                        seg_use(seg, false)
                                        emit(format("local o = %s eaa, eas = o, b%d %s", e, seg, reg_set(size, d.reg, "o")))
                                        return true
                                end

                                -- INC/DEC r
                                if op >= 0x40 and op <= 0x4f then
                                        local r, dec = band(op, 7), op >= 0x48
                                        local v = reg_get(size, r)
                                        -- flags_rebuild_c(), then setadd/setsub..nc
                                        local rb = "if fop ~= 0 then if CF(fop, fres, f1, f2, fl) then fl = bor(fl, 1) else fl = band(fl, -2) end end"
                                        if kf == 0 or is_incdec(kf) then
                                                rb = "" -- CF is in fl already
                                        elseif kf and known_cf(kf) then
                                                rb = format("if %s then fl = bor(fl, 1) else fl = band(fl, -2) end", known_cf(kf))
                                        end
                                        kfo = fop_of(dec and F_DEC or F_INC, size)
                                        emit(format("%s local res = %s fop, f1, f2, fres = %d, %s, 1, res %s", rb,
                                                wrap(size, v .. (dec and " - 1" or " + 1")), kfo, v,
                                                reg_set(size, r, "res")))
                                        return true
                                end

                                -- PUSH/POP r, PUSH imm
                                if (op >= 0x50 and op <= 0x5f) or op == 0x68 or op == 0x6a or (op >= 0x90 and op <= 0x99) then
                                        kfo = KEEP
                                end
                                if op >= 0x50 and op <= 0x57 then
                                        emit(format("do local v = %s %s end", reg_get(size, op - 0x50), push(size, "v", pc)))
                                        return true
                                end
                                if op >= 0x58 and op <= 0x5f then
                                        local r = op - 0x58
                                        if r == 4 then return false end
                                        -- a POP that faults leaves 0 in the register, as POP_W_OP and
                                        -- POP_L_OP do (reg = POP_W() before the abort is checked)
                                        emit("local v " .. pop(size, pc, reg_set(size, r, "0")) .. " " .. reg_set(size, r, "v"))
                                        return true
                                end
                                if op == 0x68 or op == 0x6a then
                                        local imm = d.imm
                                        if op == 0x6a then imm = sx8(band(imm, 0xff)) end
                                        emit(push(size, tostring(imm_value(size, imm)), pc))
                                        return true
                                end

                                -- XCHG r, eAX; NOP
                                if op >= 0x90 and op <= 0x97 then
                                        if op == 0x90 then return true end
                                        local r = op - 0x90
                                        emit(format("local t = %s %s %s", reg_get(size, 0), reg_set(size, 0, reg_get(size, r)),
                                                reg_set(size, r, "t")))
                                        return true
                                end

                                -- CBW/CWDE, CWD/CDQ
                                if op == 0x98 then
                                        if size == 4 then
                                                emit("RI[0] = bor(band(RI[0], 65535), 0) if band(RI[0], 32768) ~= 0 then RI[0] = bor(RI[0], -65536) end")
                                        else
                                                emit("if band(RI[0], 128) ~= 0 then RI[0] = bor(RI[0], 65280) else RI[0] = band(RI[0], -65281) end")
                                        end
                                        return true
                                end
                                if op == 0x99 then
                                        if size == 4 then
                                                emit("RI[2] = (RI[0] < 0) and -1 or 0")
                                        else
                                                emit("if band(RI[0], 32768) ~= 0 then RI[2] = bor(RI[2], 65535) else RI[2] = band(RI[2], -65536) end")
                                        end
                                        return true
                                end

                                -- flag instructions
                                if op == 0xf8 then
                                        emit(REBUILD_CODE .. " fl = band(fl, -2)")
                                        return true
                                elseif op == 0xf9 then
                                        emit(REBUILD_CODE .. " fl = bor(fl, 1)")
                                        return true
                                elseif op == 0xf5 then
                                        emit(REBUILD_CODE .. " fl = bxor(fl, 1)")
                                        return true
                                elseif op == 0xfc then
                                        kfo = KEEP
                                        emit("fl = band(fl, -1025)")
                                        return true
                                elseif op == 0xfd then
                                        kfo = KEEP
                                        emit("fl = bor(fl, 1024)")
                                        return true
                                end
                        else
                                -- MOVZX/MOVSX
                                if op == 0xb6 or op == 0xb7 or op == 0xbe or op == 0xbf then
                                        kfo = KEEP
                                        local from = band(op, 1) == 0 and 1 or 2
                                        local signed = op >= 0xbe
                                        local function ext(v)
                                                if not signed then return v end
                                                if from == 1 then
                                                        return format("((%s >= 128) and (%s - 256) or %s)", v, v, v)
                                                end
                                                return format("((%s >= 32768) and (%s - 65536) or %s)", v, v, v)
                                        end
                                        if d.mod == 3 then
                                                emit(reg_set(size, d.reg, ext(reg_get(from, d.rm))))
                                                return true
                                        end
                                        local code = mem_operand(d, "seg", from, pc)
                                        emit(code .. " local v " .. mem_read(from, "a", "v", pc) .. " " .. reg_set(size, d.reg, ext("v")))
                                        return true
                                end
                                -- SETcc
                                if op >= 0x90 and op <= 0x9f then
                                        kfo = KEEP
                                        local v = format("(%s and 1 or 0)", cond(op - 0x90))
                                        if d.mod == 3 then
                                                emit(reg_set(1, d.rm, v))
                                                return true
                                        end
                                        local code = mem_operand(d, "seg", 1, pc)
                                        emit(code .. " local v = " .. v .. " " .. mem_write(1, "a", "v", pc))
                                        return true
                                end
                        end
                        return false
                end

                -- Control flow that ends the block (or loops it). Returns true if
                -- it translated d.
                local function label(o) return "L" .. (page_off + o) end
                -- Jump to EIP t: a goto if t is in the function (with a check for
                -- time left when it goes back, so loops end), else leave.
                -- Loops of the function (see the emission below): loops[h] = last
                -- offset of the loop with its head at offset h
                local loops = {}
                -- can control go from offset u to offset v with a goto? Not into a
                -- loop from outside it, and backwards only to the head of a loop
                -- holding u (as the jump back at the end of its body).
                local function reachable(u, v)
                        if not region[v] then return false end
                        for h, e in pairs(loops) do
                                local u_in, v_in = (u >= h and u <= e), (v > h and v <= e)
                                if v_in and not u_in then return false end
                        end
                        if v <= u then return loops[v] ~= nil and u <= loops[v] end
                        return true
                end
                local function go(t)
                        local to = t - eip
                        if reachable(off, to) then
                                if to <= off then return "goto C" .. (page_off + to) end
                                return "goto " .. label(to)
                        end
                        return exit_to(t)
                end

                -- Where control can go after d: EIPs it may jump to (that the
                -- translation can follow), and whether it may go on to the next
                -- instruction.
                local function flow(d, nxt)
                        local op, o32 = d.op, d.o32
                        local function target(rel)
                                local t = nxt + rel
                                if o32 then return t % TWO32 end
                                return band(t, 0xffff)
                        end
                        if d.lock or d.rep then return {}, true end
                        if d.map == 2 then
                                if op >= 0x80 and op <= 0x8f then
                                        return { target(o32 and d.imm or sx16(band(d.imm, 0xffff))) }, true
                                end
                                -- MOV CRn and group 7 (INVLPG, LMSW...) can change how code
                                -- addresses translate: the next instruction is fetched anew
                                if op == 0x22 or op == 0x01 then return {}, false end
                                return {}, true
                        end
                        if (op >= 0x70 and op <= 0x7f) or (op >= 0xe0 and op <= 0xe3) then
                                return { target(sx8(band(d.imm, 0xff))) }, true
                        end
                        if op == 0xeb then return { target(sx8(band(d.imm, 0xff))) }, false end
                        if op == 0xe9 then return { target(o32 and d.imm or sx16(band(d.imm, 0xffff))) }, false end
                        -- calls, returns, far jumps, interrupts, HLT, indirect jumps: control
                        -- goes elsewhere (a call comes back through a RET, to a new block)
                        if op == 0xe8 or op == 0xc2 or op == 0xc3 or op == 0xca or op == 0xcb or op == 0xcc or op == 0xcd or
                                op == 0xce or op == 0xcf or op == 0xea or op == 0x9a or op == 0xf4 or
                                (op == 0xff and d.reg >= 2 and d.reg <= 5) then
                                return {}, false
                        end
                        return {}, true
                end

                -- Returns translated, final (the block ends with it).
                -- The count of a native instruction: one instruction, and the
                -- cycles the C dynarec's timing model gives it (set for each
                -- instruction below); JC: what a taken jump adds (jump_cycles())
                local COUNT, JC = "ic = ic + 1 cc = cc + 1", ""
                local function branch(d, pc, nxt)
                        local op = d.op
                        if d.lock or d.rep then return false end
                        local o32 = d.o32
                        local function target(rel)
                                local t = nxt + rel
                                if o32 then return t % TWO32 end
                                return band(t, 0xffff)
                        end
                        local cc_, rel
                        if d.map == 1 and op >= 0x70 and op <= 0x7f then
                                cc_, rel = op - 0x70, sx8(band(d.imm, 0xff))
                        elseif d.map == 2 and op >= 0x80 and op <= 0x8f then
                                cc_, rel = op - 0x80, o32 and d.imm or sx16(band(d.imm, 0xffff))
                        end
                        if cc_ then
                                kfo = KEEP
                                emit(format("%s if %s then %s %s end", COUNT, cond(cc_), JC, go(target(rel))))
                                return true, false
                        end
                        if d.map ~= 1 then return false end
                        -- LOOPNE, LOOPE, LOOP, JCXZ/JECXZ: CX or ECX by the address size,
                        -- the new EIP masked by the operand size
                        if op >= 0xe0 and op <= 0xe3 then
                                local t = target(sx8(band(d.imm, 0xff)))
                                kfo = KEEP
                                local dec, cnt
                                if d.a32 then
                                        dec, cnt = "RI[1] = tobit(RI[1] - 1)", "RI[1] ~= 0"
                                else
                                        dec, cnt = "RI[1] = bor(band(RI[1], -65536), band(RI[1] - 1, 65535))", "band(RI[1], 65535) ~= 0"
                                end
                                local test
                                if op == 0xe0 then
                                        test = cnt .. " and not " .. cond(4)
                                elseif op == 0xe1 then
                                        test = cnt .. " and " .. cond(4)
                                elseif op == 0xe2 then
                                        test = cnt
                                else
                                        dec, test = "", "not (" .. cnt .. ")"
                                end
                                emit(format("%s %s if %s then %s %s end", COUNT, dec, test, JC, go(t)))
                                return true, false
                        end
                        if op == 0xeb or op == 0xe9 then
                                rel = (op == 0xeb) and sx8(band(d.imm, 0xff)) or (o32 and d.imm or sx16(band(d.imm, 0xffff)))
                                emit(COUNT .. " " .. JC .. " " .. go(target(rel)))
                                return true, true
                        end
                        if op == 0xe8 then
                                local size = o32 and 4 or 2
                                rel = o32 and d.imm or sx16(band(d.imm, 0xffff))
                                emit(push(size, tostring(imm_value(size, nxt)), pc) .. " " .. COUNT .. " " .. JC .. " " .. exit_to(target(rel)))
                                return true, true
                        end
                        if op == 0xc3 then
                                local size = o32 and 4 or 2
                                emit("local v " .. pop(size, pc) .. " " .. COUNT .. " " .. JC .. " do " .. SYNC_CODE .. " PC[0] = v return CHAIN(PC[0], ic, cc, LK, " .. link_slot() .. ") end")
                                return true, true
                        end
                        return false
                end

                -- K6_STATS: a block that goes back to the dispatcher after a C
                -- instruction says where and why (E.FBX); otherwise just returns
                local function fb_return(pc, first)
                        if not STATS then return "ic, cc" end
                        fb_sites[#fb_sites + 1] = format("%04x:%08x op %02x", SCS.seg, pc, band(first, 0xff))
                        return format("E.FBX(%d, %d, ic, cc)", #fb_sites, status)
                end

                -- Run d through its C instruction function, as the interpreter
                -- would. Returns true if the block can go on after it.
                -- sti_inline: an STI whose next instruction follows here and then
                -- looks at interrupts (see the emission loop)
                local function fallback(d, pc, nxt, first, fetchdat, sti_inline)
                        nfall = nfall + 1
                        local fname = "FT[" .. nfall .. "]"
                        fallbacks[nfall] = band(bor(first, use32), 0x3ff)
                        if MEMREGS then
                                -- CALLC (in PROLOGUE): the state written back, the C
                                -- function, the state read again
                                emit(format("fop, fres, f1, f2, fl, eaa, eas = CALLC(%s, %d, %d, %d, cc, fop, fres, f1, f2, fl, eaa, eas) cc = 0 ic = ic + 1",
                                        fname, pc, use32, fetchdat))
                                segsites[#segsites + 1] = #L
                        else
                                emit(format("@SYNC@ OLDPC[0] = %d E.OP32[0] = %d S.ea_seg = SEGP[3] E.SSEGS[0] = 0 PC[0] = %d E.TRAP[0] = 0 CYC[0] = CYC[0] - cc cc = 0 %s(%d) ic = ic + 1 @LOAD@",
                                        pc, use32, pc + 1, fname, fetchdat))
                        end
                        -- Then AFTERC (made with the block, see translate) says
                        -- where to go.
                        -- STI holds off interrupts until after the next instruction
                        -- (cpu_end_block_after_ins; MOV SS and POP SS run the next one
                        -- themselves), and the C core looks at them there, the one
                        -- chance an STI, NOP, CLI gives a pending interrupt (Windows 95
                        -- counts on it). When the next instruction follows in this
                        -- function, the hold ends here, and the code after that
                        -- instruction looks for an interrupt (sti_inline); otherwise
                        -- the dispatcher runs the next instruction, then looks.
                        -- What needs the dispatcher (1): an exception, a reset, SMI, the
                        -- STI interrupt hold, the trap flag, NMI, a write to this code.
                        -- What only ends this function (2): the instruction jumped (INT,
                        -- IRET, far CALL and RET...) or changed the CPU status the code
                        -- is translated for (LSS to a stack of the other size, a mode
                        -- switch). Then on to the block at the new EIP, as chain()
                        -- goes, which checks what the dispatcher would first.
                        -- An instruction that ended the C core's block without jumping
                        -- (cpu_block_end: OUT, CLI, POPF...) does so for the interrupt
                        -- check between blocks: an interrupt that is now pending and
                        -- enabled is taken there (2, chain() stops for it); otherwise
                        -- the code goes on here (0).
                        if nxt and d and is_rep_string(d) then
                                -- a partial pass: EIP stays on the instruction to run
                                -- the rest later; not counted as an instruction
                                emit(format("if ABRT[0] == 0 and PC[0] == %d then return ic - 1, cc, true end", pc))
                        end
                        emit(format("do local k = AFTERC(fl, %s, %s) if k ~= 0 then if k == 1 then return %s end return CHAIN(PC[0], ic, cc, LK, %d) end end",
                                nxt and tostring(nxt) or "nil", sti_inline and "false" or "true", fb_return(pc, first), link_slot()))
                        if not nxt then return false end
                        if sti_inline then emit("E.END_AFTER[0] = 0") end
                        return true
                end

                -- 1. Find the instructions: from the entry, following the jumps
                -- that stay in the page and the code that runs on after each one.
                local insts = {}
                local work = { 0 }
                while #work > 0 and count < MAX_INS do
                        local o = table.remove(work)
                        if not region[o] and page_off + o >= 0 and page_off + o <= 4095
                                and (not bytes or rshift(page_off + o, 6) == bytes) then
                                local pc = (eip + o) % TWO32
                                local d = decode(function(i) return byte_at(o + i) end, use32)
                                -- one that runs on into the next page (or may: its length
                                -- unknown, a C instruction may read 15 bytes) only if that
                                -- page is mapped and tracked
                                local cross = page_off + o + (d and d.len or 15) > 4096
                                if cross and not next_page() then d = false end
                                -- the bytes of this page the code depends on: the
                                -- instruction, and the 4 bytes fetched for a fallback (15 if
                                -- its length is unknown)
                                local last = math.min(page_off + o + (d and math.max(d.len, 4) or 15) - 1, 4095)
                                if bytes and d ~= false then
                                        -- by byte, the instruction's own bytes (a C instruction
                                        -- reads nothing past its end from fetchdat), and only
                                        -- what is all in the region
                                        if d then last = page_off + o + d.len - 1 end
                                        if rshift(last, 6) ~= bytes then d = false end
                                end
                                if d ~= false then
                                        -- fetchdat: past the instruction's end and the page, the
                                        -- next page is not read (nothing there is used)
                                        local function fb(i)
                                                if d and i >= d.len and page_off + o + i >= 4096 then return 0 end
                                                return byte_at(o + i) or 0
                                        end
                                        local rec = { pc = pc, d = d, first = byte_at(o),
                                                fetchdat = fb(1) + lshift(fb(2), 8) + lshift(fb(3), 16),
                                                nxt = d and ((pc + d.len) % TWO32) }
                                        if cross then uses2 = true end
                                        region[o] = true
                                        insts[o] = rec
                                        count = count + 1
                                        if bytes then
                                                for k = band(page_off + o, 63), band(last, 63) do
                                                        if k < 32 then mlo = bor(mlo, lshift(1, k)) else mhi = bor(mhi, lshift(1, k - 32)) end
                                                end
                                        else
                                                for r = rshift(page_off + o, 6), rshift(last, 6) do
                                                        if r < 32 then mlo = bor(mlo, lshift(1, r)) else mhi = bor(mhi, lshift(1, r - 32)) end
                                                end
                                        end
                                        if d then
                                                local targets, falls = flow(d, rec.nxt)
                                                for _, t in ipairs(targets) do work[#work + 1] = t - eip end
                                                if falls then work[#work + 1] = o + d.len end
                                        end
                                end
                        end
                end
                if count == 0 then return nil end

                -- 2. Find the loops. A goto back is a plain jump to LuaJIT, which
                -- then never sees a loop and unrolls it until it gives up, so a
                -- loop becomes a Lua loop:
                --     ::Lh:: while true do <body> ::Ch:: <time check> end
                -- with the jumps back to h going forward to ::Ch::. Lua cannot
                -- jump into a block, so a loop must only be entered at its head
                -- (the entry too), and loops must nest; other jumps that would need
                -- it leave the function instead.
                local order = {}
                for o in pairs(region) do order[#order + 1] = o end
                table.sort(order)
                local edges = {}
                for _, o in ipairs(order) do
                        local rec = insts[o]
                        if rec.d then
                                local targets, falls = flow(rec.d, rec.nxt)
                                for _, t in ipairs(targets) do edges[#edges + 1] = { o, t - eip } end
                                if falls then edges[#edges + 1] = { o, o + rec.d.len } end
                        end
                end
                local cand = {}
                for _, e in ipairs(edges) do
                        local u, v = e[1], e[2]
                        if v <= u and region[v] then cand[v] = math.max(cand[v] or v, u) end
                end
                local heads = {}
                for h in pairs(cand) do heads[#heads + 1] = h end
                table.sort(heads)
                for _, h in ipairs(heads) do
                        local last = cand[h]
                        local ok = not (0 > h and 0 <= last)
                        for _, e in ipairs(edges) do
                                local u, v = e[1], e[2]
                                if region[v] and v > h and v <= last and (u < h or u > last) then ok = false end
                        end
                        for h2, e2 in pairs(loops) do
                                local disjoint = last < h2 or h > e2
                                local nested = (h > h2 and last <= e2) or (h2 > h and e2 <= last)
                                if not disjoint and not nested then ok = false end
                        end
                        if ok then loops[h] = last end
                end

                -- An instruction that runs right after an STI in the same function:
                -- not one that may jump within it (a goto does not look for the
                -- interrupt), not a REP (its passes), not another STI, not INT or
                -- IRET, HLT, or one with an interrupt shadow of its own. CALL, RET
                -- and the far and indirect jumps always leave the function through
                -- chain() (or AFTERC, then chain()), which looks for an enabled,
                -- pending interrupt first, as the C core does after the instruction
                -- that follows an STI (Windows 95 idles in STI; RET, STI; CALL).
                local function plain_after_sti(rec)
                        local d = rec and rec.d
                        if not d or d.lock or d.rep then return false end
                        if d.map == 2 then return not (d.op >= 0x80 and d.op <= 0x8f) end
                        local op = d.op
                        if (op >= 0x70 and op <= 0x7f) or (op >= 0xe0 and op <= 0xe3) or op == 0xeb or op == 0xe9 or
                                (op >= 0xcc and op <= 0xcf) or op == 0xf4 or op == 0xfb or op == 0x17 or op == 0x8e then
                                return false
                        end
                        return true
                end
                local after_sti = false -- this instruction runs in the shadow of an STI just before

                -- The cycles of each instruction, from the C dynarec's timing model
                -- for the CPU (codegen_timing_k6.c), fed the instructions as
                -- codegen_generate_call() feeds them: the prefixes one by one (0F
                -- and the FPU escapes D8-DF end them), then the opcode with the
                -- bytes after it; a jump also gets jump_cycles(), the cycles it
                -- takes when taken. The model pairs instructions, so it is fed
                -- them in address order, one region a block for it.
                local function fetch4(off)
                        local v = 0
                        for i = 3, 0, -1 do v = v * 256 + (byte_at(off + i) or 0) end
                        return v
                end
                local function k6_timing(o, pc)
                        X86.timing_start()
                        local op32, opcode, fetchdat, op_pc = use32, byte_at(o) or 0, fetch4(o + 1), pc + 1
                        local table0f, other_table = false, false
                        for _ = 1, 15 do
                                local pc_off, over = false, false
                                if opcode == 0x0f then
                                        table0f, over = true, true
                                elseif opcode == 0x66 then
                                        op32 = bor(bxor(band(use32, 0x100), 0x100), band(op32, 0x200))
                                elseif opcode == 0x67 then
                                        op32 = bor(bxor(band(use32, 0x200), 0x200), band(op32, 0x100))
                                elseif opcode == 0xf2 or opcode == 0xf3 then
                                        other_table = true -- the REP tables
                                elseif opcode >= 0xd8 and opcode <= 0xdf then
                                        other_table, over, pc_off = true, true, true
                                elseif not (opcode == 0x26 or opcode == 0x2e or opcode == 0x36 or opcode == 0x3e or opcode == 0x64 or
                                        opcode == 0x65 or opcode == 0xf0) then
                                        break
                                end
                                local after = o + (op_pc - pc) -- the byte after this prefix
                                fetchdat = fetch4(after)
                                X86.timing_prefix(opcode, fetchdat)
                                opcode = band(fetchdat, 0xff)
                                if not pc_off then fetchdat = fetch4(after + 1) end
                                op_pc = op_pc + 1
                                if over then break end
                        end
                        X86.timing_opcode(opcode, fetchdat, op32, op_pc % TWO32)
                        local cyc = X86.timing_block_cycles[0]
                        X86.timing_block_cycles[0] = 0
                        local jc = 0
                        local jump
                        if table0f then
                                jump = opcode >= 0x80 and opcode <= 0x8f
                        elseif not other_table then
                                jump = band(opcode, 0xf0) == 0x70 or band(opcode, 0xfc) == 0xe0 or opcode == 0xc2 or
                                        band(opcode, 0xfe) == 0xca or band(opcode, 0xfc) == 0xcc or band(opcode, 0xfc) == 0xe8 or
                                        (opcode == 0xff and band(fetchdat, 0x38) >= 0x10 and band(fetchdat, 0x38) < 0x30)
                        end
                        if jump then jc = X86.timing_jump_cycles() end
                        return cyc, jc
                end
                X86.timing_block_start()
                X86.timing_block_cycles[0] = 0

                -- Where control can come from more than the instruction before
                -- (the entry, jump targets, loop heads): the flags are not known
                -- there (see kf)
                local join = { [0] = true }
                do
                        local idx = {}
                        for k, o in ipairs(order) do idx[o] = k end
                        for _, e in ipairs(edges) do
                                local u, v = e[1], e[2]
                                local fall = insts[u].d and v == u + insts[u].d.len and order[idx[u] + 1] == v
                                if not fall then join[v] = true end
                        end
                end

                -- 3. Emit the instructions in address order, each after its label
                if order[1] ~= 0 then emit("goto " .. label(0)) end
                for k, o in ipairs(order) do
                        local rec = insts[o]
                        local d, pc, nxt = rec.d, rec.pc, rec.nxt
                        do
                                local cyc, jc = k6_timing(o, pc)
                                COUNT = format("ic = ic + 1 cc = cc + %d", cyc)
                                JC = jc ~= 0 and format("cc = cc + %d", jc) or ""
                        end
                        off = o
                        emit("::" .. label(o) .. "::")
                        if loops[o] then emit("while true do") end
                        wrote = false
                        -- each instruction in a scope of its own, for its locals
                        if DUMP then
                                -- the address and the instruction's bytes, to read a dump
                                local bs = {}
                                for i = 0, ((d and d.len) or 1) - 1 do bs[#bs + 1] = format("%02x", byte_at(o + i) or 0) end
                                emit(format("do -- %08x %s", pc, concat(bs, " ")))
                        else
                                emit("do")
                        end
                        local done, final = false, false
                        if join[o] then kf = nil end
                        kfo = nil
                        if d then
                                done, final = branch(d, pc, nxt)
                                if done then
                                        stats.native = stats.native + 1
                                elseif native(d, pc, nxt) then
                                        emit(COUNT)
                                        stats.native = stats.native + 1
                                        done = true
                                end
                        end
                        -- the flags as the next instruction finds them (see kf)
                        if not done then kf = nil elseif kfo ~= KEEP then kf = kfo end
                        local go_on = true
                        local sti_inline = false
                        if not done then
                                stats.fallback = stats.fallback + 1
                                if d and d.map == 1 and d.op == 0xfb and not d.rep and not d.lock and order[k + 1] == o + d.len and
                                        plain_after_sti(insts[o + d.len]) then
                                        sti_inline = true
                                        for _, e in pairs(loops) do
                                                if e == o then sti_inline = false end
                                        end
                                        if loops[o + d.len] then sti_inline = false end
                                end
                                go_on = fallback(d, pc, nxt, rec.first, rec.fetchdat, sti_inline)
                        end
                        emit("end")
                        if wrote and nxt then
                                -- it wrote to this code: leave, so it is translated again
                                emit(format("if smc then xpc = %d goto SMC end", nxt))
                        end
                        if after_sti and nxt then
                                -- the instruction after an STI: here the C core looks at
                                -- interrupts; with one enabled and pending, the dispatcher
                                -- takes it (chain() stops for it)
                                emit(format("if band(fl, 512) ~= 0 and E.PIC_INTPENDING[0] ~= 0 then %s end", exit_to(nxt)))
                        end
                        after_sti = sti_inline
                        -- loops whose body ends here, innermost first
                        local ending = {}
                        for h, e in pairs(loops) do
                                if e == o then ending[#ending + 1] = h end
                        end
                        table.sort(ending, function(a, b) return a > b end)
                        if go_on and not final and d then
                                -- on to the next instruction: it follows here, or is
                                -- elsewhere in the function, or is not translated
                                local f = o + d.len
                                if order[k + 1] ~= f or #ending > 0 then emit(go(nxt)) end
                        end
                        for _, h in ipairs(ending) do
                                emit(format("::C%d:: if CYC[0] - cc <= 0 then %s end end", page_off + h, exit_to((eip + h) % TWO32)))
                        end
                end

                -- The cached state, and how it is written back and read again
                local sync = { "RI[0] = r0 RI[1] = r1 RI[2] = r2 RI[3] = r3 RI[4] = r4 RI[5] = r5 RI[6] = r6 RI[7] = r7",
                        FLAGS_SYNC }
                local loadc = { "r0, r1, r2, r3, r4, r5, r6, r7 = RI[0], RI[1], RI[2], RI[3], RI[4], RI[5], RI[6], RI[7]",
                        "fop, fres, f1, f2, fl = S.flags_op, tobit(S.flags_res), tobit(S.flags_op1), tobit(S.flags_op2), FL[0] eaa, eas = S.eaaddr, tobit(E.EASEG[0])" }
                local decl = { "local r0, r1, r2, r3, r4, r5, r6, r7 = RI[0], RI[1], RI[2], RI[3], RI[4], RI[5], RI[6], RI[7]",
                        "local fop, fres, f1, f2, fl = S.flags_op, tobit(S.flags_res), tobit(S.flags_op1), tobit(S.flags_op2), FL[0]",
                        "local eaa, eas = S.eaaddr, tobit(E.EASEG[0]) -- cpu_state.eaaddr and easeg, which C instructions may read even when they have no memory operand",
                        "local smc = false -- a write hit the code of this function",
                        "local xpc -- the EIP of the instruction that faulted, for ::FAULT::" }
                local segload = {}
                for i = 0, 5 do
                        if segs[i] then
                                decl[#decl + 1] = format("local b%d, ll%d, lh%d, xo%d, nw%d", i, i, i, i, i)
                                local s = format("b%d = tobit(SEGP[%d].base)", i, i)
                                if segs[i] == "check" then
                                        -- SEGL (in PROLOGUE): base, limits, execute-only, not writable
                                        s = format("b%d, ll%d, lh%d, xo%d, nw%d = SEGL(%d)", i, i, i, i, i, i)
                                end
                                segload[#segload + 1] = s
                        end
                end
                local segcode = concat(segload, " ")
                loadc[#loadc + 1] = segcode

                -- the segments read again after C code (CALLC), now that the block
                -- says which it uses
                for _, i in ipairs(segsites) do L[i] = L[i] .. " " .. segcode end
                local body = concat(L, "\n")
                local SYNC, LOAD = concat(sync, " "), concat(loadc, " ")
                -- The code is written in its final form with the x86 registers in
                -- cpu_state (RI[n]): a pattern pass over the whole text costs about
                -- as much as LuaJIT parsing it. With K6_LOCALREGS they become the
                -- locals r0..r7, and @SYNC@ and @LOAD@ (which write them back and
                -- read them again) are filled in.
                if MEMREGS then
                        sync[1], loadc[1], decl[1] = "", "", ""
                        SYNC, LOAD = concat(sync, " "), concat(loadc, " ")
                else
                        body = body:gsub("RI%[(%d)%]", "r%1")
                        body = body:gsub("@(%u+)@", { SYNC = SYNC, LOAD = LOAD })
                end
                local SMC = format("(band(DM[0], %d) ~= 0 or band(DM[1], %d) ~= 0%s)", mlo, mhi, uses2 and " or band(DM2[0], 1) ~= 0" or "")

                local src = { PROLOGUE }
                local ft = {}
                for i = 1, nfall do ft[i] = format("E.OPS[%d]", fallbacks[i]) end
                src[#src + 1] = "local FT = { " .. concat(ft, ", ") .. " }"
                if nfall > 0 then
                        -- After a C instruction (see fallback()): 1 back to the
                        -- dispatcher, 2 on to the block at the new EIP, 0 go on here.
                        -- nxt: the EIP that follows here, or nil; endafter: look at
                        -- the STI interrupt hold.
                        src[#src + 1] = format([[
local function AFTERC(fl, nxt, endafter)
        if ABRT[0] ~= 0 or E.X86_WAS_RESET[0] ~= 0 or E.SMI[0] ~= 0 or band(fl, 256) ~= 0 or (E.NMI[0] ~= 0 and E.NMI_ENABLE[0] ~= 0 and E.NMI_MASK[0] ~= 0) or (endafter and E.END_AFTER[0] ~= 0) or %s then return 1 end
        if not nxt or PC[0] ~= nxt or band(E.CUR_STATUS[0], 255) ~= %d then E.CPU_BLOCK_END[0] = 0 return 2 end
        if E.CPU_BLOCK_END[0] ~= 0 then
                E.CPU_BLOCK_END[0] = 0
                if band(fl, 512) ~= 0 and E.PIC_INTPENDING[0] ~= 0 then return 2 end
        end
        return 0
end]], SMC, status)
                end
                if nlk > 0 then
                        -- the link slots, made as an array (false: none yet)
                        src[#src + 1] = "local LK = { " .. string.rep("false, ", nlk) .. "}"
                end
                src[#src + 1] = "return function(ic, cc)"
                src[#src + 1] = concat(decl, "\n")
                src[#src + 1] = segcode
                src[#src + 1] = body
                -- the shared exits, after a return as nothing reaches them but
                -- their gotos: a #GP, then any fault (EIP back on the instruction,
                -- counted), a write to this code (EIP on the next instruction)
                src[#src + 1] = "do return end ::GPF:: ABRT[0] = 13 E.ABRT_ERROR[0] = 0"
                src[#src + 1] = format("::FAULT:: do %s OLDPC[0] = xpc PC[0] = xpc return ic + 1, cc end", SYNC)
                src[#src + 1] = format("::SMC:: do %s PC[0] = xpc return ic, cc end", SYNC)
                src[#src + 1] = "end"
                local text = concat(src, "\n")
                if DUMP then
                        -- K6_DUMP=1 prints every block; K6_DUMP=<hex linear address>[,...]
                        -- writes the blocks starting up to 512 bytes before one of them
                        -- to K6_DUMP_OUT
                        if DUMP == "1" then print(text)
                        else
                                for a in DUMP:gmatch("%x+") do
                                        local at = tonumber(a, 16)
                                        if at - lin >= 0 and at - lin < 512 then
                                                local f = io.open(os.getenv("K6_DUMP_OUT") or "k6dump.txt", "a")
                                                f:write(format("---- block at %08x\n", lin), text, "\n")
                                                f:close()
                                                break
                                        end
                                end
                        end
                end
                local chunk, err = load(text, format("=block@%08x", lin), "t")
                if not chunk then error("k6: bad block at " .. format("%08x", lin) .. ": " .. err .. "\n" .. text) end
                E.OPS = X86.opcodes[0]
                -- the lookup tables, read here and not when the plugin starts: the
                -- emulator makes them (mem_init()) after loading the plugins
                E.RL, E.WL = M.readlookup2[0], M.writelookup2[0]
                stats.blocks = stats.blocks + 1
                -- the next page's dirty_mask, for code that runs on into it
                local dm2 = uses2 and ffi.cast(u32p, ffi.cast("uint8_t *", M.pages[0]) + rshift(phys2, 12) * PAGE_SIZE + DIRTY_OFF) or NO_DIRTY
                return chunk(E, dm, mlo, mhi, dm2), mlo, mhi, uses2 and phys2 or nil, lin2, chunk
        end

        -----------------------------------------------------------------
        -- Blocks: by linear address, checked against CS, the CPU mode and
        -- the physical address, and against writes to their code.

        -- The translated blocks by physical address, as the C dynarec finds
        -- them (codeblock_hash, then the page's tree), then by linear address
        -- (the same physical code mapped at several addresses, by processes
        -- with other page tables); each is checked against EIP, CS base and
        -- CPU status. By linear address alone, every switch between address
        -- spaces would drop the other's blocks and translate them again.
        -- No loops here: this is on the path of every block, and a loop that
        -- LuaJIT gives up on would keep it from compiling any of them.
        local blocks = {}
        local code_pages = {} -- by physical page: { lo, hi = regions with code, list of blocks }
        local marked = {} -- by physical address: code run once, to translate when it runs again

        local function cache_get(phys, lin, eip, cs, status)
                local t = blocks[phys]
                if not t then return nil end
                local b = t[lin]
                if b and b.eip == eip and b.cs == cs and b.status == status then return b end
                return nil
        end
        local function cache_del(b)
                local t = blocks[b.phys]
                if t and t[b.lin] == b then t[b.lin] = nil end
        end
        local function cache_put(b)
                local t = blocks[b.phys]
                if not t then
                        t = {}
                        blocks[b.phys] = t
                end
                t[b.lin] = b
        end

        local function page_dirty(pp)
                return ffi.cast(u32p, ffi.cast("uint8_t *", M.pages[0]) + pp * PAGE_SIZE + DIRTY_OFF)
        end

        -- Code dropped for writes to it, by physical address: translated
        -- again, it is tracked a byte at a time (CODEBLOCK_BYTE_MASK in the C
        -- dynarec), so writes next to it (a stack, data) leave it alone
        -- (the number of times, for SMC_INTERP)
        local dirtied = {}
        -- Code dropped this many times for writes to it is written to as
        -- often as it runs (Windows 95's display driver makes its blit
        -- loops on the fly, over and over): it is interpreted (the C
        -- instruction functions read it as it is now) for its next
        -- SMC_RUNS runs, rather than translated each time, which costs
        -- far more; then it is tried again. K6_SMC_INTERP=n sets the number
        -- of times (the tests use 1).
        local SMC_INTERP, SMC_RUNS = tonumber(os.getenv("K6_SMC_INTERP") or "") or 6, 2000

        local function flush_all()
                -- dead, for the exits linked to them (see chain())
                for _, t in pairs(blocks) do
                        for _, b in pairs(t) do b.dead = true end
                end
                for _, cp in pairs(code_pages) do
                        for _, e in ipairs(cp.blocks) do (e.block or e).dead = true end
                        cp.blocks = {}
                end
                blocks = {}
                code_pages = {}
                marked = {}
                dirtied = {}
        end

        -- The byte_dirty_mask word of the 64-byte region r of page pp (bit n:
        -- byte n of the region written), as two 32-bit words. The memory
        -- code marks it with dirty_mask, on every write that changes RAM.
        local page_t_p = ffi.typeof("page_t *")
        local function byte_dirty(pp, r)
                return ffi.cast(u32p, ffi.cast(page_t_p, M.pages[0])[pp].byte_dirty_mask + r)
        end

        -- Drop the blocks of physical page pp that overlap what was written:
        -- their regions (dirty_mask), or their bytes for the blocks tracked a
        -- byte at a time
        local function check_dirty(pp)
                local dm = page_dirty(pp)
                local dlo, dhi = dm[0], dm[1]
                if dlo == 0 and dhi == 0 then return end
                local cp = code_pages[pp]
                if cp then
                        local keep = {}
                        -- an entry is a block, or stands for one that runs on into this
                        -- page from the one before (e.block; e.dm, e.mlo: this page's)
                        for _, e in ipairs(cp.blocks) do
                                local b = e.block or e
                                local d = e.dm
                                if b.dead then
                                        -- dropped through its other page
                                elseif band(e.mlo, d[0]) ~= 0 or band(e.mhi, d[1]) ~= 0 then
                                        cache_del(b)
                                        b.dead = true
                                        dirtied[b.phys] = (dirtied[b.phys] or 0) + 1
                                        stats.killed = (stats.killed or 0) + 1
                                else
                                        keep[#keep + 1] = e
                                end
                        end
                        cp.blocks = keep
                        -- every write marks both masks, so the byte masks have
                        -- nothing more to say about the blocks left
                        for r in pairs(cp.bregions) do
                                local bd = byte_dirty(pp, r)
                                bd[0], bd[1] = 0, 0
                        end
                end
                dm[0], dm[1] = 0, 0
        end

        local function npages() return rshift((MEM_SIZE[0] + 384) * 1024, 12) end

        local function new_block(lin, eip, status, phys)
                local use32 = USE32[0]
                local stack32 = STACK32[0] ~= 0
                local pp = rshift(phys, 12)
                local tracked = pp < npages()
                if tracked then check_dirty(pp) end
                -- code dropped many times for writes to it: interpreted for a while
                if tracked and dirtied[phys] and dirtied[phys] >= SMC_INTERP then
                        local b = { interp = true, left = SMC_RUNS, lin = lin, eip = eip, cs = SCS.base, status = status, phys = phys }
                        cache_put(b)
                        stats.smc_interp = (stats.smc_interp or 0) + 1
                        return b
                end
                -- code dropped before for writes to it: only the 64-byte region it
                -- starts in, tracked a byte at a time
                local bytes = tracked and dirtied[phys] and band(rshift(phys, 6), 63)
                local dm = tracked and page_dirty(pp) or NO_DIRTY
                if bytes then
                        dm = byte_dirty(pp, bytes)
                        dm[0], dm[1] = 0, 0 -- writes before now do not matter
                        stats.bytes = (stats.bytes or 0) + 1
                end
                local t0 = STATS and os.clock()
                local fn, mlo, mhi, phys2, lin2, chunk = translate(lin, eip, use32, stack32, dm, bytes)
                if not fn and bytes then
                        -- its first instruction runs past the region: by regions then,
                        -- rather than interpreted from now on
                        bytes, dm = nil, page_dirty(pp)
                        stats.bytes = stats.bytes - 1
                        fn, mlo, mhi, phys2, lin2, chunk = translate(lin, eip, use32, stack32, dm, nil)
                end
                if STATS then
                        stats.ttime = stats.ttime + (os.clock() - t0)
                        stats.tnew = stats.tnew + 1
                        local k = format("%08x lin %08x cs %08x eip %08x st %02x", phys, lin, SCS.base, eip, status)
                        stats.tcount = stats.tcount or {}
                        stats.tcount[k] = (stats.tcount[k] or 0) + 1
                end
                if not fn then
                        -- code that cannot be translated (an instruction that runs on
                        -- into the next page, one the decoder does not know): it is
                        -- interpreted, and remembered so, rather than tried again
                        -- each time it runs
                        local b = { interp = true, lin = lin, eip = eip, cs = SCS.base, status = status, phys = phys }
                        cache_put(b)
                        return b
                end
                local b = { fn = fn, chunk = chunk, lin = lin, eip = eip, cs = SCS.base, status = status, phys = phys, mlo = mlo, mhi = mhi }
                if tracked then
                        local cp = code_pages[pp]
                        if not cp then
                                cp = { blocks = {}, bregions = {} } -- bregions: regions with blocks tracked by byte
                                code_pages[pp] = cp
                                stats.code_pages = (stats.code_pages or 0) + 1
                                ffi.cast("uint16_t *", ffi.cast("uint8_t *", M.pages[0]) + pp * PAGE_SIZE + EXT_OFF)[0] = 1
                                mem_flush_write_page(phys, lin)
                        end
                        cp.blocks[#cp.blocks + 1] = b
                        if bytes then cp.bregions[bytes] = true end
                end
                b.pp = tracked and pp or nil
                -- the page's dirty_mask, or the region's byte_dirty_mask, as two
                -- 32-bit words
                b.dm = tracked and dm or nil
                if phys2 then
                        -- code that runs on into the next page: its first region there
                        -- too, which writes before now do not concern (the code was
                        -- read after them)
                        local pp2 = rshift(phys2, 12)
                        check_dirty(pp2)
                        local cp2 = code_pages[pp2]
                        if not cp2 then
                                cp2 = { blocks = {}, bregions = {} }
                                code_pages[pp2] = cp2
                                stats.code_pages = (stats.code_pages or 0) + 1
                                ffi.cast("uint16_t *", ffi.cast("uint8_t *", M.pages[0]) + pp2 * PAGE_SIZE + EXT_OFF)[0] = 1
                        end
                        mem_flush_write_page(phys2, lin2)
                        b.pp2, b.dm2, b.phys2, b.lin2 = pp2, page_dirty(pp2), phys2, lin2
                        cp2.blocks[#cp2.blocks + 1] = { block = b, dm = b.dm2, mlo = 1, mhi = 0 }
                        stats.cross = (stats.cross or 0) + 1
                end
                cache_put(b)
                return b
        end

        -----------------------------------------------------------------
        -- Running

        -- Whether the instruction at linear address lin is a REP string
        -- instruction, from its bytes before it runs. Reads stay in the page
        -- (a 4-byte fetch that crosses it could fault).
        local function code_byte(a)
                local o = band(a, 4095)
                if o <= 4092 then return band(fetchl(a % TWO32), 0xff) end
                return band(rshift(fetchl((a - (o - 4092)) % TWO32), 8 * (o - 4092)), 0xff)
        end
        local function rep_string_at(lin)
                local rep = false
                for i = 0, 14 do
                        -- the rest is on the next page, which is not read before the
                        -- instruction runs: a REP prefix so far decides (whether it
                        -- stopped part way is then told by EIP staying on it)
                        if band(lin, 4095) + i > 4095 then return rep end
                        local b = code_byte(lin + i)
                        if b == 0xf2 or b == 0xf3 then
                                rep = true
                        elseif not (b == 0x66 or b == 0x67 or b == 0xf0 or SEG_PREFIX[b]) then
                                return rep and is_string_op(b)
                        end
                end
                return false
        end

        -- One block through the C instruction functions: exec_interpreter()
        -- in 386_dynarec.c. Used where the translated code cannot be: with
        -- the trap flag set, in an interrupt shadow, near the end of a page.
        local function interpret_block()
                local opcodes = X86.opcodes[0]
                local n, partial = 0, false
                CPU_BLOCK_END[0] = 0
                X86_WAS_RESET[0] = 0
                local page = rshift((SCS.base + PC[0]) % TWO32, 12)
                while true do
                        OLDPC[0] = PC[0]
                        OP32[0] = USE32[0]
                        S.ea_seg = SDS
                        SSEGS[0] = 0

                        local lin = (SCS.base + PC[0]) % TWO32
                        local fetchdat = fetchl(lin)
                        local rep = false
                        if ABRT[0] == 0 then
                                rep = rep_string_at(lin)
                                TRAP[0] = band(FL[0], T_FLAG)
                                PC[0] = PC[0] + 1
                                opcodes[band(bor(band(fetchdat, 0xff), OP32[0]), 0x3ff)](rshift(fetchdat, 8))
                        end
                        if rep and ABRT[0] == 0 and PC[0] == OLDPC[0] then
                                -- a partial pass of a REP: not counted (see the test hook)
                                partial = true
                        else
                                partial = false
                                n = n + 1
                        end

                        if CPU_BLOCK_END[0] ~= 0 then break end
                        -- a new page ends the block, but not in the shadow of STI: the
                        -- next instruction runs first, as in a translated block (which
                        -- the C core does not end at a page)
                        if rshift((SCS.base + PC[0]) % TWO32, 12) ~= page and END_AFTER[0] == 0 then break end
                        if ABRT[0] ~= 0 then break end
                        if SMI[0] ~= 0 then break end
                        if TRAP[0] ~= 0 then break end
                        if NMI[0] ~= 0 and NMI_ENABLE[0] ~= 0 and NMI_MASK[0] ~= 0 then break end
                        local after = END_AFTER[0]
                        if after ~= 0 then
                                END_AFTER[0] = after - 1
                                if after == 1 then break end
                        end
                end
                if TRAP[0] ~= 0 and ABRT[0] == 0 then
                        TRAP[0] = 0
                        OLDPC[0] = PC[0]
                        x86_int(1)
                end
                END_AFTER[0] = 0
                return n, partial
        end

        -- The translated block for EIP eip, if there is a valid one. Also
        -- returns whether the code fetch faulted (cpu_state.abrt set), and the
        -- linear address, CPU status and physical address, to make one.
        local function find_block(eip, from_chain)
                local lin = (SCS.base + eip) % TWO32
                local status = band(CUR_STATUS[0], 0xff)
                local phys
                if CR0[0] >= 0x80000000 then
                        phys = get_phys(lin)
                        if ABRT[0] ~= 0 then
                                OLDPC[0] = PC[0]
                                return nil, true
                        end
                else
                        phys = band(lin, RAMMASK[0]) % TWO32
                end
                local b = (not NOCACHE) and cache_get(phys, lin, eip, SCS.base, status) or nil
                if b and b.pp then
                        local dm = b.dm
                        if band(dm[0], b.mlo) ~= 0 or band(dm[1], b.mhi) ~= 0 then
                                -- writes to this block's code (only its own regions or
                                -- bytes count, as block->page_mask & *block->dirty_mask in
                                -- the C dynarec: the page may have data, a stack, written
                                -- all the time): the blocks they hit are dropped, by the
                                -- dispatcher (check_dirty() loops over the page's blocks,
                                -- and a loop LuaJIT gives up on, on the path of every
                                -- block, would keep them all from compiling)
                                if from_chain then return nil, false, true end
                                check_dirty(b.pp)
                        end
                        if b.dead then b = nil end
                end
                if b and b.pp2 then
                        -- code that runs on into the next page: written there, or that
                        -- page mapped elsewhere now (as phys_2 in exec_recompiler())
                        if band(b.dm2[0], 1) ~= 0 then
                                if from_chain then return nil, false, true end
                                check_dirty(b.pp2)
                                if b.dead then b = nil end
                        end
                        if b and get_phys_noabrt(b.lin2) ~= b.phys2 then
                                if from_chain then return nil, false end
                                b = nil
                        end
                end
                return b, false, lin, status, phys
        end

        -- K6_WATCH=cs:eip (hex): when an exception is raised at that address,
        -- log the registers, the segments, the instruction's bytes and the
        -- last blocks run (debugging a real system)
        local WATCH = os.getenv("K6_WATCH")
        local watch_cs, watch_eip, trail, trail_n = nil, nil, {}, 0
        if WATCH then
                local c, e = WATCH:match("^(%x+):(%x+)$")
                watch_cs, watch_eip = tonumber(c, 16), tonumber(e, 16)
        end
        local function trail_add(eip)
                trail_n = trail_n + 1
                trail[trail_n % 64] = format("%04x:%08x", SCS.seg, eip)
        end
        local function watch_log(abrt)
                if SCS.seg ~= watch_cs or OLDPC[0] ~= watch_eip then return end
                local out = { format("k6 watch: exception %d error %04x at %04x:%08x flags=%04x eflags=%04x CR0=%08x",
                        abrt, ABRT_ERROR[0], SCS.seg, OLDPC[0], FL[0], S.eflags, CR0[0]) }
                out[#out + 1] = format("  EAX=%08x ECX=%08x EDX=%08x EBX=%08x ESP=%08x EBP=%08x ESI=%08x EDI=%08x",
                        RI[0] % TWO32, RI[1] % TWO32, RI[2] % TWO32, RI[3] % TWO32, RI[4] % TWO32, RI[5] % TWO32, RI[6] % TWO32, RI[7] % TWO32)
                for i = 0, 5 do
                        local g = SEGP[i]
                        out[#out + 1] = format("  %s=%04x base=%08x limit=%08x low=%08x high=%08x access=%04x",
                                SEG_NAME[i], g.seg, g.base % TWO32, g.limit % TWO32, g.limit_low % TWO32, g.limit_high % TWO32, g.access)
                end
                local bytes = {}
                for i = 0, 15 do bytes[#bytes + 1] = format("%02x", code_byte((SCS.base + OLDPC[0] + i) % TWO32)) end
                out[#out + 1] = "  bytes: " .. concat(bytes, " ")
                local t = {}
                for i = trail_n - 63, trail_n do if i > 0 then t[#t + 1] = trail[i % 64] end end
                out[#out + 1] = "  last blocks: " .. concat(t, " ")
                pcem.log(concat(out, "\n") .. "\n")
        end

        -- A block that leaves for EIP eip goes straight on to the block
        -- there, if it is translated and valid and nothing has to happen in
        -- between (as the dispatcher would check: time left, no exception,
        -- SMI, NMI, interrupt, trap or interrupt shadow). The hot path then
        -- runs from block to block without coming back here, and LuaJIT
        -- compiles it as one trace.
        -- K6_STATS: where blocks went back to the dispatcher after a C
        -- instruction, and why
        fb_sites, fb_count = {}, {}
        E.FBX = function(site, status, ic, cc)
                local why
                if ABRT[0] ~= 0 then why = "exception"
                elseif X86_WAS_RESET[0] ~= 0 then why = "reset"
                elseif SMI[0] ~= 0 then why = "smi"
                elseif END_AFTER[0] ~= 0 then why = "shadow"
                elseif band(FL[0], T_FLAG) ~= 0 then why = "trap"
                else why = "nmi/smc" end
                local k = fb_sites[site] .. " " .. why
                fb_count[k] = (fb_count[k] or 0) + 1
                return ic, cc
        end

        -- K6_STATS: why chain() went back to the dispatcher
        local why = { time = 0, abrt = 0, irq = 0, other = 0, fault = 0, miss = 0, misses = {} }
        stats.why = why
        -- lk, k: the link slot of the exit (lk[k], see exit_to() in
        -- translate()): the block this exit went to last. It is run again
        -- without being looked up when find_block() would give it: the same
        -- EIP, CS base and CPU status (so the same linear address), not
        -- dropped, its code not written, and the linear address mapped to
        -- the same physical one: by the same readlookup2 entry with paging
        -- on (which is what get_phys() reads; with none there, the lookup
        -- is made), or the same RAM mask (A20) with it off. Code that runs
        -- on into the next page is always looked up.
        local LINK = not NOCACHE and not watch_cs and MAX_INS > 1
        local chain_rl -- readlookup2 (made after the plugin starts: read on the first lookup)
        local function chain(eip, ic, cc, lk, k)
                if CYC[0] - cc <= 0 then
                        if STATS then why.time = why.time + 1 end
                        return ic, cc
                end
                if ABRT[0] ~= 0 or SMI[0] ~= 0 or END_AFTER[0] ~= 0 then
                        if STATS then why.abrt = why.abrt + 1 end
                        return ic, cc
                end
                local f = FL[0]
                if band(f, I_FLAG) ~= 0 and PIC_INTPENDING[0] ~= 0 then
                        if STATS then why.irq = why.irq + 1 end
                        return ic, cc
                end
                if band(f, T_FLAG) ~= 0 or (NMI[0] ~= 0 and NMI_ENABLE[0] ~= 0 and NMI_MASK[0] ~= 0) then
                        if STATS then why.other = why.other + 1 end
                        return ic, cc
                end
                if watch_cs then trail_add(eip) end
                if lk then
                        local b = lk[k]
                        if b and b.eip == eip and b.cs == SCS.base and b.status == band(CUR_STATUS[0], 0xff) and not b.dead then
                                local ok
                                if CR0[0] >= 0x80000000 then
                                        ok = b.rl and chain_rl[b.lpage] == b.rl
                                else
                                        ok = b.rmask == RAMMASK[0]
                                end
                                if ok and b.pp then
                                        local dm = b.dm
                                        if band(dm[0], b.mlo) ~= 0 or band(dm[1], b.mhi) ~= 0 then ok = false end
                                end
                                if ok then return b.fn(ic, cc) end
                        end
                end
                local b, fault, written = find_block(eip, true)
                if fault then -- the fetch faulted: an instruction started
                        if STATS then why.fault = why.fault + 1 end
                        return ic + 1, cc
                end
                if not b or b.interp then
                        if STATS then
                                why.miss = why.miss + 1
                                -- where, and whether there is no block, one only interpreted,
                                -- or one with its code written
                                local m = why.misses[eip]
                                if not m then
                                        m = { n = 0, seg = SCS.seg, kind = b and "interp" or (written == true and "written" or "none") }
                                        why.misses[eip] = m
                                end
                                m.n = m.n + 1
                        end
                        return ic, cc
                end
                if lk and LINK and not b.pp2 then
                        -- link the exit to it, with how its address maps now
                        chain_rl = M.readlookup2[0]
                        if CR0[0] >= 0x80000000 then
                                local pg = rshift(b.lin, 12)
                                local p = chain_rl[pg]
                                b.lpage, b.rl, b.rmask = pg, (p ~= NOPAGE) and p or nil, nil
                        else
                                b.rl, b.rmask = nil, RAMMASK[0]
                        end
                        lk[k] = b
                end
                return b.fn(ic, cc)
        end
        if MAX_INS > 1 then
                E.CHAIN = chain
        else
                E.CHAIN = function(eip, ic, cc, lk, k) return ic, cc end -- one instruction per block, for the tests
        end

        local function run_block()
                stats.dispatch = stats.dispatch + 1
                if band(FL[0], T_FLAG) ~= 0 or END_AFTER[0] ~= 0 then
                        stats.interp = stats.interp + 1
                        return interpret_block()
                end
                -- an exception is already pending (delivering an interrupt after
                -- the last block faulted): nothing runs, the dispatcher delivers it,
                -- as exec_recompiler() does (counted as the interpreter counts it)
                if ABRT[0] ~= 0 then
                        OLDPC[0] = PC[0]
                        return 1
                end
                local eip = PC[0]
                if watch_cs then trail_add(eip) end
                local b, fault, lin, status, phys = find_block(eip)
                -- the fetch faulted: an instruction started, as the interpreter counts it
                if fault then return 1 end
                if not b then
                        -- As exec_recompiler() does: code seen for the first time is
                        -- only marked and runs through the C instruction functions;
                        -- it is translated when it runs again. Much code runs once
                        -- (a boot), and a translation costs far more than that.
                        local m = marked[phys]
                        if not (m and m.cs == SCS.base and m.status == status and m.lin == lin and m.eip == eip) then
                                if m then
                                        m.cs, m.status, m.lin, m.eip = SCS.base, status, lin, eip
                                else
                                        marked[phys] = { cs = SCS.base, status = status, lin = lin, eip = eip }
                                end
                                stats.interp = stats.interp + 1
                                return interpret_block()
                        end
                        b = new_block(lin, eip, status, phys)
                end
                if b.interp then
                        stats.interp = stats.interp + 1
                        if b.left then
                                -- code written as often as it runs (SMC_INTERP): after a
                                -- while, translated again (dropped twice more and it is
                                -- interpreted again)
                                b.left = b.left - 1
                                if b.left <= 0 then
                                        cache_del(b)
                                        dirtied[b.phys] = SMC_INTERP - 2
                                end
                        end
                        return interpret_block()
                end
                CPU_BLOCK_END[0] = 0
                X86_WAS_RESET[0] = 0
                local ic, cc, partial = b.fn(0, 0)
                CYC[0] = CYC[0] - cc
                if END_AFTER[0] ~= 0 and ABRT[0] == 0 then
                        -- an instruction that holds off interrupts (MOV SS, POP SS,
                        -- STI): the next one runs before anything else, as the
                        -- interpreter would run it
                        local n2, p2 = interpret_block()
                        return ic + n2, p2
                end
                return ic, partial
        end

        -- Exceptions, SMI, NMI and interrupts after a block, as in
        -- exec386_dynarec().
        local function after_block()
                if ABRT[0] ~= 0 then
                        flags_rebuild()
                        local abrt = band(ABRT[0], ABRT_MASK)
                        if watch_cs then watch_log(abrt) end
                        ABRT[0] = 0
                        x86_doabrt(abrt)
                        if ABRT[0] ~= 0 then
                                ABRT[0] = 0
                                PC[0] = OLDPC[0]
                                pcem.log("Double fault")
                                pmodeint(8, 0)
                                if ABRT[0] ~= 0 then
                                        ABRT[0] = 0
                                        softresetx86()
                                        cpu_set_edx()
                                        pcem.log("Triple fault - reset")
                                end
                        end
                end

                if SMI[0] ~= 0 then
                        SMI[0] = 0
                        x86_smi_enter()
                elseif NMI[0] ~= 0 and NMI_ENABLE[0] ~= 0 and NMI_MASK[0] ~= 0 then
                        OLDPC[0] = PC[0]
                        x86_int(2)
                        NMI_ENABLE[0] = 0
                        if NMI_AUTO_CLEAR[0] ~= 0 then
                                NMI_AUTO_CLEAR[0] = 0
                                NMI[0] = 0
                        end
                elseif band(FL[0], I_FLAG) ~= 0 and PIC_INTPENDING[0] ~= 0 then
                        local vector = picinterrupt()
                        if vector ~= 0xff then
                                OLDPC[0] = PC[0]
                                x86_int(vector)
                        end
                end
        end

        local cycles_main = 0

        local PROF, prof_calls = os.getenv("K6_PROF"), 0
        local exec_calls = 0
        local PROF_TRIGGER, trig_calls, trig_left, trig_v = os.getenv("K6_PROF_TRIGGER"), 0, 0, false
        local JITV_FROM, jitv_calls = tonumber(os.getenv("K6_JITV_FROM") or ""), 0
        local core_fns -- set below
        local jit_calls = 0
        local function reenable_jit(all)
                for _, f in pairs(core_fns) do jit.on(f) end
                if all then
                        for _, t in pairs(blocks) do
                                for _, b in pairs(t) do
                                        if b.chunk then jit.on(b.chunk, true) end
                                end
                        end
                        for c in pairs(helper_chunks) do jit.on(c, true) end
                end
        end
        local function exec(cycs)
                if PROF then
                        -- K6_PROF=<jit.p mode>: profiles exec calls K6_PROF_FROM (0) to +K6_PROF_N (80)
                        prof_calls = prof_calls + 1
                        local from = tonumber(os.getenv("K6_PROF_FROM") or "0")
                        if prof_calls == from + 1 then require("jit.p").start(PROF, os.getenv("K6_PROF_OUT")) end
                        if prof_calls == from + 1 + tonumber(os.getenv("K6_PROF_N") or "80") then require("jit.p").stop() end
                end
                if PROF_TRIGGER then
                        -- K6_PROF_TRIGGER=<file>: when the file appears (looked for every
                        -- 50 exec calls), profiles the next K6_PROF_N (80) exec calls
                        -- with the jit.p mode written in it (or "F") to K6_PROF_OUT,
                        -- or, if it says "v", logs traces (jit.v) to K6_JITV_OUT; then
                        -- deletes it: a profile of a running system, on demand
                        trig_calls = trig_calls + 1
                        if trig_left > 0 then
                                trig_left = trig_left - 1
                                if trig_left == 0 then
                                        if trig_v then require("jit.v").off() else require("jit.p").stop() end
                                        os.remove(PROF_TRIGGER)
                                end
                        elseif trig_calls % 50 == 0 then
                                local f = io.open(PROF_TRIGGER)
                                if f then
                                        local mode = f:read("*l")
                                        f:close()
                                        if not mode or mode == "" then mode = "F" end
                                        trig_left = tonumber(os.getenv("K6_PROF_N") or "80")
                                        trig_v = mode == "v"
                                        if trig_v then require("jit.v").start(os.getenv("K6_JITV_OUT"))
                                        else require("jit.p").start(mode, os.getenv("K6_PROF_OUT")) end
                                end
                        end
                end
                if JITV_FROM then
                        -- K6_JITV_FROM=n: jit.v (traces made and aborted) for exec calls n
                        -- to n + K6_JITV_N (20), to K6_JITV_OUT
                        jitv_calls = jitv_calls + 1
                        if jitv_calls == JITV_FROM + 1 then require("jit.v").start(os.getenv("K6_JITV_OUT")) end
                        if jitv_calls == JITV_FROM + 1 + tonumber(os.getenv("K6_JITV_N") or "20") then require("jit.v").off() end
                end
                if STATS then
                        exec_calls = exec_calls + 1
                        if exec_calls % 50 == 0 then
                                -- per 50 slices (500 ms of emulated time): real time taken,
                                -- instructions per real second, translations and their time
                                local now = os.clock()
                                local dt = now - (stats.clock or now)
                                local dins = (INS[0] - (stats.ins or INS[0])) % TWO32
                                stats.clock, stats.ins = now, INS[0]
                                pcem.log(format("k6: %.2fs real for 0.5s (%d%%), %.1f MIPS; %d new blocks in %.2fs; %d trace flushes; %d blocks, %d native, %d fallback; %d dispatches, %d interpreted; at %04x:%08x CR0=%08x",
                                        dt, dt > 0 and 50 / dt or 0, dt > 0 and dins / dt / 1e6 or 0, stats.tnew, stats.ttime, stats.flush,
                                        stats.blocks, stats.native, stats.fallback, stats.dispatch, stats.interp, SCS.seg, PC[0], CR0[0]))
                                local w = stats.why
                                pcem.log(format("k6:   back to the dispatcher from chain(): %d time, %d exception/SMI/shadow, %d interrupt pending, %d trap/NMI, %d fault, %d no block; the rest from the blocks themselves",
                                        w.time, w.abrt, w.irq, w.other, w.fault, w.miss))
                                w.time, w.abrt, w.irq, w.other, w.fault, w.miss = 0, 0, 0, 0, 0, 0
                                do
                                        local mt = {}
                                        for eip, m in pairs(w.misses) do mt[#mt + 1] = { format("%04x:%08x %s", m.seg, eip, m.kind), m.n } end
                                        table.sort(mt, function(a, b) return a[2] > b[2] end)
                                        local t = {}
                                        for i = 1, math.min(6, #mt) do t[i] = format("%s x%d", mt[i][1], mt[i][2]) end
                                        if #t > 0 then pcem.log("k6:   no block at: " .. table.concat(t, "; ")) end
                                        w.misses = {}
                                end
                                local top = {}
                                for k, n in pairs(fb_count) do top[#top + 1] = { k, n } end
                                table.sort(top, function(a, b) return a[2] > b[2] end)
                                local t = {}
                                for i = 1, math.min(6, #top) do t[i] = format("%s x%d", top[i][1], top[i][2]) end
                                if #t > 0 then pcem.log("k6:   after C instructions: " .. table.concat(t, "; ")) end
                                fb_count = {}
                                do
                                        -- the blocks' functions as LuaJIT has them: compiled
                                        -- (JFUNCF), given up on (IFUNCF) or not yet (FUNCF)
                                        local ju, bcn = require("jit.util"), require("jit.vmdef").bcnames
                                        local nb = {}
                                        for _, t in pairs(blocks) do
                                                for _, b in pairs(t) do
                                                        if b.fn then
                                                                local ins = ju.funcbc(b.fn, 0)
                                                                local op = ins and bcn:sub(band(ins, 0xff) * 6 + 1, band(ins, 0xff) * 6 + 6):gsub(" ", "") or "?"
                                                                nb[op] = (nb[op] or 0) + 1
                                                        end
                                                end
                                        end
                                        local t = {}
                                        for k, n in pairs(nb) do t[#t + 1] = k .. " " .. n end
                                        pcem.log("k6:   block functions: " .. concat(t, ", "))
                                        -- the dispatcher's own functions: their entry, and any
                                        -- loop LuaJIT gave up on (I...) or compiled (J...)
                                        t = {}
                                        for name, f in pairs(stats.core_fns or {}) do
                                                local marks = {}
                                                for pc = 0, 100000 do
                                                        local ins = ju.funcbc(f, pc)
                                                        if not ins then break end
                                                        local op = bcn:sub(band(ins, 0xff) * 6 + 1, band(ins, 0xff) * 6 + 6):gsub(" ", "")
                                                        if pc == 0 or op:match("^[IJ]LOOP") or op:match("^[IJ]FORL") or op:match("^[IJ]ITERL") then
                                                                marks[#marks + 1] = (pc == 0 and "" or pc .. ":") .. op
                                                        end
                                                end
                                                t[#t + 1] = name .. "=" .. concat(marks, "/")
                                        end
                                        pcem.log("k6:   core functions: " .. concat(t, " ") .. "\n")
                                end
                                pcem.log(format("k6:   %d blocks dropped for writes to their code, %d code pages, %d translated a byte at a time, %d interpreted for writes to them", stats.killed or 0, stats.code_pages or 0, stats.bytes or 0, stats.smc_interp or 0))
                                stats.killed, stats.bytes, stats.smc_interp = 0, 0, 0
                                if stats.tcount then
                                        local top = {}
                                        for k, n in pairs(stats.tcount) do if n > 1 then top[#top + 1] = { k, n } end end
                                        table.sort(top, function(a, b) return a[2] > b[2] end)
                                        local t = {}
                                        for i = 1, math.min(5, #top) do t[i] = format("%s x%d", top[i][1], top[i][2]) end
                                        if #t > 0 then pcem.log("k6:   translated again: " .. table.concat(t, "; ")) end
                                        stats.tcount = {}
                                end
                                stats.dispatch, stats.interp, stats.tnew, stats.ttime = 0, 0, 0, 0
                        end
                end
                -- LuaJIT gives up for good on code it fails to compile a few
                -- times (blacklisting), and then aborts every trace that goes
                -- through it: with chain() or the loop below given up on, no
                -- block is compiled any more, and the core runs some 10 times
                -- slower. jit.on() takes a function off that list: the
                -- dispatcher's functions every 100 calls (1 s of emulated
                -- time), the blocks and helpers every 1000.
                jit_calls = jit_calls + 1
                if jit_calls % 100 == 0 then reenable_jit(jit_calls % 1000 == 0) end
                local cyc_period = math.floor(cycs / 2000) -- 5 us
                local hook = TEST_HOOK[0]
                if hook == nil then hook = false end

                cycles_main = cycles_main + cycs
                while cycles_main > 0 do
                        CYC[0] = CYC[0] + cyc_period
                        local cycles_start = CYC[0]

                        while CYC[0] > 0 do
                                local oldcyc = CYC[0]
                                if X86_WAS_RESET[0] ~= 0 then flush_all() end
                                local n, partial = run_block()
                                INS[0] = INS[0] + n
                                INSC[0] = INSC[0] + n
                                if X86_WAS_RESET[0] ~= 0 then flush_all() end
                                after_block()
                                local lo = TSCW[0] + (oldcyc - CYC[0])
                                if lo >= TWO32 then
                                        TSCW[1] = TSCW[1] + 1
                                        lo = lo - TWO32
                                elseif lo < 0 then
                                        TSCW[1] = TSCW[1] - 1
                                        lo = lo + TWO32
                                end
                                TSCW[0] = lo
                                if hook then hook(n, partial and 1 or 0) end
                        end

                        -- TIMER_VAL_LESS_THAN_VAL(timer_target, (uint32_t)tsc)
                        if tobit(TIMER_TARGET[0] - TSCW[0]) <= 0 then timer_process() end
                        cycles_main = cycles_main - (cycles_start - CYC[0])
                end
        end

        core_fns = { chain = chain, find_block = find_block, cache_get = cache_get, run_block = run_block,
                interpret_block = interpret_block, after_block = after_block, exec = exec, check_dirty = check_dirty }
        stats.core_fns = core_fns
        return { exec = exec, stats = stats }
end

return {
        name = "k6",
        kind = "cpu",
        api = 1,
        enabled = ENABLED, -- see the top of the file
        description = "AMD K6-2 and K6-2+ CPU core (Lua port of PCem's 386 dynamic recompiler)",
        -- the K6-2 runs on the same C core as the K6-2+ (cpu_set() sets them up alike)
        implements = { "K6-2", "K6-2+" },
        init = init,
}
