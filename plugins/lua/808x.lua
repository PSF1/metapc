--[[
  808x.lua - Intel 8088/8086 CPU core for MetaPC, as a Lua component plugin.

  Lua port of src/cpu/808x.c, the 8088/8086 core of PCem.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors
    Contributors to src/cpu/808x.c: Michael J. Manley, Josep Maria Antolín Segura.

  Lua port and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  How it works

  This file is a CPU plugin (kind "cpu", see src/lua/lua-cpu.c): it runs the
  8088 and 8086 instead of the C core. Its init() gets the plugin API, binds
  the machine part (memory, ports, interrupts, clock) and the x86 part (the
  CPU state and the 808x C core's internals), and returns the function MetaPC
  calls instead of execx86(cycles). The core reads and writes the C state
  directly through the LuaJIT FFI, so it shares the registers, the prefetch
  queue and the timing counters with the C core.

  The aim is to behave exactly like the C core, cycle for cycle, including its
  known oddities (they are marked "as in 808x.c"); tests/cpu808x checks this.
  To change the behaviour, change both cores and regenerate the test hashes.

  To try changes, copy this file to the "lua" folder of your plugin path
  (~/.pcem/plugins/lua); a plugin there replaces the one that ships with
  MetaPC.
]]

-- ENABLED: whether MetaPC uses this plugin. true: the 8088 and 8086 run on
-- this Lua core. false: the plugin is left out and they run on the C core
-- (src/cpu/808x.c), as before there were plugins. Change it and restart
-- MetaPC; nothing else needs to change.
local ENABLED = true

local ffi = require("ffi")
local bit = require("bit")

local band, bor, bxor, bnot = bit.band, bit.bor, bit.bxor, bit.bnot
local lshift, rshift, arshift, tobit = bit.lshift, bit.rshift, bit.arshift, bit.tobit
local floor, ceil = math.floor, math.ceil

-- Flags
local C_FLAG, P_FLAG, A_FLAG, Z_FLAG = 0x0001, 0x0004, 0x0010, 0x0040
local N_FLAG, T_FLAG, I_FLAG, D_FLAG, V_FLAG = 0x0080, 0x0100, 0x0200, 0x0400, 0x0800
local NOT_CVA = bnot(bor(C_FLAG, V_FLAG, A_FLAG))
local NOT_IT = bnot(bor(I_FLAG, T_FLAG))

local function sx8(v)
        if v >= 0x80 then return v - 0x100 end
        return v
end
local function sx16(v)
        if v >= 0x8000 then return v - 0x10000 end
        return v
end
-- C integer division and remainder (truncating towards zero)
local function cdiv(a, b)
        local q = a / b
        if q >= 0 then return floor(q) end
        return ceil(q)
end
local function u32(v) return v % 4294967296 end

-- Parity/zero/sign table, as built by makeznptable(). The 16-bit version
-- takes the parity of the low byte only, as the 8086 does.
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

-- ModR/M addressing: base and index registers (BX=3 BP=5 SI=6 DI=7) and the
-- default segment for each r/m value.
local ea_base = { [0] = 3, 3, 5, 5, 6, 7, 5, 3 }
local ea_index = { [0] = 6, 7, 6, 7 }
local ea_ss = { [2] = true, [3] = true, [6] = true }
local slowrm = { [0] = 0, 1, 1, 0 }

-- Pointer to one field of a C structure, so hot code reads it as P[0]
local function field(s, ctype, name, ftype)
        return ffi.cast(ftype .. " *", ffi.cast("uint8_t *", s) + ffi.offsetof(ctype, name))
end

local function init(api)
        local M = pcem.bind(api.machine)   -- memory, ports, interrupts, clock
        local X86 = pcem.bind(api.x86)     -- the CPU state shared with the C cores
        local S = X86.cpu
        local X = X86.x808x        -- internal state shared with 808x.c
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
        local EASEG, RMDAT, OLDSS = X86.easeg, X86.rmdat, X86.oldss
        local IS8086, HASFPU = X86.is8086, X86.hasfpu
        local NMI, NMI_ENABLE, NMI_MASK = M.nmi, M.nmi_enable, M.nmi_mask
        local INS, INSC = M.ins, M.insc
        local PIC = M.pic
        local TSC, XT_MULTI, TIMER_TARGET = M.tsc, M.xt_cpu_multi, M.timer_target
        local RL, WL = M.readlookup2, M.writelookup2

        local readmembl, writemembl = M.readmembl, M.writemembl
        local readmemwl, writememwl = M.readmemwl, M.writememwl
        local inb, outb = M.inb, M.outb
        local loadseg, loadcs = X86.loadseg, X86.loadcs
        local picinterrupt, timer_process, fpu_op = M.picinterrupt, M.timer_process, X86.fpu_op_808x

        local u16p = ffi.typeof("uint16_t *")
        local int64 = ffi.typeof("int64_t")
        local NO_PAGE = ffi.cast("uint8_t *", ffi.cast("intptr_t", -1))
        local TWO32 = 4294967296ULL -- 64-bit arithmetic, not bit ops, so any LuaJIT 2.x will do

        -- Per-slice copies of settings that only change between slices
        local is8086, hasfpu = 0, 0
        -- Per-instruction state (kept in C as well where C code reads it)
        local tempc = 0
        local rmdat, cpu_mod, cpu_rm, cpu_reg = 0, 0, 0, 0

        local function cyc(n) CYC[0] = CYC[0] - n end

        local function setflag(mask, on)
                if on then FL[0] = bor(FL[0], mask) else FL[0] = band(FL[0], bnot(mask)) end
        end

        ---------------------------------------------------------------------
        -- Memory, with the bus cycle bookkeeping of 808x.c
        ---------------------------------------------------------------------

        local function readmembf(a)
                local p = RL[0][rshift(a, 12)]
                if p == NO_PAGE then return readmembl(a) end
                return p[a]
        end

        local function readmemb(a)
                if a ~= SCS.base + PC[0] then X.memcycs = X.memcycs + 4 end
                return readmembf(a)
        end

        local function readmemw(s, a)
                a = band(a, 0xffff)
                if a ~= SCS.base + PC[0] then X.memcycs = X.memcycs + (is8086 ~= 0 and 4 or 8) end
                local sa = s + a
                local p = RL[0][rshift(sa, 12)]
                if p == NO_PAGE or s == 0xffffffff then return readmemwl(sa) end
                return ffi.cast(u16p, p + sa)[0]
        end

        local function writememb(a, v)
                X.memcycs = X.memcycs + 4
                v = band(v, 0xff)
                local p = WL[0][rshift(a, 12)]
                if p == NO_PAGE then writemembl(a, v) else p[a] = v end
        end

        local function writememw(s, a, v)
                X.memcycs = X.memcycs + (is8086 ~= 0 and 4 or 8)
                v = band(v, 0xffff)
                local sa = s + a
                local p = WL[0][rshift(sa, 12)]
                if p == NO_PAGE or s == 0xffffffff then writememwl(sa, v) else ffi.cast(u16p, p + sa)[0] = v end
        end

        ---------------------------------------------------------------------
        -- Prefetch queue
        ---------------------------------------------------------------------

        local function FETCH()
                local temp
                if X.prefetchw == 0 then
                        local d = 4 - band(X.fetchcycles, 3)
                        CYC[0] = CYC[0] - d
                        X.fetchclocks = X.fetchclocks + d
                        X.fetchcycles = 4
                        temp = readmembf(SCS.base + PC[0])
                        local pc = PC[0] + 1
                        PC[0] = pc
                        X.prefetchpc = band(pc, 0xffff)
                        if is8086 ~= 0 and band(pc, 1) ~= 0 then
                                X.prefetchqueue[0] = readmembf(SCS.base + pc)
                                X.prefetchpc = band(X.prefetchpc + 1, 0xffff)
                                X.prefetchw = X.prefetchw + 1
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
                        PC[0] = PC[0] + 1
                end
                return temp
        end

        -- One bus cycle's worth of prefetching (a byte, or a word on the 8086).
        local function prefetch_fill()
                if is8086 ~= 0 and band(X.prefetchpc, 1) == 0 then
                        X.prefetchqueue[X.prefetchw] = readmembf(SCS.base + X.prefetchpc)
                        X.prefetchpc = band(X.prefetchpc + 1, 0xffff)
                        X.prefetchw = X.prefetchw + 1
                end
                if X.prefetchw < 6 then
                        X.prefetchqueue[X.prefetchw] = readmembf(SCS.base + X.prefetchpc)
                        X.prefetchpc = band(X.prefetchpc + 1, 0xffff)
                        X.prefetchw = X.prefetchw + 1
                end
        end

        -- 808x.c loops "while (d > 3 && prefetchw < limit)". Every pass adds
        -- at least one byte to a queue of at most 6, so the loop is written out
        -- six times: LuaJIT compiles straight code far better than a short
        -- inner loop with a varying trip count.
        local function FETCHADD(c)
                if c < 0 then return end
                if X.prefetchw > (is8086 ~= 0 and 4 or 3) then return end
                local d = c + band(X.fetchcycles, 3)
                local limit = is8086 ~= 0 and 6 or 4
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

        local function fetcheal()
                if cpu_mod == 0 and cpu_rm == 6 then
                        EA[0] = getword()
                        EASEG[0] = SDS.base
                        FETCHADD(6)
                        return
                end
                local ea
                if cpu_mod == 0 then
                        ea = 0
                        FETCHADD(band(cpu_rm, 4) ~= 0 and 5 or 7 + slowrm[cpu_rm])
                else
                        if cpu_mod == 1 then
                                ea = FETCH()
                                if ea >= 0x80 then ea = ea + 0xff00 end
                        else
                                ea = getword()
                        end
                        FETCHADD(band(cpu_rm, 4) ~= 0 and 9 or 11 + slowrm[cpu_rm])
                end
                ea = ea + R[ea_base[cpu_rm]].w
                local index = ea_index[cpu_rm]
                if index then ea = ea + R[index].w end
                EASEG[0] = ea_ss[cpu_rm] and SSS.base or SDS.base
                EA[0] = band(ea, 0xffff)
        end

        local function fetchea()
                rmdat = FETCH()
                cpu_reg = band(rshift(rmdat, 3), 7)
                cpu_mod = rshift(rmdat, 6)
                cpu_rm = band(rmdat, 7)
                RMDAT[0] = rmdat
                RMR[0] = cpu_rm
                RMR[1] = cpu_mod
                RMR[2] = cpu_reg
                if cpu_mod ~= 3 then fetcheal() end
        end

        local function geteab()
                if cpu_mod == 3 then return getr8(cpu_rm) end
                return readmemb(EASEG[0] + EA[0])
        end
        local function geteaw()
                if cpu_mod == 3 then return R[cpu_rm].w end
                return readmemw(EASEG[0], EA[0])
        end
        local function seteab(v)
                if cpu_mod == 3 then setr8(cpu_rm, v) else writememb(EASEG[0] + EA[0], v) end
        end
        local function seteaw(v)
                if cpu_mod == 3 then R[cpu_rm].w = band(v, 0xffff) else writememw(EASEG[0], EA[0], v) end
        end

        ---------------------------------------------------------------------
        -- Flags
        ---------------------------------------------------------------------

        local function setznp8(v) FL[0] = bor(band(FL[0], bnot(0xc4)), znp8[v]) end
        local function setznp16(v) FL[0] = bor(band(FL[0], bnot(0xc4)), znp16[v]) end

        local function add_flags8(a, b, c, keep)
                local f = bor(band(FL[0], keep), znp8[band(c, 0xff)])
                if keep == bnot(0x8d5) and band(c, 0x100) ~= 0 then f = bor(f, C_FLAG) end
                if band(bxor(a, b), 0x80) == 0 and band(bxor(a, c), 0x80) ~= 0 then f = bor(f, V_FLAG) end
                if band(band(a, 0xf) + band(b, 0xf), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
        end
        local KEEP_C, KEEP_NC = bnot(0x8d5), bnot(0x8d4)
        local function setadd8(a, b) add_flags8(a, b, a + b, KEEP_C) end
        local function setadd8nc(a, b) add_flags8(a, b, a + b, KEEP_NC) end
        local function setadc8(a, b) add_flags8(a, b, a + b + tempc, KEEP_C) end

        local function add_flags16(a, b, c, keep)
                local f = bor(band(FL[0], keep), znp16[band(c, 0xffff)])
                if keep == KEEP_C and band(c, 0x10000) ~= 0 then f = bor(f, C_FLAG) end
                if band(bxor(a, b), 0x8000) == 0 and band(bxor(a, c), 0x8000) ~= 0 then f = bor(f, V_FLAG) end
                if band(band(a, 0xf) + band(b, 0xf), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
        end
        local function setadd16(a, b) add_flags16(a, b, a + b, KEEP_C) end
        local function setadd16nc(a, b) add_flags16(a, b, a + b, KEEP_NC) end
        local function setadc16(a, b) add_flags16(a, b, a + b + tempc, KEEP_C) end

        local function sub_flags8(a, b, c, keep)
                c = band(c, 0xffff)
                local f = bor(band(FL[0], keep), znp8[band(c, 0xff)])
                if keep == KEEP_C and band(c, 0x100) ~= 0 then f = bor(f, C_FLAG) end
                if band(band(bxor(a, b), bxor(a, c)), 0x80) ~= 0 then f = bor(f, V_FLAG) end
                if band(band(a, 0xf) - band(b, 0xf), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
        end
        local function setsub8(a, b) sub_flags8(a, b, a - b, KEEP_C) end
        local function setsub8nc(a, b) sub_flags8(a, b, a - b, KEEP_NC) end
        local function setsbc8(a, b) sub_flags8(a, b, a - (b + tempc), KEEP_C) end

        local function sub_flags16(a, b, c, keep)
                local f = bor(band(FL[0], keep), znp16[band(c, 0xffff)])
                if keep == KEEP_C and band(c, 0x10000) ~= 0 then f = bor(f, C_FLAG) end
                if band(band(bxor(a, b), bxor(a, c)), 0x8000) ~= 0 then f = bor(f, V_FLAG) end
                if band(band(a, 0xf) - band(b, 0xf), 0x10) ~= 0 then f = bor(f, A_FLAG) end
                FL[0] = f
        end
        local function setsub16(a, b) sub_flags16(a, b, a - b, KEEP_C) end
        local function setsub16nc(a, b) sub_flags16(a, b, a - b, KEEP_NC) end
        local function setsbc16(a, b) sub_flags16(a, b, a - (b + tempc), KEEP_C) end

        -- The eight ALU operations of opcodes 00-3F and 80-83. They set the
        -- flags and return the result, or nil for CMP.
        local function logic8(r)
                setznp8(r)
                FL[0] = band(FL[0], NOT_CVA)
                return r
        end
        local function logic16(r)
                setznp16(r)
                FL[0] = band(FL[0], NOT_CVA)
                return r
        end
        local alu8 = {
                [0] = function(a, b) setadd8(a, b) return band(a + b, 0xff) end,
                function(a, b) return logic8(bor(a, b)) end,
                function(a, b) setadc8(a, b) return band(a + b + tempc, 0xff) end,
                function(a, b) setsbc8(a, b) return band(a - (b + tempc), 0xff) end,
                function(a, b) return logic8(band(a, b)) end,
                function(a, b) setsub8(a, b) return band(a - b, 0xff) end,
                function(a, b) return logic8(bxor(a, b)) end,
                function(a, b) setsub8(a, b) return nil end,
        }
        local alu16 = {
                [0] = function(a, b) setadd16(a, b) return band(a + b, 0xffff) end,
                function(a, b) return logic16(bor(a, b)) end,
                function(a, b) setadc16(a, b) return band(a + b + tempc, 0xffff) end,
                function(a, b) setsbc16(a, b) return band(a - (b + tempc), 0xffff) end,
                function(a, b) return logic16(band(a, b)) end,
                function(a, b) setsub16(a, b) return band(a - b, 0xffff) end,
                function(a, b) return logic16(bxor(a, b)) end,
                function(a, b) setsub16(a, b) return nil end,
        }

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

        local function irqtest()
                return band(FL[0], I_FLAG) ~= 0 and band(PIC.pend, bnot(PIC.mask)) ~= 0 and X.noint == 0
        end

        local function restore_ss()
                if SSEGS[0] ~= 0 then SSS.base = OLDSS[0] end
        end

        local function push16(v)
                writememw(SSS.base, band(R[4].w - 2, 0xffff), v)
                R[4].w = band(R[4].w - 2, 0xffff)
        end

        -- Flags, CS and IP, as every interrupt and exception pushes them.
        local function push_frame()
                local sp = R[4].w
                writememw(SSS.base, band(sp - 2, 0xffff), bor(FL[0], 0xf000))
                writememw(SSS.base, band(sp - 4, 0xffff), SCS.seg)
                writememw(SSS.base, band(sp - 6, 0xffff), PC[0])
                R[4].w = band(sp - 6, 0xffff)
        end

        local function interrupt(vector)
                push_frame()
                FL[0] = band(FL[0], NOT_IT)
                PC[0] = readmemw(0, vector * 4)
                loadcs(readmemw(0, vector * 4 + 2))
                FETCHCLEAR()
        end

        local function jump_rel(offset)
                PC[0] = u32(PC[0] + offset)
        end

        local function step(n)
                if band(FL[0], D_FLAG) ~= 0 then return -n end
                return n
        end

        ---------------------------------------------------------------------
        -- REP prefixes
        ---------------------------------------------------------------------

        local function zf() return band(FL[0], Z_FLAG) ~= 0 and 1 or 0 end

        -- The REP string instructions that leave and re-enter for each element.
        local function rep_again(cond, ipc)
                if cond then
                        X.firstrepcycle = 0
                        PC[0] = ipc
                        if SSEGS[0] ~= 0 then SSEGS[0] = SSEGS[0] + 1 end
                        FETCHCLEAR()
                else
                        X.firstrepcycle = 1
                end
        end

        local function rep(fv)
                local c = R[1].w
                local ipc = band(OLDPC[0], 0xffff)
                local changeds = false
                local rep_oldds = SDS.base
                local temp

                while true do
                        temp = FETCH()
                        if temp == 0x26 or temp == 0x2e or temp == 0x36 then
                                rep_oldds = SDS.base
                                if temp == 0x26 then
                                        SDS.base = SES.base
                                elseif temp == 0x2e then
                                        SDS.base = SCS.base
                                else
                                        SDS.base = SSS.base
                                end
                                changeds = true
                                cyc(2)
                        else
                                break
                        end
                end

                if temp == 0x08 then
                        PC[0] = ipc + 1
                        cyc(2)
                        FETCHCLEAR()
                elseif temp == 0x6e then -- REP OUTSB
                        if c > 0 then
                                local v = readmemb(SDS.base + R[6].w)
                                outb(R[2].w, v)
                                R[6].w = band(R[6].w + step(1), 0xffff)
                                c = c - 1
                                cyc(5)
                        end
                        rep_again(c > 0, ipc)
                elseif temp == 0xa4 then -- REP MOVSB
                        while c > 0 and not irqtest() do
                                local v = readmemb(SDS.base + R[6].w)
                                writememb(SES.base + R[7].w, v)
                                local s = step(1)
                                R[7].w = band(R[7].w + s, 0xffff)
                                R[6].w = band(R[6].w + s, 0xffff)
                                c = c - 1
                                cyc(17)
                                clockhardware()
                                FETCHADD(17 - X.memcycs)
                        end
                        if irqtest() and c > 0 then PC[0] = ipc end
                elseif temp == 0xa5 then -- REP MOVSW
                        while c > 0 and not irqtest() do
                                X.memcycs = 0
                                local v = readmemw(SDS.base, R[6].w)
                                writememw(SES.base, R[7].w, v)
                                local s = step(2)
                                R[7].w = band(R[7].w + s, 0xffff)
                                R[6].w = band(R[6].w + s, 0xffff)
                                c = c - 1
                                cyc(17)
                                clockhardware()
                                FETCHADD(17 - X.memcycs)
                        end
                        if irqtest() and c > 0 then PC[0] = ipc end
                elseif temp == 0xa6 or temp == 0xa7 then -- REP CMPSB/CMPSW
                        setflag(Z_FLAG, fv ~= 0)
                        while c > 0 and fv == zf() and not irqtest() do
                                X.memcycs = 0
                                local a, b, s
                                if temp == 0xa6 then
                                        a = readmemb(SDS.base + R[6].w)
                                        b = readmemb(SES.base + R[7].w)
                                        s = step(1)
                                else
                                        a = readmemw(SDS.base, R[6].w)
                                        b = readmemw(SES.base, R[7].w)
                                        s = step(2)
                                end
                                R[7].w = band(R[7].w + s, 0xffff)
                                R[6].w = band(R[6].w + s, 0xffff)
                                c = c - 1
                                cyc(30)
                                if temp == 0xa6 then setsub8(a, b) else setsub16(a, b) end
                                clockhardware()
                                FETCHADD(30 - X.memcycs)
                        end
                        if irqtest() and c > 0 and fv == zf() then PC[0] = ipc end
                elseif temp == 0xaa or temp == 0xab then -- REP STOSB/STOSW
                        while c > 0 and not irqtest() do
                                X.memcycs = 0
                                if temp == 0xaa then
                                        writememb(SES.base + R[7].w, R[0].b.l)
                                        R[7].w = band(R[7].w + step(1), 0xffff)
                                else
                                        writememw(SES.base, R[7].w, R[0].w)
                                        R[7].w = band(R[7].w + step(2), 0xffff)
                                end
                                c = c - 1
                                cyc(10)
                                clockhardware()
                                FETCHADD(10 - X.memcycs)
                        end
                        if irqtest() and c > 0 then PC[0] = ipc end
                elseif temp == 0xac or temp == 0xad then -- REP LODSB/LODSW
                        -- as in 808x.c, the value read is not stored in AL/AX
                        if c > 0 then
                                if temp == 0xac then
                                        readmemb(SDS.base + R[6].w)
                                        R[6].w = band(R[6].w + step(1), 0xffff)
                                else
                                        readmemw(SDS.base, R[6].w)
                                        R[6].w = band(R[6].w + step(2), 0xffff)
                                end
                                c = c - 1
                                cyc(4)
                        end
                        rep_again(c > 0, ipc)
                elseif temp == 0xae or temp == 0xaf then -- REP SCASB/SCASW
                        setflag(Z_FLAG, fv ~= 0)
                        if c > 0 and fv == zf() then
                                if temp == 0xae then
                                        local v = readmemb(SES.base + R[7].w)
                                        setsub8(R[0].b.l, v)
                                        R[7].w = band(R[7].w + step(1), 0xffff)
                                else
                                        local v = readmemw(SES.base, R[7].w)
                                        setsub16(R[0].w, v)
                                        R[7].w = band(R[7].w + step(2), 0xffff)
                                end
                                c = c - 1
                                cyc(15)
                        end
                        rep_again(c > 0 and fv == zf(), ipc)
                else
                        PC[0] = ipc + 1
                        cyc(20)
                        FETCHCLEAR()
                end
                R[1].w = c
                if changeds then SDS.base = rep_oldds end
                if irqtest() then X.takeint = 1 end
        end

        ---------------------------------------------------------------------
        -- Opcodes. Each handler gets the opcode byte.
        ---------------------------------------------------------------------

        local ops = {}

        local function mem_cycles(reg_c, mem_c)
                if cpu_mod == 3 then cyc(reg_c) else cyc(mem_c) end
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
                        mem_cycles(3, is_cmp and 13 or 24)
                end
                ops[base + 1] = function() -- op Ew,Gw
                        fetchea()
                        local r = f16(geteaw(), R[cpu_reg].w)
                        if r then seteaw(r) end
                        mem_cycles(3, is_cmp and 13 or 24)
                end
                ops[base + 2] = function() -- op Gb,Eb
                        fetchea()
                        local t = geteab()
                        local r = f8(getr8(cpu_reg), t)
                        if r then setr8(cpu_reg, r) end
                        mem_cycles(3, 13)
                end
                ops[base + 3] = function() -- op Gw,Ew
                        fetchea()
                        local t = geteaw()
                        local r = f16(R[cpu_reg].w, t)
                        if r then R[cpu_reg].w = r end
                        mem_cycles(3, 13)
                end
                ops[base + 4] = function() -- op AL,imm8
                        local t = FETCH()
                        local r = f8(R[0].b.l, t)
                        if r then R[0].b.l = r end
                        cyc(4)
                end
                ops[base + 5] = function() -- op AX,imm16
                        local t = getword()
                        local r = f16(R[0].w, t)
                        if r then R[0].w = r end
                        cyc(4)
                end
        end

        local function push_seg(seg)
                restore_ss()
                push16(seg.seg)
                cyc(14)
        end
        local function pop_seg(seg)
                restore_ss()
                local v = readmemw(SSS.base, R[4].w)
                loadseg(v, seg)
                R[4].w = band(R[4].w + 2, 0xffff)
                cyc(12)
        end
        -- Fetch an opcode and run it (808x.c's "opcodestart"). A segment
        -- prefix calls it again for the byte after it, rather than returning
        -- to a loop: LuaJIT compiles the main loop better without an inner one.
        local trap = 0
        local function dispatch()
                local opcode = FETCH()
                local f = FL[0]
                tempc = band(f, C_FLAG)
                trap = band(f, T_FLAG)
                X.inhlt = 0
                return ops[opcode](opcode)
        end

        local function seg_prefix(seg)
                OLDSS[0] = SSS.base
                X.oldds = SDS.base
                local b = seg.base
                SDS.base = b
                SSS.base = b
                SSEGS[0] = 2
                cyc(4)
                return dispatch()
        end

        ops[0x06] = function() push_seg(SES) end
        ops[0x07] = function() pop_seg(SES) end
        ops[0x0e] = function() push_seg(SCS) end
        ops[0x0f] = function() pop_seg(SCS) end -- POP CS, 8088/8086 only
        ops[0x16] = function() push_seg(SSS) end
        ops[0x17] = function()
                pop_seg(SSS)
                X.noint = 1
        end
        ops[0x1e] = function() push_seg(SDS) end
        ops[0x1f] = function()
                restore_ss()
                local v = readmemw(SSS.base, R[4].w)
                loadseg(v, SDS)
                if SSEGS[0] ~= 0 then X.oldds = SDS.base end
                R[4].w = band(R[4].w + 2, 0xffff)
                cyc(12)
        end
        ops[0x26] = function() return seg_prefix(SES) end
        ops[0x2e] = function() return seg_prefix(SCS) end
        ops[0x36] = function() return seg_prefix(SSS) end
        ops[0x3e] = function() return seg_prefix(SDS) end

        ops[0x27] = function() -- DAA
                if band(FL[0], A_FLAG) ~= 0 or band(R[0].b.l, 0xf) > 9 then
                        local t = R[0].b.l + 6
                        R[0].b.l = band(t, 0xff)
                        FL[0] = bor(FL[0], A_FLAG)
                        if band(t, 0x100) ~= 0 then FL[0] = bor(FL[0], C_FLAG) end
                end
                if band(FL[0], C_FLAG) ~= 0 or R[0].b.l > 0x9f then
                        R[0].b.l = band(R[0].b.l + 0x60, 0xff)
                        FL[0] = bor(FL[0], C_FLAG)
                end
                setznp8(R[0].b.l)
                cyc(4)
        end
        ops[0x2f] = function() -- DAS
                if band(FL[0], A_FLAG) ~= 0 or band(R[0].b.l, 0xf) > 9 then
                        local t = R[0].b.l - 6
                        R[0].b.l = band(t, 0xff)
                        FL[0] = bor(FL[0], A_FLAG)
                        if band(t, 0x100) ~= 0 then FL[0] = bor(FL[0], C_FLAG) end
                end
                if band(FL[0], C_FLAG) ~= 0 or R[0].b.l > 0x9f then
                        R[0].b.l = band(R[0].b.l - 0x60, 0xff)
                        FL[0] = bor(FL[0], C_FLAG)
                end
                setznp8(R[0].b.l)
                cyc(4)
        end
        ops[0x37] = function() -- AAA
                if band(FL[0], A_FLAG) ~= 0 or band(R[0].b.l, 0xf) > 9 then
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
                if band(FL[0], A_FLAG) ~= 0 or band(R[0].b.l, 0xf) > 9 then
                        R[0].b.l = band(R[0].b.l - 6, 0xff)
                        R[0].b.h = band(R[0].b.h - 1, 0xff)
                        FL[0] = bor(FL[0], A_FLAG, C_FLAG)
                else
                        FL[0] = band(FL[0], bnot(bor(A_FLAG, C_FLAG)))
                end
                R[0].b.l = band(R[0].b.l, 0xf)
                cyc(8)
        end

        for r = 0, 7 do
                ops[0x40 + r] = function() -- INC r16
                        setadd16nc(R[r].w, 1)
                        R[r].w = band(R[r].w + 1, 0xffff)
                        cyc(3)
                end
                ops[0x48 + r] = function() -- DEC r16
                        setsub16nc(R[r].w, 1)
                        R[r].w = band(R[r].w - 1, 0xffff)
                        cyc(3)
                end
                ops[0x50 + r] = function() -- PUSH r16 (PUSH SP pushes the new SP)
                        restore_ss()
                        R[4].w = band(R[4].w - 2, 0xffff)
                        writememw(SSS.base, R[4].w, R[r].w)
                        cyc(15)
                end
                ops[0x58 + r] = function() -- POP r16
                        restore_ss()
                        R[4].w = band(R[4].w + 2, 0xffff)
                        R[r].w = readmemw(SSS.base, band(R[4].w - 2, 0xffff))
                        cyc(12)
                end
        end

        -- 60-7F: conditional jumps (60-6F are aliases of 70-7F)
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
                local handler
                if cc == 5 then
                        handler = function() -- JNE takes its 4 cycles before the jump, as in 808x.c
                                local offset = sx8(FETCH())
                                cyc(4)
                                if cond(FL[0]) then
                                        jump_rel(offset)
                                        cyc(12)
                                        FETCHCLEAR()
                                end
                        end
                else
                        handler = function()
                                local offset = sx8(FETCH())
                                if cond(FL[0]) then
                                        jump_rel(offset)
                                        cyc(12)
                                        FETCHCLEAR()
                                end
                                cyc(4)
                        end
                end
                ops[0x60 + cc] = handler
                ops[0x70 + cc] = handler
        end

        -- 80-83: ALU with an immediate
        local function group80()
                fetchea()
                local t = geteab()
                local t2 = FETCH()
                local op = rshift(band(rmdat, 0x38), 3)
                local r = alu8[op](t, t2)
                if r then seteab(r) end
                mem_cycles(4, op == 7 and 14 or 23)
        end
        ops[0x80] = group80
        ops[0x82] = group80
        ops[0x81] = function()
                fetchea()
                local t = geteaw()
                local t2 = getword()
                local op = rshift(band(rmdat, 0x38), 3)
                local r = alu16[op](t, t2)
                if r then seteaw(r) end
                mem_cycles(4, op == 7 and 14 or 23)
        end
        ops[0x83] = function()
                fetchea()
                local t = geteaw()
                local t2 = FETCH()
                if band(t2, 0x80) ~= 0 then t2 = bor(t2, 0xff00) end
                local op = rshift(band(rmdat, 0x38), 3)
                local r = alu16[op](t, t2)
                if r then seteaw(r) end
                mem_cycles(4, op == 7 and 14 or 23)
        end

        ops[0x84] = function() -- TEST Eb,Gb
                fetchea()
                local t = geteab()
                logic8(band(t, getr8(cpu_reg)))
                mem_cycles(3, 13)
        end
        ops[0x85] = function() -- TEST Ew,Gw
                fetchea()
                local t = geteaw()
                logic16(band(t, R[cpu_reg].w))
                mem_cycles(3, 13)
        end
        ops[0x86] = function() -- XCHG Eb,Gb
                fetchea()
                local t = geteab()
                seteab(getr8(cpu_reg))
                setr8(cpu_reg, t)
                mem_cycles(4, 25)
        end
        ops[0x87] = function() -- XCHG Ew,Gw
                fetchea()
                local t = geteaw()
                seteaw(R[cpu_reg].w)
                R[cpu_reg].w = t
                mem_cycles(4, 25)
        end
        ops[0x88] = function() -- MOV Eb,Gb
                fetchea()
                seteab(getr8(cpu_reg))
                mem_cycles(2, 13)
        end
        ops[0x89] = function() -- MOV Ew,Gw
                fetchea()
                seteaw(R[cpu_reg].w)
                mem_cycles(2, 13)
        end
        ops[0x8a] = function() -- MOV Gb,Eb
                fetchea()
                setr8(cpu_reg, geteab())
                mem_cycles(2, 12)
        end
        ops[0x8b] = function() -- MOV Gw,Ew
                fetchea()
                R[cpu_reg].w = geteaw()
                mem_cycles(2, 12)
        end
        ops[0x8c] = function() -- MOV Ew,sreg
                fetchea()
                local sub = band(rmdat, 0x38)
                if sub == 0x00 then
                        seteaw(SES.seg)
                elseif sub == 0x08 then
                        seteaw(SCS.seg)
                elseif sub == 0x18 then
                        if SSEGS[0] ~= 0 then SDS.base = X.oldds end
                        seteaw(SDS.seg)
                elseif sub == 0x10 then
                        restore_ss()
                        seteaw(SSS.seg)
                end
                mem_cycles(2, 13)
        end
        ops[0x8d] = function() -- LEA
                fetchea()
                R[cpu_reg].w = band(EA[0], 0xffff)
                cyc(2)
        end
        ops[0x8e] = function() -- MOV sreg,Ew
                fetchea()
                local sub = band(rmdat, 0x38)
                if sub == 0x00 then
                        loadseg(geteaw(), SES)
                elseif sub == 0x08 then -- CS, 8088/8086 only
                        loadseg(geteaw(), SCS)
                elseif sub == 0x18 then
                        loadseg(geteaw(), SDS)
                        if SSEGS[0] ~= 0 then X.oldds = SDS.base end
                elseif sub == 0x10 then
                        loadseg(geteaw(), SSS)
                        if SSEGS[0] ~= 0 then OLDSS[0] = SSS.base end
                end
                mem_cycles(2, 12)
                X.skipnextprint = 1
                X.noint = 1
        end
        ops[0x8f] = function() -- POP Ew
                fetchea()
                restore_ss()
                local v = readmemw(SSS.base, R[4].w)
                R[4].w = band(R[4].w + 2, 0xffff)
                seteaw(v)
                cyc(25)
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
                cyc(5)
        end
        ops[0x9a] = function() -- CALL far
                local off = getword()
                local seg = getword()
                local old_cs = SCS.seg
                local old_ip = band(PC[0], 0xffff)
                restore_ss()
                PC[0] = off
                loadcs(seg)
                writememw(SSS.base, band(R[4].w - 2, 0xffff), old_cs)
                writememw(SSS.base, band(R[4].w - 4, 0xffff), old_ip)
                R[4].w = band(R[4].w - 4, 0xffff)
                cyc(36)
                FETCHCLEAR()
        end
        ops[0x9b] = function() cyc(4) end -- WAIT
        ops[0x9c] = function() -- PUSHF
                restore_ss()
                push16(bor(FL[0], 0xf000))
                cyc(14)
        end
        ops[0x9d] = function() -- POPF
                restore_ss()
                FL[0] = band(readmemw(SSS.base, R[4].w), 0xfff)
                R[4].w = band(R[4].w + 2, 0xffff)
                cyc(12)
        end
        ops[0x9e] = function() -- SAHF
                FL[0] = bor(band(FL[0], 0xff00), R[0].b.h)
                cyc(4)
        end
        ops[0x9f] = function() -- LAHF
                R[0].b.h = band(FL[0], 0xff)
                cyc(4)
        end

        ops[0xa0] = function() -- MOV AL,[addr]
                local addr = getword()
                R[0].b.l = readmemb(SDS.base + addr)
                cyc(14)
        end
        ops[0xa1] = function() -- MOV AX,[addr]
                local addr = getword()
                R[0].w = readmemw(SDS.base, addr)
                cyc(14)
        end
        ops[0xa2] = function() -- MOV [addr],AL
                local addr = getword()
                writememb(SDS.base + addr, R[0].b.l)
                cyc(14)
        end
        ops[0xa3] = function() -- MOV [addr],AX
                local addr = getword()
                writememw(SDS.base, addr, R[0].w)
                cyc(14)
        end
        ops[0xa4] = function() -- MOVSB
                local v = readmemb(SDS.base + R[6].w)
                writememb(SES.base + R[7].w, v)
                local s = step(1)
                R[7].w = band(R[7].w + s, 0xffff)
                R[6].w = band(R[6].w + s, 0xffff)
                cyc(18)
        end
        ops[0xa5] = function() -- MOVSW
                local v = readmemw(SDS.base, R[6].w)
                writememw(SES.base, R[7].w, v)
                local s = step(2)
                R[7].w = band(R[7].w + s, 0xffff)
                R[6].w = band(R[6].w + s, 0xffff)
                cyc(18)
        end
        ops[0xa6] = function() -- CMPSB
                local a = readmemb(SDS.base + R[6].w)
                local b = readmemb(SES.base + R[7].w)
                setsub8(a, b)
                local s = step(1)
                R[7].w = band(R[7].w + s, 0xffff)
                R[6].w = band(R[6].w + s, 0xffff)
                cyc(30)
        end
        ops[0xa7] = function() -- CMPSW
                local a = readmemw(SDS.base, R[6].w)
                local b = readmemw(SES.base, R[7].w)
                setsub16(a, b)
                local s = step(2)
                R[7].w = band(R[7].w + s, 0xffff)
                R[6].w = band(R[6].w + s, 0xffff)
                cyc(30)
        end
        ops[0xa8] = function() -- TEST AL,imm8
                local t = FETCH()
                logic8(band(R[0].b.l, t))
                cyc(5)
        end
        ops[0xa9] = function() -- TEST AX,imm16
                local t = getword()
                logic16(band(R[0].w, t))
                cyc(5)
        end
        ops[0xaa] = function() -- STOSB
                writememb(SES.base + R[7].w, R[0].b.l)
                R[7].w = band(R[7].w + step(1), 0xffff)
                cyc(11)
        end
        ops[0xab] = function() -- STOSW
                writememw(SES.base, R[7].w, R[0].w)
                R[7].w = band(R[7].w + step(2), 0xffff)
                cyc(11)
        end
        ops[0xac] = function() -- LODSB
                R[0].b.l = readmemb(SDS.base + R[6].w)
                R[6].w = band(R[6].w + step(1), 0xffff)
                cyc(16)
        end
        ops[0xad] = function() -- LODSW
                R[0].w = readmemw(SDS.base, R[6].w)
                R[6].w = band(R[6].w + step(2), 0xffff)
                cyc(16)
        end
        ops[0xae] = function() -- SCASB
                local v = readmemb(SES.base + R[7].w)
                setsub8(R[0].b.l, v)
                R[7].w = band(R[7].w + step(1), 0xffff)
                cyc(19)
        end
        ops[0xaf] = function() -- SCASW
                local v = readmemw(SES.base, R[7].w)
                setsub16(R[0].w, v)
                R[7].w = band(R[7].w + step(2), 0xffff)
                cyc(19)
        end

        for r = 0, 7 do
                ops[0xb0 + r] = function() -- MOV r8,imm8
                        setr8(r, FETCH())
                        cyc(4)
                end
                ops[0xb8 + r] = function() -- MOV r16,imm16
                        R[r].w = getword()
                        cyc(4)
                end
        end

        local function ret_imm() -- RET imm16
                local n = getword()
                restore_ss()
                PC[0] = readmemw(SSS.base, R[4].w)
                R[4].w = band(R[4].w + 2 + n, 0xffff)
                cyc(24)
                FETCHCLEAR()
        end
        local function ret_near()
                restore_ss()
                PC[0] = readmemw(SSS.base, R[4].w)
                R[4].w = band(R[4].w + 2, 0xffff)
                cyc(20)
                FETCHCLEAR()
        end
        local function retf_imm()
                local n = getword()
                restore_ss()
                PC[0] = readmemw(SSS.base, R[4].w)
                loadcs(readmemw(SSS.base, R[4].w + 2))
                R[4].w = band(R[4].w + 4, 0xffff)
                R[4].w = band(R[4].w + n, 0xffff)
                cyc(33)
                FETCHCLEAR()
        end
        local function retf()
                restore_ss()
                PC[0] = readmemw(SSS.base, R[4].w)
                loadcs(readmemw(SSS.base, R[4].w + 2))
                R[4].w = band(R[4].w + 4, 0xffff)
                cyc(34)
                FETCHCLEAR()
        end
        ops[0xc0] = ret_imm
        ops[0xc2] = ret_imm
        ops[0xc1] = ret_near
        ops[0xc3] = ret_near
        ops[0xc8] = retf_imm
        ops[0xca] = retf_imm
        ops[0xc9] = retf
        ops[0xcb] = retf

        ops[0xc4] = function() -- LES
                fetchea()
                R[cpu_reg].w = readmemw(EASEG[0], EA[0])
                local seg = readmemw(EASEG[0], band(EA[0] + 2, 0xffff))
                loadseg(seg, SES)
                cyc(24)
        end
        ops[0xc5] = function() -- LDS
                fetchea()
                R[cpu_reg].w = readmemw(EASEG[0], EA[0])
                local seg = readmemw(EASEG[0], band(EA[0] + 2, 0xffff))
                loadseg(seg, SDS)
                if SSEGS[0] ~= 0 then X.oldds = SDS.base end
                cyc(24)
        end
        ops[0xc6] = function() -- MOV Eb,imm8
                fetchea()
                seteab(FETCH())
                mem_cycles(4, 14)
        end
        ops[0xc7] = function() -- MOV Ew,imm16
                fetchea()
                seteaw(getword())
                mem_cycles(4, 14)
        end
        ops[0xcc] = function() -- INT 3
                restore_ss()
                push_frame()
                FL[0] = band(FL[0], NOT_IT)
                PC[0] = readmemw(0, 3 * 4)
                loadcs(readmemw(0, 3 * 4 + 2))
                FETCHCLEAR()
                cyc(72)
        end
        ops[0xcd] = function() -- INT imm8 (leaves IF alone, as in 808x.c)
                local vector = FETCH()
                restore_ss()
                push_frame()
                FL[0] = band(FL[0], bnot(T_FLAG))
                PC[0] = readmemw(0, vector * 4)
                loadcs(readmemw(0, vector * 4 + 2))
                FETCHCLEAR()
                cyc(71)
        end
        ops[0xcf] = function() -- IRET
                restore_ss()
                PC[0] = readmemw(SSS.base, R[4].w)
                loadcs(readmemw(SSS.base, band(R[4].w + 2, 0xffff)))
                FL[0] = band(readmemw(SSS.base, band(R[4].w + 4, 0xffff)), 0xfff)
                R[4].w = band(R[4].w + 6, 0xffff)
                cyc(44)
                FETCHCLEAR()
                NMI_ENABLE[0] = 1
        end

        -- D0/D1: shifts and rotates by 1
        local function shift1(bits)
                local top = bits == 8 and 0x80 or 0x8000
                local mask = bits == 8 and 0xff or 0xffff
                local next_top = rshift(top, 1)
                local get = bits == 8 and geteab or geteaw
                local set = bits == 8 and seteab or seteaw
                local znp = bits == 8 and setznp8 or setznp16
                return function()
                        fetchea()
                        local t = get()
                        local sub = band(rmdat, 0x38)
                        if sub == 0x00 then -- ROL
                                setflag(C_FLAG, band(t, top) ~= 0)
                                t = band(lshift(t, 1), mask)
                                if band(FL[0], C_FLAG) ~= 0 then t = bor(t, 1) end
                                set(t)
                                setflag(V_FLAG, bxor(band(FL[0], C_FLAG), rshift(t, bits - 1)) ~= 0)
                                mem_cycles(2, 23)
                        elseif sub == 0x08 then -- ROR
                                setflag(C_FLAG, band(t, 1) ~= 0)
                                t = rshift(t, 1)
                                if band(FL[0], C_FLAG) ~= 0 then t = bor(t, top) end
                                set(t)
                                setflag(V_FLAG, band(bxor(t, rshift(t, 1)), next_top) ~= 0)
                                mem_cycles(2, 23)
                        elseif sub == 0x10 then -- RCL
                                local carry = band(FL[0], C_FLAG)
                                setflag(C_FLAG, band(t, top) ~= 0)
                                t = band(lshift(t, 1), mask)
                                if carry ~= 0 then t = bor(t, 1) end
                                set(t)
                                setflag(V_FLAG, bxor(band(FL[0], C_FLAG), rshift(t, bits - 1)) ~= 0)
                                mem_cycles(2, 23)
                        elseif sub == 0x18 then -- RCR
                                local carry = band(FL[0], C_FLAG)
                                setflag(C_FLAG, band(t, 1) ~= 0)
                                t = rshift(t, 1)
                                if carry ~= 0 then t = bor(t, top) end
                                set(t)
                                setflag(V_FLAG, band(bxor(t, rshift(t, 1)), next_top) ~= 0)
                                mem_cycles(2, 23)
                        elseif sub == 0x20 or sub == 0x30 then -- SHL
                                setflag(C_FLAG, band(t, top) ~= 0)
                                setflag(V_FLAG, band(bxor(t, lshift(t, 1)), top) ~= 0)
                                t = band(lshift(t, 1), mask)
                                set(t)
                                znp(t)
                                mem_cycles(2, 23)
                                FL[0] = bor(FL[0], A_FLAG)
                        elseif sub == 0x28 then -- SHR
                                setflag(C_FLAG, band(t, 1) ~= 0)
                                setflag(V_FLAG, band(t, top) ~= 0)
                                t = rshift(t, 1)
                                set(t)
                                znp(t)
                                mem_cycles(2, 23)
                                FL[0] = bor(FL[0], A_FLAG)
                        else -- SAR
                                setflag(C_FLAG, band(t, 1) ~= 0)
                                t = rshift(t, 1)
                                if band(t, next_top) ~= 0 then t = bor(t, top) end
                                set(t)
                                znp(t)
                                mem_cycles(2, 23)
                                FL[0] = bor(FL[0], A_FLAG)
                                FL[0] = band(FL[0], bnot(V_FLAG))
                        end
                end
        end
        ops[0xd0] = shift1(8)
        ops[0xd1] = shift1(16)

        ops[0xd2] = function() -- shifts and rotates of a byte by CL
                fetchea()
                local t = geteab()
                local c = R[1].b.l
                if c == 0 then return end
                local sub = band(rmdat, 0x38)
                if sub == 0x00 then -- ROL
                        local t2
                        while c > 0 do
                                t2 = band(t, 0x80) ~= 0 and 1 or 0
                                t = bor(band(lshift(t, 1), 0xff), t2)
                                c = c - 1
                                cyc(4)
                        end
                        setflag(C_FLAG, t2 ~= 0)
                        seteab(t)
                        setflag(V_FLAG, bxor(band(FL[0], C_FLAG), rshift(t, 7)) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x08 then -- ROR
                        local t2
                        while c > 0 do
                                t2 = band(t, 1)
                                t = rshift(t, 1)
                                if t2 ~= 0 then t = bor(t, 0x80) end
                                c = c - 1
                                cyc(4)
                        end
                        setflag(C_FLAG, t2 ~= 0)
                        seteab(t)
                        setflag(V_FLAG, band(bxor(t, rshift(t, 1)), 0x40) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x10 then -- RCL
                        while c > 0 do
                                local carry = band(FL[0], C_FLAG)
                                local t2 = band(t, 0x80)
                                t = band(lshift(t, 1), 0xff)
                                setflag(C_FLAG, t2 ~= 0)
                                if carry ~= 0 then t = bor(t, 1) end
                                c = c - 1
                                cyc(4)
                        end
                        seteab(t)
                        setflag(V_FLAG, bxor(band(FL[0], C_FLAG), rshift(t, 7)) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x18 then -- RCR
                        while c > 0 do
                                local carry = band(FL[0], C_FLAG)
                                local t2 = band(t, 1)
                                t = rshift(t, 1)
                                setflag(C_FLAG, t2 ~= 0)
                                if carry ~= 0 then t = bor(t, 0x80) end
                                c = c - 1
                                cyc(4)
                        end
                        seteab(t)
                        setflag(V_FLAG, band(bxor(t, rshift(t, 1)), 0x40) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x20 or sub == 0x30 then -- SHL
                        if c > 8 then
                                t = 0
                                FL[0] = band(FL[0], bnot(C_FLAG))
                        else
                                setflag(C_FLAG, band(lshift(t, c - 1), 0x80) ~= 0)
                                t = band(lshift(t, c), 0xff)
                        end
                        seteab(t)
                        setznp8(t)
                        cyc(c * 4)
                        mem_cycles(8, 28)
                        FL[0] = bor(FL[0], A_FLAG)
                elseif sub == 0x28 then -- SHR
                        if c > 8 then
                                t = 0
                                FL[0] = band(FL[0], bnot(C_FLAG))
                        else
                                setflag(C_FLAG, band(rshift(t, c - 1), 1) ~= 0)
                                t = rshift(t, c)
                        end
                        seteab(t)
                        setznp8(t)
                        cyc(c * 4)
                        mem_cycles(8, 28)
                        FL[0] = bor(FL[0], A_FLAG)
                else -- SAR; the carry shift count wraps at 32 like the C one on the host
                        setflag(C_FLAG, band(rshift(t, c - 1), 1) ~= 0)
                        while c > 0 do
                                t = rshift(t, 1)
                                if band(t, 0x40) ~= 0 then t = bor(t, 0x80) end
                                c = c - 1
                                cyc(4)
                        end
                        seteab(t)
                        setznp8(t)
                        mem_cycles(8, 28)
                        FL[0] = bor(FL[0], A_FLAG)
                end
        end

        ops[0xd3] = function() -- shifts and rotates of a word by CL
                fetchea()
                local t = geteaw()
                local c = R[1].b.l
                if c == 0 then return end
                local sub = band(rmdat, 0x38)
                if sub == 0x00 then -- ROL
                        local t2
                        while c > 0 do
                                t2 = band(t, 0x8000) ~= 0 and 1 or 0
                                t = bor(band(lshift(t, 1), 0xffff), t2)
                                c = c - 1
                                cyc(4)
                        end
                        setflag(C_FLAG, t2 ~= 0)
                        seteaw(t)
                        setflag(V_FLAG, bxor(band(FL[0], C_FLAG), rshift(t, 15)) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x08 then -- ROR
                        local t2
                        while c > 0 do
                                t2 = band(t, 1) ~= 0 and 0x8000 or 0
                                t = bor(rshift(t, 1), t2)
                                c = c - 1
                                cyc(4)
                        end
                        setflag(C_FLAG, t2 ~= 0)
                        seteaw(t)
                        setflag(V_FLAG, band(bxor(t, rshift(t, 1)), 0x4000) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x10 then -- RCL; as in 808x.c the final carry is the last carry in
                        local carry
                        while c > 0 do
                                carry = band(FL[0], C_FLAG)
                                setflag(C_FLAG, band(t, 0x8000) ~= 0)
                                t = bor(band(lshift(t, 1), 0xffff), carry)
                                c = c - 1
                                cyc(4)
                        end
                        setflag(C_FLAG, carry ~= 0)
                        seteaw(t)
                        setflag(V_FLAG, bxor(band(FL[0], C_FLAG), rshift(t, 15)) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x18 then -- RCR; same oddity as RCL
                        local t2
                        while c > 0 do
                                local carry = band(FL[0], C_FLAG)
                                t2 = band(carry, 1) ~= 0 and 0x8000 or 0
                                setflag(C_FLAG, band(t, 1) ~= 0)
                                t = bor(rshift(t, 1), t2)
                                c = c - 1
                                cyc(4)
                        end
                        setflag(C_FLAG, t2 ~= 0)
                        seteaw(t)
                        setflag(V_FLAG, band(bxor(t, rshift(t, 1)), 0x4000) ~= 0)
                        mem_cycles(8, 28)
                elseif sub == 0x20 or sub == 0x30 then -- SHL
                        if c > 16 then
                                t = 0
                                FL[0] = band(FL[0], bnot(C_FLAG))
                        else
                                setflag(C_FLAG, band(lshift(t, c - 1), 0x8000) ~= 0)
                                t = band(lshift(t, c), 0xffff)
                        end
                        seteaw(t)
                        setznp16(t)
                        cyc(c * 4)
                        mem_cycles(8, 28)
                        FL[0] = bor(FL[0], A_FLAG)
                elseif sub == 0x28 then -- SHR
                        if c > 16 then
                                t = 0
                                FL[0] = band(FL[0], bnot(C_FLAG))
                        else
                                setflag(C_FLAG, band(rshift(t, c - 1), 1) ~= 0)
                                t = rshift(t, c)
                        end
                        seteaw(t)
                        setznp16(t)
                        cyc(c * 4)
                        mem_cycles(8, 28)
                        FL[0] = bor(FL[0], A_FLAG)
                else -- SAR
                        local sign = band(t, 0x8000)
                        setflag(C_FLAG, band(rshift(t, c - 1), 1) ~= 0)
                        while c > 0 do
                                t = bor(rshift(t, 1), sign)
                                c = c - 1
                                cyc(4)
                        end
                        seteaw(t)
                        setznp16(t)
                        mem_cycles(8, 28)
                        FL[0] = bor(FL[0], A_FLAG)
                end
        end

        local function divide_error()
                push_frame()
                FL[0] = band(FL[0], NOT_IT)
                PC[0] = readmemw(0, 0)
                loadcs(readmemw(0, 2))
                FETCHCLEAR()
        end

        ops[0xd4] = function() -- AAM
                local base = FETCH()
                if base == 0 then
                        divide_error()
                        cyc(83)
                        return
                end
                local al = R[0].b.l
                R[0].b.h = floor(al / base)
                R[0].b.l = al % base
                setznp16(R[0].w)
                cyc(83)
        end
        ops[0xd5] = function() -- AAD
                local base = FETCH()
                R[0].b.l = band(R[0].b.h * base + R[0].b.l, 0xff)
                R[0].b.h = 0
                setznp16(R[0].w)
                cyc(60)
        end
        ops[0xd6] = function() -- SETALC
                R[0].b.l = band(FL[0], C_FLAG) ~= 0 and 0xff or 0
                cyc(4)
        end
        ops[0xd7] = function() -- XLAT
                local addr = band(R[3].w + R[0].b.l, 0xffff)
                R[0].b.l = readmemb(SDS.base + addr)
                cyc(11)
        end
        for op = 0xd8, 0xdf do -- 8087 escapes, run by the C x87 code
                ops[op] = function()
                        fetchea()
                        if hasfpu ~= 0 then fpu_op(op) end
                end
        end

        ops[0xe0] = function() -- LOOPNE
                local offset = sx8(FETCH())
                R[1].w = band(R[1].w - 1, 0xffff)
                if R[1].w ~= 0 and band(FL[0], Z_FLAG) == 0 then
                        jump_rel(offset)
                        cyc(12)
                        FETCHCLEAR()
                end
                cyc(6)
        end
        ops[0xe1] = function() -- LOOPE
                local offset = sx8(FETCH())
                R[1].w = band(R[1].w - 1, 0xffff)
                if R[1].w ~= 0 and band(FL[0], Z_FLAG) ~= 0 then
                        jump_rel(offset)
                        cyc(12)
                        FETCHCLEAR()
                end
                cyc(6)
        end
        ops[0xe2] = function() -- LOOP
                local offset = sx8(FETCH())
                R[1].w = band(R[1].w - 1, 0xffff)
                if R[1].w ~= 0 then
                        jump_rel(offset)
                        cyc(12)
                        FETCHCLEAR()
                end
                cyc(5)
        end
        ops[0xe3] = function() -- JCXZ
                local offset = sx8(FETCH())
                if R[1].w == 0 then
                        jump_rel(offset)
                        cyc(12)
                        FETCHCLEAR()
                end
                cyc(6)
        end
        ops[0xe4] = function() -- IN AL,imm8
                local port = FETCH()
                R[0].b.l = inb(port)
                cyc(14)
        end
        ops[0xe5] = function() -- IN AX,imm8
                local port = FETCH()
                R[0].b.l = inb(port)
                R[0].b.h = inb(port + 1)
                cyc(14)
        end
        ops[0xe6] = function() -- OUT imm8,AL
                local port = FETCH()
                outb(port, R[0].b.l)
                cyc(14)
        end
        ops[0xe7] = function() -- OUT imm8,AX
                local port = FETCH()
                outb(port, R[0].b.l)
                outb(port + 1, R[0].b.h)
                cyc(14)
        end
        ops[0xe8] = function() -- CALL rel16
                local rel = getword()
                restore_ss()
                writememw(SSS.base, band(R[4].w - 2, 0xffff), PC[0])
                R[4].w = band(R[4].w - 2, 0xffff)
                PC[0] = PC[0] + rel
                cyc(23)
                FETCHCLEAR()
        end
        ops[0xe9] = function() -- JMP rel16
                local rel = getword()
                PC[0] = PC[0] + rel
                cyc(15)
                FETCHCLEAR()
        end
        ops[0xea] = function() -- JMP far
                local off = getword()
                local seg = getword()
                PC[0] = off
                loadcs(seg)
                cyc(15)
                FETCHCLEAR()
        end
        ops[0xeb] = function() -- JMP rel8
                local offset = sx8(FETCH())
                jump_rel(offset)
                cyc(15)
                FETCHCLEAR()
        end
        ops[0xec] = function() -- IN AL,DX
                R[0].b.l = inb(R[2].w)
                cyc(12)
        end
        ops[0xed] = function() -- IN AX,DX
                R[0].b.l = inb(R[2].w)
                R[0].b.h = inb(band(R[2].w + 1, 0xffff))
                cyc(12)
        end
        ops[0xee] = function() -- OUT DX,AL
                outb(R[2].w, R[0].b.l)
                cyc(12)
        end
        ops[0xef] = function() -- OUT DX,AX
                outb(R[2].w, R[0].b.l)
                outb(band(R[2].w + 1, 0xffff), R[0].b.h)
                cyc(12)
        end

        ops[0xf0] = function() cyc(4) end -- LOCK
        ops[0xf1] = ops[0xf0]
        ops[0xf2] = function() rep(0) end -- REPNE
        ops[0xf3] = function() rep(1) end -- REPE
        ops[0xf4] = function() -- HLT
                X.inhlt = 1
                PC[0] = PC[0] - 1
                FETCHCLEAR()
                cyc(2)
        end
        ops[0xf5] = function() -- CMC
                FL[0] = bxor(FL[0], C_FLAG)
                cyc(2)
        end

        ops[0xf6] = function()
                fetchea()
                local t = geteab()
                local sub = band(rmdat, 0x38)
                if sub == 0x00 or sub == 0x08 then -- TEST Eb,imm8
                        local t2 = FETCH()
                        logic8(band(t, t2))
                        mem_cycles(5, 11)
                elseif sub == 0x10 then -- NOT
                        seteab(band(bnot(t), 0xff))
                        mem_cycles(3, 24)
                elseif sub == 0x18 then -- NEG
                        setsub8(0, t)
                        seteab(band(-t, 0xff))
                        mem_cycles(3, 24)
                elseif sub == 0x20 then -- MUL
                        setznp8(R[0].b.l)
                        R[0].w = R[0].b.l * t
                        setflag(Z_FLAG, R[0].w == 0)
                        setflag(bor(C_FLAG, V_FLAG), R[0].b.h ~= 0)
                        cyc(70)
                elseif sub == 0x28 then -- IMUL
                        setznp8(R[0].b.l)
                        R[0].w = band(sx8(R[0].b.l) * sx8(t), 0xffff)
                        setflag(Z_FLAG, R[0].w == 0)
                        setflag(bor(C_FLAG, V_FLAG), R[0].b.h ~= 0)
                        cyc(80)
                elseif sub == 0x30 then -- DIV
                        local ax = R[0].w
                        if t ~= 0 then
                                R[0].b.h = band(ax % t, 0xff)
                                R[0].b.l = band(floor(ax / t), 0xff)
                        else
                                divide_error()
                        end
                        cyc(80)
                else -- IDIV
                        local ax = R[0].w
                        if t ~= 0 then
                                local d = sx8(t)
                                local q = cdiv(ax, d)
                                R[0].b.h = band(ax - q * d, 0xff)
                                R[0].b.l = band(q, 0xff)
                        else
                                divide_error()
                        end
                        cyc(101)
                end
        end

        ops[0xf7] = function()
                fetchea()
                local t = geteaw()
                local sub = band(rmdat, 0x38)
                if sub == 0x00 or sub == 0x08 then -- TEST Ew,imm16
                        local t2 = getword()
                        logic16(band(t, t2))
                        mem_cycles(5, 11)
                elseif sub == 0x10 then -- NOT
                        seteaw(band(bnot(t), 0xffff))
                        mem_cycles(3, 24)
                elseif sub == 0x18 then -- NEG
                        setsub16(0, t)
                        seteaw(band(-t, 0xffff))
                        mem_cycles(3, 24)
                elseif sub == 0x20 then -- MUL
                        setznp16(R[0].w)
                        local p = R[0].w * t
                        R[0].w = band(p, 0xffff)
                        R[2].w = band(rshift(p, 16), 0xffff)
                        setflag(Z_FLAG, R[0].w == 0 and R[2].w == 0)
                        setflag(bor(C_FLAG, V_FLAG), R[2].w ~= 0)
                        cyc(118)
                elseif sub == 0x28 then -- IMUL
                        setznp16(R[0].w)
                        local p = sx16(R[0].w) * sx16(t)
                        local hi = arshift(p, 15)
                        setflag(bor(C_FLAG, V_FLAG), hi ~= 0 and hi ~= -1)
                        R[0].w = band(p, 0xffff)
                        R[2].w = band(rshift(p, 16), 0xffff)
                        setflag(Z_FLAG, R[0].w == 0 and R[2].w == 0)
                        cyc(128)
                elseif sub == 0x30 then -- DIV
                        local n = R[2].w * 65536 + R[0].w
                        if t ~= 0 then
                                R[2].w = n % t
                                R[0].w = band(floor(n / t), 0xffff)
                        else
                                divide_error()
                        end
                        cyc(144)
                else -- IDIV; a quotient that does not fit is truncated, as in 808x.c
                        local n = tobit(R[2].w * 65536 + R[0].w)
                        if t ~= 0 then
                                local d = sx16(t)
                                local q = cdiv(n, d)
                                R[2].w = band(n - q * d, 0xffff)
                                R[0].w = band(q, 0xffff)
                        else
                                divide_error()
                        end
                        cyc(165)
                end
        end

        ops[0xf8] = function() FL[0] = band(FL[0], bnot(C_FLAG)) cyc(2) end -- CLC
        ops[0xf9] = function() FL[0] = bor(FL[0], C_FLAG) cyc(2) end -- STC
        ops[0xfa] = function() FL[0] = band(FL[0], bnot(I_FLAG)) cyc(3) end -- CLI
        ops[0xfb] = function() FL[0] = bor(FL[0], I_FLAG) cyc(2) end -- STI
        ops[0xfc] = function() FL[0] = band(FL[0], bnot(D_FLAG)) cyc(2) end -- CLD
        ops[0xfd] = function() FL[0] = bor(FL[0], D_FLAG) cyc(2) end -- STD

        ops[0xfe] = function() -- INC/DEC Eb
                fetchea()
                local t = geteab()
                local t2
                FL[0] = band(FL[0], bnot(V_FLAG))
                if band(rmdat, 0x38) ~= 0 then
                        setsub8nc(t, 1)
                        t2 = band(t - 1, 0xff)
                        if band(t, 0x80) ~= 0 and band(t2, 0x80) == 0 then FL[0] = bor(FL[0], V_FLAG) end
                else
                        setadd8nc(t, 1)
                        t2 = band(t + 1, 0xff)
                        if band(t2, 0x80) ~= 0 and band(t, 0x80) == 0 then FL[0] = bor(FL[0], V_FLAG) end
                end
                seteab(t2)
                mem_cycles(3, 23)
        end

        ops[0xff] = function()
                fetchea()
                local sub = band(rmdat, 0x38)
                if sub == 0x00 then -- INC Ew
                        local t = geteaw()
                        setadd16nc(t, 1)
                        seteaw(t + 1)
                        mem_cycles(3, 23)
                elseif sub == 0x08 then -- DEC Ew
                        local t = geteaw()
                        setsub16nc(t, 1)
                        seteaw(t - 1)
                        mem_cycles(3, 23)
                elseif sub == 0x10 then -- CALL Ew
                        local target = geteaw()
                        restore_ss()
                        writememw(SSS.base, band(R[4].w - 2, 0xffff), PC[0])
                        R[4].w = band(R[4].w - 2, 0xffff)
                        PC[0] = target
                        mem_cycles(20, 29)
                        FETCHCLEAR()
                elseif sub == 0x18 then -- CALL far Ep
                        local off = readmemw(EASEG[0], EA[0])
                        local seg = readmemw(EASEG[0], band(EA[0] + 2, 0xffff))
                        local old_cs = SCS.seg
                        local old_ip = band(PC[0], 0xffff)
                        restore_ss()
                        PC[0] = off
                        loadcs(seg)
                        writememw(SSS.base, band(R[4].w - 2, 0xffff), old_cs)
                        writememw(SSS.base, band(R[4].w - 4, 0xffff), old_ip)
                        R[4].w = band(R[4].w - 4, 0xffff)
                        cyc(53)
                        FETCHCLEAR()
                elseif sub == 0x20 then -- JMP Ew
                        PC[0] = geteaw()
                        mem_cycles(11, 18)
                        FETCHCLEAR()
                elseif sub == 0x28 then -- JMP far Ep
                        PC[0] = readmemw(EASEG[0], EA[0])
                        loadcs(readmemw(EASEG[0], band(EA[0] + 2, 0xffff)))
                        cyc(24)
                        FETCHCLEAR()
                elseif sub == 0x30 then -- PUSH Ew
                        local v = geteaw()
                        restore_ss()
                        push16(v)
                        mem_cycles(15, 24)
                end
        end

        -- Anything left (only CE, INTO) does what 808x.c's default case does.
        for op = 0, 255 do
                if not ops[op] then
                        ops[op] = function()
                                FETCH()
                                cyc(8)
                        end
                end
        end

        ---------------------------------------------------------------------
        -- The main loop, as execx86() in 808x.c
        ---------------------------------------------------------------------

        local function exec(cycs)
                is8086 = IS8086[0]
                hasfpu = HASFPU[0]
                CYC[0] = CYC[0] + cycs
                while CYC[0] > 0 do
                        X.cycdiff = CYC[0]
                        X.current_diff = 0
                        CYC[0] = CYC[0] - X.nextcyc
                        X.nextcyc = 0
                        X.fetchclocks = 0
                        OLDPC[0] = PC[0]

                        dispatch()

                        PC[0] = band(PC[0], 0xffff)
                        if SSEGS[0] ~= 0 then
                                SDS.base = X.oldds
                                SSS.base = OLDSS[0]
                                SSEGS[0] = 0
                        end

                        FETCHADD(((X.cycdiff - CYC[0]) - X.memcycs) - X.fetchclocks)
                        local used = X.cycdiff - CYC[0]
                        if used < X.memcycs then CYC[0] = CYC[0] - (X.memcycs - used) end
                        X.memcycs = 0

                        INSC[0] = INSC[0] + 1
                        clockhardware()

                        if trap ~= 0 and band(FL[0], T_FLAG) ~= 0 and X.noint == 0 then
                                interrupt(1)
                        elseif NMI[0] ~= 0 and NMI_ENABLE[0] ~= 0 and NMI_MASK[0] ~= 0 then
                                interrupt(2)
                                NMI_ENABLE[0] = 0
                        elseif X.takeint ~= 0 and SSEGS[0] == 0 and X.noint == 0 then
                                local vector = picinterrupt()
                                if vector ~= 0xff then
                                        if X.inhlt ~= 0 then PC[0] = PC[0] + 1 end
                                        interrupt(vector)
                                end
                        end
                        X.takeint = (band(FL[0], I_FLAG) ~= 0 and band(PIC.pend, bnot(PIC.mask)) ~= 0) and 1 or 0

                        if X.noint ~= 0 then X.noint = 0 end
                        INS[0] = INS[0] + 1
                end
        end

        return exec
end

return {
        name = "808x",
        kind = "cpu",
        api = 1,
        enabled = ENABLED, -- see the top of the file
        description = "Intel 8088/8086 CPU core (Lua port of PCem's 808x.c)",
        implements = { "8088", "8086" },
        init = init,
}
