/*
  Creating the Lua state of a component plugin and running its file.
  Kept apart from lua-engine.c so the tests can load plugins without the
  rest of the emulator.
*/
#include <stdint.h>
#include <stdio.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include "lua-engine.h"
#include "lua-bridge.h"

#include <pcem/logging.h>

#ifndef PCEM_VERSION_STRING
#define PCEM_VERSION_STRING "test"
#endif

static int lua_pcem_log(lua_State *L) {
        pclog("%s\n", luaL_checkstring(L, 1));
        return 0;
}

/*pcem.bind(part): declare a part's C types, check that the FFI lays them out
  as the C compiler did, and return the part's structure as a cdata pointer.*/
static const char bind_lua[] =
        "local ffi = require('ffi')\n"
        "function pcem.bind(part)\n"
        "        ffi.cdef(part.cdef)\n"
        "        for name, value in pairs(part.layout) do\n"
        "                local t, field = name:match('^([^.]+)%.(.+)$')\n"
        "                local got\n"
        "                if t then got = ffi.offsetof(t, field) else got = ffi.sizeof(name) end\n"
        "                if got ~= value then\n"
        "                        error(string.format('%s is %s in C but %s in the declarations given to Lua (%s)',\n"
        "                                name, tostring(value), tostring(got), part.type), 2)\n"
        "                end\n"
        "        end\n"
        "        return ffi.cast(part.type, part.ptr)\n"
        "end\n";

void lua_bridge_push_part(lua_State *L, const char *type, void *ptr, const char *cdef, void (*push_layout)(lua_State *L)) {
        lua_newtable(L);
        lua_pushstring(L, type);
        lua_setfield(L, -2, "type");
        /*An address as a number, not a light userdata: older LuaJIT builds on
          ARM64 Linux only take 47-bit light userdata and panic on the higher
          addresses there. A double holds any 48-bit address exactly, and
          ffi.cast() turns it into the pointer.*/
        lua_pushnumber(L, (lua_Number)(uintptr_t)ptr);
        lua_setfield(L, -2, "ptr");
        lua_pushstring(L, cdef);
        lua_setfield(L, -2, "cdef");
        push_layout(L);
        lua_setfield(L, -2, "layout");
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
        if (luaL_dostring(L, bind_lua)) {
                pclog("Lua: cannot set up pcem.bind: %s\n", lua_tostring(L, -1));
                lua_close(L);
                return NULL;
        }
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
