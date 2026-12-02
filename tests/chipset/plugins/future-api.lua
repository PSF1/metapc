-- Refused: needs a newer chipset plugin API than this MetaPC has.
return {
        name = "future-api", kind = "chipset", api = 99,
        implements = { "opti495" },
        init = function(api) return { start = function() end } end,
}
