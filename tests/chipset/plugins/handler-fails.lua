-- Loaded and started, but its write handler fails: the ports then do
-- nothing and the next start goes to the C code.
return {
        name = "handler-fails", kind = "chipset", api = 1,
        implements = { "opti495" },
        init = function(api)
                local h = { inb = function() return 0x12 end, outb = function() error("write fails on purpose") end }
                return function()
                        api.io.sethandler(0x22, 1, h)
                        api.io.sethandler(0x24, 1, h)
                end
        end,
}
