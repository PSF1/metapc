#ifndef _LUA_ENGINE_H_
#define _LUA_ENGINE_H_

/*Lua component plugins.

  A component plugin is a plain-text .lua file run by LuaJIT. The file returns
  a table that describes the component:

        return {
                name = "808x",          -- shown in the log
                kind = "cpu808x",       -- which part of the emulator it provides
                description = "...",
                init = function(bridge, cdef, layout) ... end,
        }

  Each plugin gets a Lua state of its own. The engine calls init() with a
  pointer to a bridge structure (the C state and functions the component may
  use, to be cast with the LuaJIT FFI), the C declarations of that structure
  (a string for ffi.cdef) and a table of sizes and offsets the plugin checks
  its view of the structures against. What init() returns depends on the kind.

  Plugins are plain files, never built into the executable, so they can be
  read and used as a starting point for new ones. They are looked for in:

    1. the "lua" folder of the user's plugin path (~/.pcem/plugins/lua),
    2. the "plugins/lua" folder installed with MetaPC (next to the
       executable on Windows, share/pcem/plugins/lua on Linux, the app
       bundle's Resources on macOS).

  For each kind only the first plugin found is used, so a user plugin
  replaces the one that ships with MetaPC.*/

/*Load the Lua plugins from the folders above.*/
void lua_engine_load_plugins(void);

struct lua_State;

/*Run a plugin file in a new Lua state and leave the table it returns on the
  stack. Returns the state, or NULL with the reason logged.*/
struct lua_State *lua_engine_open_plugin(const char *path);

#endif /* _LUA_ENGINE_H_ */
