-- Test plugin: its second model copies a model that does not exist, so it
-- is refused; the first one stays in the table and runs like the other
-- 8088 models.
return {
        name = "test-bad-model",
        kind = "cpu",
        api = 1,
        models = {
                { table = "8088", like = "8088/4.77", name = "Half/5" },
                { table = "8088", like = "8088/99", name = "Never/99" },
        },
        init = function(api) return function(cycles) end end,
}
