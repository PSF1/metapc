#ifndef _LUA_ENGINE_H_
#define _LUA_ENGINE_H_

/*Lua component plugins.

  A component plugin is a plain-text .lua file run by LuaJIT. The file returns
  a table that describes the component:

        return {
                name = "opti495",       -- shown in the log
                kind = "chipset",       -- which part of the emulator it provides
                api = 1,                -- version of the plugin API it needs
                enabled = true,         -- false: not used (see below)
                description = "...",
                init = function(api) ... end,
        }

  enabled = false keeps a plugin out of use without removing it: the engine
  does not load it, and what it would stand in for runs on the C code as
  before. Changing it to true is all it takes to try the plugin. A plugin
  with no enabled field is enabled.

  Each plugin gets a Lua state of its own. The engine calls init() with the
  plugin API: a table with the parts of the emulator the component may use
  (see lua-bridge.h; pcem.bind(part) gives a part's C structure as a LuaJIT
  FFI pointer). What else the table has, and what init() returns, depends on
  the kind (for "chipset", see lua-chipset.c). CPU cores are C plugins
  (src/cplugin), not Lua ones.

  Plugins are plain files, never built into the executable, so they can be
  read and used as a starting point for new ones. They are looked for in:

    1. the "lua" folder of the user's plugin path (~/.pcem/plugins/lua),
    2. the "plugins/lua" folder installed with MetaPC (next to the
       executable on Windows, share/pcem/plugins/lua on Linux, the app
       bundle's Resources on macOS).

  A plugin replaces any plugin with the same file name in a folder later in
  the list, so a user's copy of a plugin replaces the one that ships with
  MetaPC (a copy with enabled = true turns on a plugin shipped disabled).*/

/*Load the Lua plugins from the folders above.*/
void lua_engine_load_plugins(void);

struct lua_State;

/*Run a plugin file in a new Lua state and leave the table it returns on the
  stack. Returns the state, or NULL with the reason logged.*/
struct lua_State *lua_engine_open_plugin(const char *path);

#endif /* _LUA_ENGINE_H_ */
