-- Refused: init() returns nothing to start.
return {
        name = "no-start", kind = "chipset", api = 1,
        implements = { "opti495" },
        init = function(api) return {} end,
}
