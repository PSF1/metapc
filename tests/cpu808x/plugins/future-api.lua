-- Test plugin: needs a plugin API newer than MetaPC has, so it is refused.
return {
        name = "test-future-api",
        kind = "cpu",
        api = 999,
        models = { { table = "8088", like = "8088/8", name = "Future/8" } },
        init = function(api) return function(cycles) end end,
}
