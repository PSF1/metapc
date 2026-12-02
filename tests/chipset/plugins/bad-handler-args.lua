-- Loaded, but start() gives io.sethandler a handler that is not a
-- function: start() fails and the C code sets the chipset up.
return {
        name = "bad-handler-args", kind = "chipset", api = 1,
        implements = { "opti495" },
        init = function(api)
                return function()
                        api.io.sethandler(0x22, 1, { outb = 42 })
                end
        end,
}
