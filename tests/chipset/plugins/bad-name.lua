-- Refused: implements a chipset MetaPC has no hook for.
return {
        name = "bad-name", kind = "chipset", api = 1,
        implements = { "no-such-chipset" },
        init = function(api) return { start = function() end } end,
}
