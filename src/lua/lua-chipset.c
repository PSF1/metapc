/*
  Motherboard chipsets written as Lua plugins (kind "chipset").

  A chipset plugin says which chipsets it stands in for:

    implements = { "opti495" }        chipsets it sets up instead of their
                                      C code (names in chipset_names below)

  init(api) gets the plugin API (see lua-bridge.h for the parts):

    api.version    API version (LUA_CHIPSET_API_VERSION)
    api.machine    memory, ports, interrupts, clock (lua-machine.c)
    api.board      memory map and CPU caches (lua-board.c)
    api.mem_state  the states for api.board's mem_set_mem_state
    api.io         I/O ports handled by Lua functions (lua-io.c)

  and returns the chipset: a table with start(), or just that function.
  MetaPC calls start() every time a machine with one of those chipsets
  starts (or is reset), where it would set the chipset up with its C code:
  the plugin sets its ports there (the ports of the machine before were all
  taken out) and puts the chipset in its state after a reset.

  If start() raises an error the plugin is dropped and the chipset is set up
  by its C code. If a port handler raises an error during emulation the
  plugin's ports do nothing from then on (lua-io.c), and the next start goes
  to the C code.
*/
#include <stdio.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "ibm.h"
#include "lua-engine.h"
#include "lua-machine.h"
#include "lua-board.h"
#include "lua-io.h"
#include "lua-memwin.h"
#include "lua-chipset.h"

#include <pcem/logging.h>

#define LUA_CHIPSET_API_VERSION 1
#define MAX_CHIPSETS 16
#define MAX_IMPLEMENTS 8

/*The chipsets whose C code asks for a plugin (lua_chipset_start). A chipset
  with no C code of its own (opti802g) is asked for by the hardware MetaPC
  has for boards with it (model.c), which does not start without the
  plugin.*/
static const char *const chipset_names[] = {"opti495", "opti802g", NULL};

typedef struct lua_chipset_t {
        lua_State *L;
        int start_ref; /*LUA_NOREF once the plugin is dropped*/
        char name[64];
        const char *implements[MAX_IMPLEMENTS];
        int implements_count;
} lua_chipset_t;

int lua_chipset_enabled = 1;

static lua_chipset_t chipsets[MAX_CHIPSETS];
static int chipset_count;

static const char *known_name(const char *name) {
        int c;

        for (c = 0; chipset_names[c]; c++)
                if (!strcmp(chipset_names[c], name))
                        return chipset_names[c];
        return NULL;
}

/*The plugin that runs a chipset, or NULL.*/
static lua_chipset_t *chipset_for(const char *name) {
        int c, i;

        for (c = 0; c < chipset_count; c++)
                for (i = 0; i < chipsets[c].implements_count; i++)
                        if (!strcmp(chipsets[c].implements[i], name))
                                return &chipsets[c];
        return NULL;
}

static int get_int_field(lua_State *L, const char *field, int *value) {
        int present;

        lua_getfield(L, -1, field);
        present = lua_isnumber(L, -1);
        if (present)
                *value = (int)lua_tointeger(L, -1);
        lua_pop(L, 1);
        return present;
}

/*Chipsets from "implements" (taken by no plugin before), checked before
  anything is kept. Returns the number of chipsets, or -1.*/
static int read_implements(lua_State *L, const char *name, const char **list) {
        int count = 0, c;

        lua_getfield(L, -1, "implements");
        if (!lua_istable(L, -1)) {
                pclog("Lua plugin %s: implements must be a list of chipsets\n", name);
                lua_pop(L, 1);
                return -1;
        }
        for (c = 1;; c++) {
                const char *s, *known;

                lua_rawgeti(L, -1, c);
                if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        break;
                }
                s = lua_tostring(L, -1);
                known = s ? known_name(s) : NULL;
                if (!known || count >= MAX_IMPLEMENTS) {
                        pclog("Lua plugin %s: unknown chipset '%s'\n", name, s ? s : "?");
                        lua_pop(L, 2);
                        return -1;
                }
                lua_pop(L, 1);
                if (chipset_for(known)) {
                        pclog("Lua plugin %s: chipset %s already runs on plugin %s, not taking it\n", name, known,
                              chipset_for(known)->name);
                        continue;
                }
                list[count++] = known;
        }
        lua_pop(L, 1);
        if (!count)
                pclog("Lua plugin %s: implements no chipset that is free\n", name);
        return count ? count : -1;
}

static void push_api(lua_State *L, const char *name) {
        lua_newtable(L);
        lua_pushinteger(L, LUA_CHIPSET_API_VERSION);
        lua_setfield(L, -2, "version");
        lua_machine_push(L);
        lua_setfield(L, -2, "machine");
        lua_board_push(L);
        lua_setfield(L, -2, "board");
        lua_board_push_mem_states(L);
        lua_setfield(L, -2, "mem_state");
        lua_io_push(L, name);
        lua_setfield(L, -2, "io");
}

int lua_chipset_attach(lua_State *L, const char *name) {
        lua_chipset_t *cs = &chipsets[chipset_count];
        const char *plugin_name;
        int version = 1;

        if (chipset_count >= MAX_CHIPSETS) {
                pclog("Lua plugin %s: too many chipset plugins\n", name);
                return -1;
        }
        if (get_int_field(L, "api", &version) && version > LUA_CHIPSET_API_VERSION) {
                pclog("Lua plugin %s: needs version %d of the chipset plugin API, this MetaPC has version %d\n", name,
                      version, LUA_CHIPSET_API_VERSION);
                return -1;
        }
        cs->implements_count = read_implements(L, name, cs->implements);
        if (cs->implements_count < 0)
                return -1;

        lua_getfield(L, -1, "name");
        plugin_name = lua_tostring(L, -1);
        snprintf(cs->name, sizeof(cs->name), "%s", plugin_name ? plugin_name : name);
        lua_pop(L, 1);

        lua_getfield(L, -1, "init");
        if (!lua_isfunction(L, -1)) {
                pclog("Lua plugin %s: no init function\n", name);
                lua_pop(L, 1);
                return -1;
        }
        push_api(L, cs->name);
        if (lua_pcall(L, 1, 1, 0)) {
                pclog("Lua plugin %s: init failed: %s\n", name, lua_tostring(L, -1));
                lua_pop(L, 1);
                lua_io_release(L);
                return -1;
        }
        if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "start");
                lua_remove(L, -2);
        }
        if (!lua_isfunction(L, -1)) {
                pclog("Lua plugin %s: init must return the chipset (a table with start, or the start function)\n", name);
                lua_pop(L, 1);
                lua_io_release(L);
                return -1;
        }
        /*Ports set in init() would be taken out by the next machine start
          anyway: start() is the place for them.*/
        lua_io_release(L);
        cs->start_ref = luaL_ref(L, LUA_REGISTRYINDEX);
        cs->L = L;
        chipset_count++;
        return 0;
}

int lua_chipset_load_file(const char *path) {
        lua_State *L = lua_engine_open_plugin(path);

        if (!L)
                return -1;
        if (lua_chipset_attach(L, path)) {
                lua_close(L);
                return -1;
        }
        return 0;
}

void lua_chipset_report(void) {
        int c, i;

        for (c = 0; c < chipset_count; c++) {
                char list[256] = "";

                for (i = 0; i < chipsets[c].implements_count; i++) {
                        strncat(list, " ", sizeof(list) - strlen(list) - 1);
                        strncat(list, chipsets[c].implements[i], sizeof(list) - strlen(list) - 1);
                }
                pclog("Lua chipset plugin %s runs:%s\n", chipsets[c].name, list);
        }
}

static void drop(lua_chipset_t *cs) {
        lua_io_release(cs->L);
        lua_mem_windows_clear();
        luaL_unref(cs->L, LUA_REGISTRYINDEX, cs->start_ref);
        cs->start_ref = LUA_NOREF;
        pclog("Lua chipset plugin %s dropped, its chipsets run on the built-in C code\n", cs->name);
}

int lua_chipset_start(const char *name) {
        lua_chipset_t *cs;

        if (!lua_chipset_enabled)
                return 0;
        cs = chipset_for(name);
        if (!cs || cs->start_ref == LUA_NOREF)
                return 0;
        if (lua_io_failed(cs->L)) {
                drop(cs);
                return 0;
        }
        /*The ports the plugin set for the machine before are gone (the
          machine start took every handler out): forget them.*/
        lua_io_release(cs->L);
        lua_mem_windows_clear();
        lua_rawgeti(cs->L, LUA_REGISTRYINDEX, cs->start_ref);
        lua_pushstring(cs->L, name);
        if (lua_pcall(cs->L, 1, 0, 0)) {
                pclog("Lua chipset plugin %s: start failed: %s\n", cs->name, lua_tostring(cs->L, -1));
                lua_pop(cs->L, 1);
                drop(cs);
                return 0;
        }
        pclog("Chipset %s set up by Lua plugin %s\n", name, cs->name);
        return 1;
}
