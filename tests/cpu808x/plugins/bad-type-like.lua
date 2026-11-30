-- Test plugin: a type set up like a type MetaPC does not have, so it is
-- refused.
return {
        name = "test-bad-type-like",
        kind = "cpu",
        api = 2,
        types = { { name = "TZ80", like = "Z80" } },
        implements = { "TZ80" },
        init = function(api) return function(cycles) end end,
}
