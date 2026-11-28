# Lua plugins in development

Plugins here are not installed with MetaPC: they work, but are not ready to
replace the C code they stand in for. The tests use them from here.

- `k6.lua`: the AMD K6-2+ core. Behaves like the C core (tests/cpu386 checks
  it against the C interpreter on random programs), but still runs every
  instruction through the C instruction functions, so it is slower than the
  C dynarec. It moves to `plugins/lua` once it translates blocks to Lua and
  is faster.

To try one in the emulator, copy it to the `lua` folder of your plugin path
(`~/.pcem/plugins/lua`).
