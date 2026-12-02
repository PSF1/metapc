--[[
  opti802g.lua - OPTi 82C802G "GREEN PC" system controller for MetaPC, as a
  Lua component plugin.

  A chipset PCem has no C code for. This is a port of the OPTi 82C802G of
  86Box (src/chipset/opti895.c, which emulates the 82C802G and the 82C895
  with the same code) and of the port 92h register 86Box adds with it
  (src/port_92.c). tests/chipset runs the two side by side: the plugin does
  what 86Box's C code does, except for what is listed under "Differences".

  Original code (86Box, https://86box.net/, GNU GPL version 2 or later):
    opti895.c: Copyright 2008-2020 Tiseno100.
               Copyright 2016-2020 Miran Grca, <mgrca8@gmail.com>.
    port_92.c: Copyright 2019 Miran Grca, <mgrca8@gmail.com>.

  Lua port and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The 82C802G is a 486 chipset (VESA local bus, with power management: the
  "Green PC" of its name). MetaPC runs the boards with it that the board
  search finds on The Retro Web (such as the IBM PS/ValuePoint 433DX/Sp)
  with their own BIOS, on its "OPTi 82C802G board" hardware, which is only
  that: this chipset in a 486 AT. It is programmed through ports 22h to
  24h: 22h takes the number of a register, 24h reads or writes registers
  20h-2Fh (but 2Ch)
  and E0h-EFh, 23h register 01h. Ports E1h and E2h are two scratch registers
  of their own, and port 92h has the fast A20 gate (bit 1) and the fast CPU
  reset (bit 0).

    21h  bit 4: the external (board) cache on or off
    22h  bit 7: F0000h-FFFFFh read from the BIOS ROM and written to the RAM
         below it (set), or read from that RAM and not written (clear);
         bits 4 and 3: shadow RAM at D0000h-DFFFFh / E0000h-EFFFFh write
         protected
    23h  shadow RAM at D0000h-EFFFFh, one bit per 16 KB
    26h  shadow RAM at C0000h-CFFFFh, one bit per 16 KB (bits 3-0); bit 5:
         that shadow RAM write protected; bits 7 and 6: where writes to the
         areas without shadow RAM go
    2Dh  which areas without shadow RAM the bus decodes
    E0h, E1h  power management: bit 0 of E0h enables it, and writing bit 3
         of E1h then forces the "green" (power saving) mode, which E0h
         reports in its bit 0

  The other registers (wait states, DRAM, non-cacheable areas, the rest of
  power management) are stored and read back.

  Differences from 86Box

  - The power management does not raise an SMI: forcing the green mode
    only sets the bit E0h reports. 86Box raises one and runs the BIOS's
    SMM code from SMRAM, RAM at B0000h that the chipset shows at 30000h
    (register 24h, bit 7, shows it outside SMM too). MetaPC cannot move
    RAM to another address in SMM, so the plugin leaves SMRAM out and
    raises no SMI that would run code that is not there.
  - Register 25h, bits 1-0 (the ISA bus clock: CPU bus / 6, 5, 4 or 3) is
    stored but does not change the ISA bus speed, which MetaPC fixes per
    machine.
  - "Read from the bus, or from whatever answers" (86Box's EXTANY states)
    is MetaPC's EXTERNAL: in MetaPC the ROMs are on the bus.
  - The fast reset of port 92h resets the CPU at once, as the chipsets in
    MetaPC's C code do, where 86Box waits for a timer.
]]

local bit = require("bit")
local band, bor, lshift, rshift = bit.band, bit.bor, bit.lshift, bit.rshift

-- Bits that can be written in registers 20h-2Fh (2Ch is not there).
local masks = { [0] = 0x3f, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xfe,
                0xe3, 0xff, 0xe3, 0xff, 0x00, 0xff, 0xff, 0xff }

-- The registers after a reset; the others are 0.
local defaults = {
        [0x01] = 0xc0,
        [0x22] = 0xe4, [0x25] = 0x7c, [0x26] = 0x10, [0x27] = 0xde,
        [0x28] = 0xf8, [0x29] = 0x10, [0x2a] = 0xe0, [0x2b] = 0x10,
        [0x2d] = 0xc0,
        [0xe8] = 0x08, [0xe9] = 0x08, [0xeb] = 0xff, [0xef] = 0x41,
}

local function is_reg24(index)
        return (index >= 0x20 and index <= 0x2f and index ~= 0x2c) or (index >= 0xe0 and index <= 0xef)
end

return {
        name = "opti802g",
        kind = "chipset",
        api = 1,
        description = "OPTi 82C802G GREEN PC system controller (486 boards from The Retro Web)",
        implements = { "opti802g" },

        init = function(api)
                local B = pcem.bind(api.board)
                local S = api.mem_state
                local io = api.io

                local regs = {}
                local scratch = {}
                local index, forced_green = 0, 0
                local p92_reg, alt_reset = 0, 0

                -- Where reads and writes of the BIOS area and of the
                -- C0000h-EFFFFh areas go (opti895_recalc in 86Box).
                local function recalc()
                        if band(regs[0x22], 0x80) ~= 0 then
                                B.mem_set_mem_state(0xf0000, 0x10000, S.READ_EXTERNAL + S.WRITE_INTERNAL)
                        else
                                B.mem_set_mem_state(0xf0000, 0x10000, S.READ_INTERNAL + S.WRITE_DISABLED)
                        end

                        for i = 0, 7 do
                                local base = 0xd0000 + lshift(i, 14)
                                local protect = band(regs[0x22], base >= 0xe0000 and 0x08 or 0x10) ~= 0
                                local decoded = band(regs[0x2d], lshift(1, rshift(i, 1) + 2)) ~= 0
                                local state

                                if band(regs[0x23], lshift(1, i)) ~= 0 then
                                        state = S.READ_INTERNAL + (protect and S.WRITE_DISABLED or S.WRITE_INTERNAL)
                                else
                                        state = S.READ_EXTERNAL -- EXTANY when decoded, in 86Box
                                        if band(regs[0x26], 0x40) ~= 0 then
                                                state = state + (protect and S.WRITE_DISABLED or S.WRITE_INTERNAL)
                                        else
                                                state = state + S.WRITE_EXTERNAL -- EXTANY when bit 7 and decoded
                                        end
                                end
                                B.mem_set_mem_state(base, 0x4000, state)
                        end

                        for i = 0, 3 do
                                local base = 0xc0000 + lshift(i, 14)
                                local protect = band(regs[0x26], 0x20) ~= 0
                                local state

                                if band(regs[0x26], lshift(1, i)) ~= 0 then
                                        state = S.READ_INTERNAL + (protect and S.WRITE_DISABLED or S.WRITE_INTERNAL)
                                else
                                        state = S.READ_EXTERNAL
                                        if band(regs[0x26], 0x40) ~= 0 then
                                                state = state + (protect and S.WRITE_DISABLED or S.WRITE_INTERNAL)
                                        else
                                                state = state + S.WRITE_EXTERNAL
                                        end
                                end
                                B.mem_set_mem_state(base, 0x4000, state)
                        end

                        B.flushmmucache_nopc()
                end

                local function write(port, val)
                        if port == 0x22 then
                                index = val
                        elseif port == 0x23 then
                                if index == 0x01 then
                                        regs[0x01] = val
                                end
                        elseif port == 0x24 then
                                if not is_reg24(index) then
                                        return
                                end
                                if index > 0x2f then
                                        regs[index] = val
                                elseif index == 0x28 then
                                        regs[index] = bor(band(val, masks[index - 0x20]), 0x18)
                                else
                                        regs[index] = band(val, masks[index - 0x20])
                                end

                                if index == 0x21 then
                                        B.cpu_cache_ext_enabled[0] = band(regs[0x21], 0x10) ~= 0 and 1 or 0
                                        B.cpu_update_waitstates()
                                elseif index == 0x22 or index == 0x23 or index == 0x26 or index == 0x2d then
                                        recalc()
                                elseif index == 0xe0 then
                                        if band(val, 0x01) == 0 then
                                                forced_green = 0
                                        end
                                elseif index == 0xe1 then
                                        if band(val, 0x08) ~= 0 and band(regs[0xe0], 0x01) ~= 0 then
                                                forced_green = 1 -- 86Box also raises an SMI here
                                        end
                                end
                        elseif port == 0xe1 or port == 0xe2 then
                                scratch[port] = val
                        end
                end

                local function read(port)
                        if port == 0x23 then
                                if index == 0x01 then
                                        return regs[0x01]
                                end
                        elseif port == 0x24 then
                                if is_reg24(index) then
                                        local ret = regs[index]
                                        if index == 0x28 then
                                                ret = bor(ret, 0x18)
                                        elseif index == 0xe0 then
                                                -- bit 3: not in SMM (never, in MetaPC); bit 0: green mode forced
                                                ret = bor(band(ret, 0xf6), 0x08, forced_green)
                                        end
                                        return ret
                                end
                        elseif port == 0xe1 or port == 0xe2 then
                                return scratch[port]
                        end
                        return 0xff
                end

                -- Port 92h (port_92.c in 86Box, without its options).
                local function write92(port, val)
                        p92_reg = band(val, 0x03)
                        if band(bit.bxor(B.mem_a20_alt[0], val), 2) ~= 0 then
                                B.mem_a20_alt[0] = bor(band(B.mem_a20_alt[0], 0xfd), band(val, 2))
                                B.mem_a20_recalc()
                        end
                        if band(bit.bnot(alt_reset), val, 1) ~= 0 then
                                B.softresetx86()
                                B.cpu_set_edx()
                                B.flushmmucache()
                        end
                        alt_reset = band(val, 1)
                end

                local function read92(port)
                        return bor(band(p92_reg, 0xfc), band(B.mem_a20_alt[0], 2), alt_reset)
                end

                return {
                        start = function()
                                for c = 0, 255 do
                                        regs[c] = defaults[c] or 0
                                end
                                scratch[0xe1], scratch[0xe2] = 0xff, 0xff
                                index, forced_green = 0, 0
                                p92_reg, alt_reset = 0, 0
                                B.mem_a20_alt[0] = 0
                                B.mem_a20_recalc()

                                io.sethandler(0x22, 3, { inb = read, outb = write })
                                io.sethandler(0xe1, 2, { inb = read, outb = write })
                                io.sethandler(0x92, 1, { inb = read92, outb = write92 })
                                recalc()
                        end,
                }
        end,
}
