--[[
  opti495.lua - OPTi 82C495 system controller for MetaPC, as a Lua component
  plugin.

  A port of src/models/opti495.c, the chipset of the AMI 386DX and MR 386DX
  machines: it behaves the same, register for register (tests/chipset
  checks the two against each other). It is the first chipset plugin and
  the example to start from for others.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  Lua port and MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).

  ---------------------------------------------------------------------------

  What it does

  The chipset is programmed through two ports: 22h takes the number of a
  configuration register, 24h reads or writes that register. Registers
  20h-2Ch hold what is written to them (the others read FFh and ignore
  writes). Two of them do something in the emulator:

    21h  bit 4: the external (board) cache on or off
    22h  bit 7: where F0000h-FFFFFh is read from and written to: set (the
         state after reset), reads from the BIOS ROM and writes into the
         RAM below it; clear, reads from that RAM (the BIOS copied there:
         shadow RAM) and ignores writes

  The rest (wait states, DRAM banks, the other shadow areas, non-cacheable
  blocks) is stored and read back but does not change the emulation, as in
  the C code. See the end of src/models/opti495.c for what each register
  means on the real chip.

  As in the C code, the registers keep their values when the machine is
  reset, except register 22h, which goes back to 80h.
]]

local bit = require("bit")
local band = bit.band

return {
        name = "opti495",
        kind = "chipset",
        api = 1,
        description = "OPTi 82C495 system controller (AMI 386DX, MR 386DX)",
        implements = { "opti495" },

        init = function(api)
                local B = pcem.bind(api.board)
                local S = api.mem_state
                local io = api.io

                local regs = {} -- registers 20h-2Ch, at 0-12
                for c = 0, 15 do
                        regs[c] = 0
                end
                local index = 0 -- the register port 22h selected

                local function write(port, val)
                        if port == 0x22 then
                                index = val
                        elseif port == 0x24 and index >= 0x20 and index <= 0x2c then
                                regs[index - 0x20] = val
                                if index == 0x21 then
                                        B.cpu_cache_ext_enabled[0] = band(val, 0x10)
                                        B.cpu_update_waitstates()
                                elseif index == 0x22 then
                                        if band(val, 0x80) == 0 then
                                                B.mem_set_mem_state(0xf0000, 0x10000, S.READ_INTERNAL + S.WRITE_DISABLED)
                                        else
                                                B.mem_set_mem_state(0xf0000, 0x10000, S.READ_EXTERNAL + S.WRITE_INTERNAL)
                                        end
                                end
                        end
                end

                local function read(port)
                        if port == 0x24 and index >= 0x20 and index <= 0x2c then
                                return regs[index - 0x20]
                        end
                        return 0xff
                end

                return {
                        start = function()
                                io.sethandler(0x22, 1, { inb = read, outb = write })
                                io.sethandler(0x24, 1, { inb = read, outb = write })
                                regs[0x22 - 0x20] = 0x80
                        end,
                }
        end,
}
