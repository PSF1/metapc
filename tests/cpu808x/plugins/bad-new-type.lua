-- Test plugin: a model of the T8088 type (set up like the 8088) copied from
-- an 8086 model, which the rest of MetaPC would set up differently, so it is
-- refused.
return {
        name = "test-bad-new-type",
        kind = "cpu",
        api = 2,
        types = { { name = "T8088", like = "8088" } },
        models = {
                { table = "8086", like = "8086/8", name = "TBad/8", type = "T8088" },
        },
        init = function(api) return function(cycles) end end,
}
