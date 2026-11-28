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
  interrupts and runs the timers. A block is run instruction by instruction
  through the C core's instruction functions. (The translation of blocks to
  Lua, compiled to machine code by LuaJIT, comes on top of this.)

  The aim is the same behaviour as the C core: the same registers, flags,
  memory and port accesses and exceptions, which tests/cpu386 checks on
  random programs. Cycle counts are allowed to differ.

  To try changes, copy this file to the "lua" folder of your plugin path
  (~/.pcem/plugins/lua); a plugin there replaces the one that ships with
  MetaPC.
]]

local ffi = require("ffi")
local bit = require("bit")

local band, bor, bxor, bnot = bit.band, bit.bor, bit.bxor, bit.bnot
local lshift, rshift = bit.lshift, bit.rshift

-- Flags and CR0 bits
local T_FLAG, I_FLAG = 0x0100, 0x0200
local CR0_CD = 0x40000000
-- cpu_state.abrt
local ABRT_MASK, ABRT_EXPECTED = 0x7f, 0x80

-- Pointer to one field of a C structure, so hot code reads it as P[0]
local function field(s, ctype, name, ftype)
        return ffi.cast(ftype .. " *", ffi.cast("uint8_t *", s) + ffi.offsetof(ctype, name))
end

local function init(api)
        local M = pcem.bind(api.machine)
        local X86 = pcem.bind(api.x86)
        local S = X86.cpu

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

        local NMI, NMI_ENABLE, NMI_MASK = M.nmi, M.nmi_enable, M.nmi_mask
        local NMI_AUTO_CLEAR = X86.nmi_auto_clear
        local PIC_INTPENDING = M.pic_intpending
        local INS, INSC = M.ins, M.insc
        local TSC, TIMER_TARGET = M.tsc, M.timer_target
        local USE32 = X86.use32
        local TRAP = X86.trap
        local CPU_BLOCK_END = X86.cpu_block_end
        local X86_WAS_RESET = X86.x86_was_reset
        local END_AFTER = X86.cpu_end_block_after_ins
        local TEST_HOOK = X86.test_hook

        local fetchl, flags_rebuild = X86.fetchl, X86.flags_rebuild
        local x86_doabrt, x86_int, pmodeint = X86.x86_doabrt, X86.x86_int, X86.pmodeint
        local x86_smi_enter, softresetx86, cpu_set_edx = X86.x86_smi_enter, X86.softresetx86, X86.cpu_set_edx
        local picinterrupt, timer_process = M.picinterrupt, M.timer_process

        local TWO32 = 4294967296

        -- Instructions run in the current block, for the test hook
        local block_ins = 0

        -- One block through the C instruction functions: exec_interpreter()
        -- in 386_dynarec.c. Ends at a jump (the instruction function says so
        -- through cpu_block_end), when the code crosses into another page, on
        -- an exception, and whenever something must be looked at between
        -- instructions.
        local function run_block()
                local opcodes = X86.opcodes[0]

                CPU_BLOCK_END[0] = 0
                X86_WAS_RESET[0] = 0
                local page = rshift(SCS.base + PC[0], 12)
                while true do
                        OLDPC[0] = PC[0]
                        OP32[0] = USE32[0]
                        S.ea_seg = SDS
                        SSEGS[0] = 0

                        local fetchdat = fetchl((SCS.base + PC[0]) % TWO32)
                        if ABRT[0] == 0 then
                                local opcode = band(fetchdat, 0xff)

                                TRAP[0] = band(FL[0], T_FLAG)
                                PC[0] = PC[0] + 1
                                opcodes[band(bor(opcode, OP32[0]), 0x3ff)](rshift(fetchdat, 8))
                        end

                        INS[0] = INS[0] + 1
                        INSC[0] = INSC[0] + 1
                        block_ins = block_ins + 1

                        if CPU_BLOCK_END[0] ~= 0 then break end
                        if rshift((SCS.base + PC[0]) % TWO32, 12) ~= page then break end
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
        end

        -- Exceptions, SMI, NMI and interrupts after a block, as in
        -- exec386_dynarec().
        local function after_block()
                if ABRT[0] ~= 0 then
                        flags_rebuild()
                        local abrt = band(ABRT[0], ABRT_MASK)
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

        local function exec(cycs)
                local cyc_period = math.floor(cycs / 2000) -- 5 us
                local hook = TEST_HOOK[0]
                if hook == nil then hook = false end

                cycles_main = cycles_main + cycs
                while cycles_main > 0 do
                        CYC[0] = CYC[0] + cyc_period
                        local cycles_start = CYC[0]

                        while CYC[0] > 0 do
                                local oldcyc = CYC[0]
                                block_ins = 0
                                run_block()
                                after_block()
                                TSC[0] = TSC[0] + (oldcyc - CYC[0])
                                if hook then hook(block_ins) end
                        end

                        -- TIMER_VAL_LESS_THAN_VAL(timer_target, (uint32_t)tsc)
                        if bit.tobit(TIMER_TARGET[0] - tonumber(TSC[0] % TWO32)) <= 0 then timer_process() end
                        cycles_main = cycles_main - (cycles_start - CYC[0])
                end
        end

        return { exec = exec }
end

return {
        name = "k6",
        kind = "cpu",
        api = 1,
        description = "AMD K6-2+ CPU core (Lua port of PCem's 386 dynamic recompiler)",
        implements = { "K6-2+" },
        init = init,
}
