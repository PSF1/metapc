-- Test plugin: defines a CPU type of its own, set up like the 8088, and a
-- model of that type, which runs on this plugin and sees its type in
-- api.cpu().
return {
        name = "test-new-type",
        kind = "cpu",
        api = 2,
        types = { { name = "T8088", like = "8088" } },
        implements = { "T8088" },
        models = {
                { table = "8088", like = "8088/8", name = "TType/8", type = "T8088" },
        },
        init = function(api)
                local M = pcem.bind(api.machine)
                return function(cycles)
                        local name, type = api.cpu()
                        assert(name == "TType/8" and type == "T8088", "api.cpu() gave " .. tostring(name) .. " " .. tostring(type))
                        M.ins[0] = M.ins[0] + cycles
                end
        end,
}
