/*
  Creating the Lua state of a component plugin and running its file.
  Kept apart from lua-engine.c so the tests can load plugins without the
  rest of the emulator.
*/
#include <stdio.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include "lua-engine.h"

#include <pcem/logging.h>

#ifndef PCEM_VERSION_STRING
#define PCEM_VERSION_STRING "test"
#endif

static int lua_pcem_log(lua_State *L) {
        pclog("%s\n", luaL_checkstring(L, 1));
        return 0;
}

/*A new state with the standard libraries and the small "pcem" table every
  plugin can use.*/
static lua_State *new_state(void) {
        lua_State *L = luaL_newstate();

        if (!L)
                return NULL;
        luaL_openlibs(L);
        lua_newtable(L);
        lua_pushcfunction(L, lua_pcem_log);
        lua_setfield(L, -2, "log");
        lua_pushstring(L, PCEM_VERSION_STRING);
        lua_setfield(L, -2, "version");
        lua_setglobal(L, "pcem");
        return L;
}

lua_State *lua_engine_open_plugin(const char *path) {
        lua_State *L = new_state();

        if (!L) {
                pclog("Lua plugin %s: cannot create a Lua state\n", path);
                return NULL;
        }
        if (luaL_loadfile(L, path) || lua_pcall(L, 0, 1, 0)) {
                pclog("Lua plugin %s: %s\n", path, lua_tostring(L, -1));
                lua_close(L);
                return NULL;
        }
        if (!lua_istable(L, -1)) {
                pclog("Lua plugin %s: the file must return a table describing the component\n", path);
                lua_close(L);
                return NULL;
        }
        return L;
}
