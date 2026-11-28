-- Test plugin: claims the 8088, which the 808x plugin loaded first already runs.
return {
        name = "test-claims-8088",
        kind = "cpu",
        api = 1,
        implements = { "8088", "286" },
        init = function(api) return function(cycles) end end,
}
