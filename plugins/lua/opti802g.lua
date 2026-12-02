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
    24h  bits 6-4 and 2-0: the DRAM banks, see "DRAM banks" below
    E0h, E1h  power management: bit 0 of E0h enables it, and writing bit 3
         of E1h then forces the "green" (power saving) mode, which E0h
         reports in its bit 0

  The other registers (wait states, DRAM timing, non-cacheable areas, the
  rest of power management) are stored and read back.

  DRAM banks

  The board has up to eight banks of DRAM, each 1, 4 or 16 MB (256K, 1M or
  4M chips); register 24h says which sizes the chipset decodes, and it puts
  the banks one after another in the address space. A BIOS finds out what
  is there by setting the biggest configuration (eight 16 MB banks, 46h)
  and seeing where each bank repeats: a 4 MB bank decoded as 16 MB shows
  up four times. It then sets the configuration of what it found. MetaPC's
  RAM is one block with no banks, which a BIOS sizing it this way takes
  for a 16 MB bank whatever the machine has.

  So the plugin splits the machine's RAM into banks as a real board could
  have it (fewest banks, from bank 0 on: 8 MB is two 4 MB banks), and while
  register 24h decodes other banks than those it shows the RAM through RAM
  windows (api.board.mem_window): each decoded bank shows the RAM of the
  bank that is there, repeated, or nothing if there is none. When 24h
  matches the banks, as once the BIOS has set it up, there are no windows
  and the RAM is MetaPC's usual one. With a size no configuration gives
  (such as 3 MB), or a value of 24h not in the table, the RAM is left as
  it is.

  The table of what each value of 24h decodes comes from the IBM
  PS/ValuePoint BIOS (LDJT80A, the table its memory sizing looks up, at
  F000:2582h), as no datasheet was at hand: values no IBM board uses are
  missing from it.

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
  - The DRAM banks of register 24h are decoded (86Box stores the register
    only): see "DRAM banks".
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

-- Register 24h (bits 6-4 and 2-0) -> the banks it decodes: two bits per
-- bank, bank 0 in bits 15-14, each 0 (none), 1 (1 MB), 2 (4 MB) or 3 (16 MB).
local bank_configs = {
        [0x00] = 0x5000, [0x01] = 0x5500, [0x02] = 0x8000, [0x03] = 0x5800,
        [0x04] = 0x8800, [0x05] = 0xa000, [0x06] = 0x5a00, [0x07] = 0x8a00,
        [0x10] = 0xaa00, [0x11] = 0xc000, [0x12] = 0xcc00, [0x13] = 0xf000,
        [0x14] = 0xff00, [0x15] = 0x55a0, [0x16] = 0x55aa, [0x17] = 0x58a0,
        [0x20] = 0x58aa, [0x21] = 0x88a0, [0x22] = 0x88aa, [0x23] = 0x5aa0,
        [0x24] = 0x5aaa, [0x25] = 0x8aa0, [0x26] = 0x8aaa, [0x27] = 0xaaa0,
        [0x30] = 0xaaaa, [0x31] = 0x88c0, [0x32] = 0x88cc, [0x33] = 0xaac0,
        [0x34] = 0xaacc, [0x35] = 0xccc0, [0x36] = 0xcccc, [0x37] = 0x88f0,
        [0x40] = 0x88ff, [0x41] = 0xaaf0, [0x42] = 0xaaff, [0x43] = 0xccf0,
        [0x44] = 0xccff, [0x45] = 0xfff0, [0x46] = 0xffff, [0x47] = 0x5550,
        [0x50] = 0x5555, [0x51] = 0x8880, [0x52] = 0x8888, [0x57] = 0x8c00,
        [0x62] = 0x88c8, [0x63] = 0x8ccc, [0x64] = 0x8cc0, [0x65] = 0x8fff,
        [0x66] = 0x8fcc, [0x67] = 0x8ffc,
}

local MB = 0x100000
local bank_bytes = { [0] = 0, MB, 4 * MB, 16 * MB }

local function bank_size(config, bank)
        return bank_bytes[band(rshift(config, 14 - 2 * bank), 3)]
end

-- The banks a board with this much RAM has: of the configurations the
-- chipset decodes that hold exactly that, the one with the fewest banks,
-- then the one with no empty bank between two others. nil if none.
local function installed_banks(kb)
        local best, best_count, best_gaps
        for _, config in pairs(bank_configs) do
                local total, count, gaps, seen_empty = 0, 0, 0, false
                for bank = 0, 7 do
                        local size = bank_size(config, bank)
                        total = total + size
                        if size > 0 then
                                count = count + 1
                                if seen_empty then
                                        gaps = gaps + 1
                                end
                        else
                                seen_empty = true
                        end
                end
                if total == kb * 1024 and
                   (not best or count < best_count or (count == best_count and
                    (gaps < best_gaps or (gaps == best_gaps and config > best)))) then
                        best, best_count, best_gaps = config, count, gaps
                end
        end
        return best
end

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

                local installed -- the machine's banks (see installed_banks), or nil

                -- The RAM windows for the banks register 24h decodes (see
                -- "DRAM banks"): window k for decoded bank k, window 8 for
                -- the RAM past the last decoded bank.
                local function banks_recalc()
                        local decoded = bank_configs[band(regs[0x24], 0x77)]

                        for w = 0, 8 do
                                B.mem_window(w, 0, 0, 0, 0)
                        end
                        if installed and decoded and decoded ~= installed then
                                local addr, ram_offset = 0, 0
                                for bank = 0, 7 do
                                        local size = bank_size(decoded, bank)
                                        local have = bank_size(installed, bank)
                                        if size > 0 then
                                                B.mem_window(bank, addr, size, have > 0 and ram_offset or 0, have)
                                                addr = addr + size
                                        end
                                        ram_offset = ram_offset + have
                                end
                                if addr < ram_offset then
                                        B.mem_window(8, addr, ram_offset - addr, 0, 0)
                                end
                        end
                        -- (changing the windows forgets the CPU's address translations)
                end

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
                                elseif index == 0x24 then
                                        banks_recalc()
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
                                installed = installed_banks(B.mem_size[0])

                                io.sethandler(0x22, 3, { inb = read, outb = write })
                                io.sethandler(0xe1, 2, { inb = read, outb = write })
                                io.sethandler(0x92, 1, { inb = read92, outb = write92 })
                                recalc()
                                banks_recalc()
                        end,
                }
        end,
}
