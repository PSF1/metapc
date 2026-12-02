/*
  I/O ports handled by Lua functions (api.io, see lua-io.h).

  io_sethandler() takes C functions and one pointer for them. Each handler a
  plugin sets is a record holding its Lua functions (as registry
  references); the C functions below, given the record as that pointer,
  call the Lua function for the access with lua_pcall.

  The plugin's state is not the one a Lua CPU core runs on (every plugin has
  its own), so a port access made from code a CPU core has compiled can call
  into it.
*/
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "ibm.h"
#include "io.h"
#include "lua-io.h"

#include <pcem/logging.h>

#define MAX_OWNERS 32
#define MAX_HANDLERS 256

enum { IO_INB, IO_INW, IO_INL, IO_OUTB, IO_OUTW, IO_OUTL, IO_FUNCS };

static const char *const func_names[IO_FUNCS] = {"inb", "inw", "inl", "outb", "outw", "outl"};

typedef struct lua_io_owner_t {
        lua_State *L;
        char name[64];
        int failed;
} lua_io_owner_t;

typedef struct lua_io_handler_t {
        int owner; /*-1: free*/
        uint16_t base;
        int size;
        int ref[IO_FUNCS]; /*LUA_NOREF for the accesses it does not handle*/
} lua_io_handler_t;

static lua_io_owner_t owners[MAX_OWNERS];
static int owner_count;
static lua_io_handler_t handlers[MAX_HANDLERS];
static int handlers_ready;

static void init_handlers(void) {
        int c;

        if (handlers_ready)
                return;
        for (c = 0; c < MAX_HANDLERS; c++)
                handlers[c].owner = -1;
        handlers_ready = 1;
}

static int find_owner(lua_State *L) {
        int c;

        for (c = 0; c < owner_count; c++)
                if (owners[c].L == L)
                        return c;
        return -1;
}

/*Call the handler's function f with the port (and the value written, for
  out). Leaves the result on the stack and returns 1, or returns 0 when the
  plugin has failed (now or before).*/
static int call(lua_io_handler_t *h, int f, uint16_t port, int has_val, uint32_t val) {
        lua_io_owner_t *o = &owners[h->owner];
        lua_State *L = o->L;

        if (o->failed)
                return 0;
        lua_rawgeti(L, LUA_REGISTRYINDEX, h->ref[f]);
        lua_pushinteger(L, port);
        if (has_val)
                lua_pushnumber(L, (lua_Number)val);
        if (lua_pcall(L, has_val ? 2 : 1, has_val ? 0 : 1, 0)) {
                pclog("Lua plugin %s: the %s handler of port %04X failed: %s\n", o->name, func_names[f], port,
                      lua_tostring(L, -1));
                pclog("Lua plugin %s: its ports do nothing from now on\n", o->name);
                lua_pop(L, 1);
                o->failed = 1;
                return 0;
        }
        return 1;
}

static uint32_t call_in(void *priv, int f, uint16_t port, uint32_t none) {
        lua_io_handler_t *h = priv;
        lua_State *L;
        uint32_t v = none;

        if (!call(h, f, port, 0, 0))
                return none;
        L = owners[h->owner].L;
        /*Through a double: lua_Integer is 32 bits wide on 32-bit hosts.*/
        if (lua_isnumber(L, -1))
                v = (uint32_t)(int64_t)lua_tonumber(L, -1);
        lua_pop(L, 1);
        return v;
}

static uint8_t io_inb(uint16_t port, void *priv) { return call_in(priv, IO_INB, port, 0xff); }
static uint16_t io_inw(uint16_t port, void *priv) { return call_in(priv, IO_INW, port, 0xffff); }
static uint32_t io_inl(uint16_t port, void *priv) { return call_in(priv, IO_INL, port, 0xffffffff); }
static void io_outb(uint16_t port, uint8_t val, void *priv) { call(priv, IO_OUTB, port, 1, val); }
static void io_outw(uint16_t port, uint16_t val, void *priv) { call(priv, IO_OUTW, port, 1, val); }
static void io_outl(uint16_t port, uint32_t val, void *priv) { call(priv, IO_OUTL, port, 1, val); }

/*Set or take out the handler's C functions in the port tables.*/
static void install(lua_io_handler_t *h, int set) {
        void (*f)(uint16_t base, int size, uint8_t (*inb)(uint16_t, void *), uint16_t (*inw)(uint16_t, void *),
                  uint32_t (*inl)(uint16_t, void *), void (*outb)(uint16_t, uint8_t, void *),
                  void (*outw)(uint16_t, uint16_t, void *), void (*outl)(uint16_t, uint32_t, void *),
                  void *priv) = set ? io_sethandler : io_removehandler;

        f(h->base, h->size, h->ref[IO_INB] != LUA_NOREF ? io_inb : NULL, h->ref[IO_INW] != LUA_NOREF ? io_inw : NULL,
          h->ref[IO_INL] != LUA_NOREF ? io_inl : NULL, h->ref[IO_OUTB] != LUA_NOREF ? io_outb : NULL,
          h->ref[IO_OUTW] != LUA_NOREF ? io_outw : NULL, h->ref[IO_OUTL] != LUA_NOREF ? io_outl : NULL, h);
}

static void free_handler(lua_io_handler_t *h) {
        lua_State *L = owners[h->owner].L;
        int f;

        install(h, 0);
        for (f = 0; f < IO_FUNCS; f++)
                luaL_unref(L, LUA_REGISTRYINDEX, h->ref[f]);
        h->owner = -1;
}

/*api.io.sethandler(base, size, {inb = f, ...}): returns the handler's
  number, for removehandler.*/
static int api_sethandler(lua_State *L) {
        int owner = (int)lua_tointeger(L, lua_upvalueindex(1));
        lua_Integer base = luaL_checkinteger(L, 1), size = luaL_checkinteger(L, 2);
        lua_io_handler_t *h = NULL;
        int c, f, any = 0;

        luaL_checktype(L, 3, LUA_TTABLE);
        if (base < 0 || size < 1 || base + size > 0x10000)
                return luaL_error(L, "io.sethandler: ports %d to %d are not in 0-FFFFh", (int)base, (int)(base + size - 1));
        for (c = 0; c < MAX_HANDLERS; c++) {
                if (handlers[c].owner < 0) {
                        h = &handlers[c];
                        break;
                }
        }
        if (!h)
                return luaL_error(L, "io.sethandler: too many port handlers (%d for all plugins)", MAX_HANDLERS);
        for (f = 0; f < IO_FUNCS; f++) {
                lua_getfield(L, 3, func_names[f]);
                if (!lua_isnil(L, -1) && !lua_isfunction(L, -1))
                        return luaL_error(L, "io.sethandler: %s must be a function", func_names[f]);
                lua_pop(L, 1);
        }
        for (f = 0; f < IO_FUNCS; f++) {
                lua_getfield(L, 3, func_names[f]);
                if (lua_isfunction(L, -1)) {
                        h->ref[f] = luaL_ref(L, LUA_REGISTRYINDEX);
                        any = 1;
                } else {
                        lua_pop(L, 1);
                        h->ref[f] = LUA_NOREF;
                }
        }
        if (!any)
                return luaL_error(L, "io.sethandler: no handler functions given (inb, outb, ...)");
        h->owner = owner;
        h->base = (uint16_t)base;
        h->size = (int)size;
        install(h, 1);
        lua_pushinteger(L, h - handlers);
        return 1;
}

static int api_removehandler(lua_State *L) {
        int owner = (int)lua_tointeger(L, lua_upvalueindex(1));
        lua_Integer c = luaL_checkinteger(L, 1);

        if (c < 0 || c >= MAX_HANDLERS || handlers[c].owner != owner)
                return luaL_error(L, "io.removehandler: %d is not a handler this plugin has set", (int)c);
        free_handler(&handlers[c]);
        return 0;
}

void lua_io_push(lua_State *L, const char *name) {
        int owner;

        init_handlers();
        owner = find_owner(L);
        if (owner < 0) {
                if (owner_count >= MAX_OWNERS) {
                        luaL_error(L, "too many plugins use I/O ports");
                        return;
                }
                owner = owner_count++;
                owners[owner].L = L;
        }
        /*A state found here may be a new one at the address of a plugin
          that was refused and closed: start it afresh.*/
        owners[owner].failed = 0;
        snprintf(owners[owner].name, sizeof(owners[owner].name), "%s", name);
        lua_newtable(L);
        lua_pushinteger(L, owner);
        lua_pushcclosure(L, api_sethandler, 1);
        lua_setfield(L, -2, "sethandler");
        lua_pushinteger(L, owner);
        lua_pushcclosure(L, api_removehandler, 1);
        lua_setfield(L, -2, "removehandler");
}

void lua_io_release(lua_State *L) {
        int owner = find_owner(L), c;

        if (owner < 0)
                return;
        for (c = 0; c < MAX_HANDLERS; c++)
                if (handlers[c].owner == owner)
                        free_handler(&handlers[c]);
        owners[owner].failed = 0;
}

int lua_io_failed(lua_State *L) {
        int owner = find_owner(L);

        return owner >= 0 && owners[owner].failed;
}
