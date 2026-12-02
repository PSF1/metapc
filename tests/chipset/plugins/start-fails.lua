-- Loaded, but start() fails after setting a port: the port is taken out
-- and the chipset is set up by its C code.
return {
        name = "start-fails", kind = "chipset", api = 1,
        implements = { "opti495" },
        init = function(api)
                return function()
                        api.io.sethandler(0x22, 1, { inb = function() return 0 end })
                        error("start fails on purpose")
                end
        end,
}
