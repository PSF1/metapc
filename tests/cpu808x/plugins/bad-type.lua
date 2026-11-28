-- Test plugin: names a CPU type that does not exist, so it is refused and
-- adds nothing.
return {
        name = "test-bad-type",
        kind = "cpu",
        api = 1,
        implements = { "Z80" },
        models = { { table = "8088", like = "8088/8", name = "Bad/8" } },
        init = function(api) return function(cycles) end end,
}
