-- Test plugin: adds a model to the 8088 table and runs only that model.
-- exec adds the cycles it is given to the instruction counter, and fails
-- when given 13 cycles, so the test can see it run and see it dropped.
return {
        name = "test-model",
        kind = "cpu",
        api = 1,
        models = {
                { table = "8088", like = "8088/8", name = "Test/9", speed = 9000000 },
        },
        init = function(api)
                local M = pcem.bind(api.machine)
                assert(api.version >= 1)
                return {
                        exec = function(cycles)
                                if cycles == 13 then error("asked to fail") end
                                local name, type = api.cpu()
                                assert(name == "Test/9" and type == "8088", "api.cpu() gave " .. tostring(name))
                                M.ins[0] = M.ins[0] + cycles
                        end,
                }
        end,
}
