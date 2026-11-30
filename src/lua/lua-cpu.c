/*
  CPU cores written as Lua plugins (kind "cpu").

  A CPU plugin says which CPUs it runs:

    types = {                         new CPU types it defines, each one set
            { name = "80186", like = "8086" },  up by the rest of MetaPC like
    }                                 a built-in type (see cpu_type_add())
    implements = { "8088", "8086" }   CPU types it runs instead of the C core
                                      (names in cpu_plugins.c, or new types)
    models = {                        new models it adds to the CPU tables
            { table = "8088", like = "8088/8", name = "V20/8", speed = 8000000 },
            { table = "8086", like = "8086/8", name = "80186/8", type = "80186" },
    }

  A new model is a copy of the model named by "like" in the same table, with
  the fields given changed (name, speed, multi, pci_speed, cpuid_model,
  edx_reset); it keeps the CPU type of the model it copies, which decides how
  the rest of the machine is set up for it, and it always runs on the plugin
  that added it. A model with "type" is of that type as far as the plugins
  can tell (api.cpu() and "implements"); the type must be one set up like the
  type of the model it copies.

  init(api) gets the plugin API (see lua-bridge.h for the parts):

    api.version    API version (LUA_CPU_API_VERSION)
    api.machine    memory, ports, interrupts, clock (lua-machine.c)
    api.x86        the x86 CPU state and the C cores' internals (lua-x86.c)
    api.cpu()      name and type name of the CPU the machine runs now

  and returns the core: a table with exec(cycles), or just that function.
  MetaPC calls exec for every slice of emulated time the CPU runs on the
  core. If exec raises an error the core is dropped and the CPUs it ran go
  back to the built-in C cores.
*/
#include <stdio.h>
#include <string.h>

#include <lua.h>
#include <lauxlib.h>

#include "ibm.h"
#include "cpu.h"
#include "cpu_plugins.h"
#include "lua-engine.h"
#include "lua-machine.h"
#include "lua-x86.h"
#include "lua-cpu.h"

#include <pcem/logging.h>

/*1: the first version. 2: "types", and "type" in "models".*/
#define LUA_CPU_API_VERSION 2
#define MAX_CORES 16
#define MAX_TYPES 64
#define MAX_MODELS 64

typedef struct lua_cpu_core_t {
        lua_State *L;
        int exec_ref;
        char name[64];
} lua_cpu_core_t;

typedef struct lua_cpu_model_t {
        char table[32];
        int index;
        int core;
        int type; /*as the plugins see it: a type added by a plugin, or the model's cpu_type*/
} lua_cpu_model_t;

int lua_cpu_enabled = 1;

static lua_cpu_core_t cores[MAX_CORES];
static int core_count;
static int type_core[MAX_TYPES]; /*core + 1 that runs each built-in type, 0 for none*/
static lua_cpu_model_t added[MAX_MODELS];
static int added_count;

static CPU *selected_for;
static int selected_core = -1;

/*The entry of "added" for a model, or NULL for a built-in model.*/
static lua_cpu_model_t *added_model(CPU *cpu) {
        int c;

        for (c = 0; c < added_count; c++)
                if (cpu == cpu_table_get(added[c].table) + added[c].index)
                        return &added[c];
        return NULL;
}

/*The type of a model as the plugins see it.*/
static int model_type(CPU *cpu) {
        lua_cpu_model_t *m = added_model(cpu);
        return m ? m->type : cpu->cpu_type;
}

static int api_cpu(lua_State *L) {
        if (!cpu_s) {
                lua_pushnil(L);
                return 1;
        }
        lua_pushstring(L, cpu_s->name);
        lua_pushstring(L, cpu_type_name(model_type(cpu_s)));
        return 2;
}

static void push_api(lua_State *L) {
        lua_newtable(L);
        lua_pushinteger(L, LUA_CPU_API_VERSION);
        lua_setfield(L, -2, "version");
        lua_machine_push(L);
        lua_setfield(L, -2, "machine");
        lua_x86_push(L);
        lua_setfield(L, -2, "x86");
        lua_pushcfunction(L, api_cpu);
        lua_setfield(L, -2, "cpu");
}

/*Add the types of "types". They are added before the plugin's init() runs,
  so that "implements" and "models" can name them. Adding a type again (the
  same plugin loaded again) gives the same type, so a plugin refused later on
  leaves nothing in the way of a fixed copy of it. Returns 0, or -1.*/
static int add_types(lua_State *L, const char *name) {
        int c;

        lua_getfield(L, -1, "types");
        if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                return 0;
        }
        if (!lua_istable(L, -1)) {
                pclog("Lua plugin %s: types must be a list\n", name);
                lua_pop(L, 1);
                return -1;
        }
        for (c = 1;; c++) {
                const char *type_name, *like, *error = "too many CPU types";
                int like_type, type;

                lua_rawgeti(L, -1, c);
                if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        break;
                }
                if (!lua_istable(L, -1)) {
                        pclog("Lua plugin %s: each type is a table with name and like\n", name);
                        lua_pop(L, 2);
                        return -1;
                }
                lua_getfield(L, -1, "name");
                type_name = lua_tostring(L, -1);
                lua_getfield(L, -2, "like");
                like = lua_tostring(L, -1);
                like_type = like ? cpu_type_from_name(like) : -1;
                if (!type_name || like_type < 0 || cpu_type_base(like_type) != like_type) {
                        pclog("Lua plugin %s: type '%s' needs a name, and a built-in type to be set up like (not '%s')\n",
                              name, type_name ? type_name : "?", like ? like : "?");
                        lua_pop(L, 4);
                        return -1;
                }
                type = cpu_type_add(type_name, like_type, &error);
                if (type < 0 || type >= MAX_TYPES) {
                        pclog("Lua plugin %s: cannot add CPU type '%s': %s\n", name, type_name, error);
                        lua_pop(L, 4);
                        return -1;
                }
                lua_pop(L, 3);
        }
        lua_pop(L, 1);
        return 0;
}

/*Types from "implements", checked before anything is registered. Returns
  the number of types, or -1.*/
static int read_implements(lua_State *L, const char *name, int *types) {
        int count = 0, c;

        lua_getfield(L, -1, "implements");
        if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                return 0;
        }
        if (!lua_istable(L, -1)) {
                pclog("Lua plugin %s: implements must be a list of CPU types\n", name);
                lua_pop(L, 1);
                return -1;
        }
        for (c = 1;; c++) {
                const char *t;
                int type;

                lua_rawgeti(L, -1, c);
                if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        break;
                }
                t = lua_tostring(L, -1);
                type = t ? cpu_type_from_name(t) : -1;
                if (type < 0 || count >= MAX_TYPES) {
                        pclog("Lua plugin %s: unknown CPU type '%s'\n", name, t ? t : "?");
                        lua_pop(L, 2);
                        return -1;
                }
                types[count++] = type;
                lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return count;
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

/*Add one entry of "models" (on top of the stack) for core.*/
static int add_model(lua_State *L, const char *name, int core) {
        const char *table, *like, *model_name, *type_name, *error = NULL;
        CPU *cpus, model;
        int c, index, v, type;

        lua_getfield(L, -1, "table");
        table = lua_tostring(L, -1);
        lua_getfield(L, -2, "like");
        like = lua_tostring(L, -1);
        lua_getfield(L, -3, "name");
        model_name = lua_tostring(L, -1);
        if (!table || !like || !model_name) {
                pclog("Lua plugin %s: each model needs table, like and name\n", name);
                lua_pop(L, 3);
                return -1;
        }
        cpus = cpu_table_get(table);
        if (!cpus) {
                pclog("Lua plugin %s: no CPU table '%s'\n", name, table);
                lua_pop(L, 3);
                return -1;
        }
        for (c = 0; cpus[c].cpu_type != -1; c++)
                if (!strcmp(cpus[c].name, like))
                        break;
        if (cpus[c].cpu_type == -1) {
                pclog("Lua plugin %s: CPU table '%s' has no model '%s'\n", name, table, like);
                lua_pop(L, 3);
                return -1;
        }
        if (strlen(model_name) >= sizeof(model.name) || added_count >= MAX_MODELS) {
                pclog("Lua plugin %s: model name '%s' too long, or too many models\n", name, model_name);
                lua_pop(L, 3);
                return -1;
        }
        model = cpus[c];
        strcpy(model.name, model_name);
        lua_pop(L, 3);

        type = model.cpu_type;
        lua_getfield(L, -1, "type");
        type_name = lua_tostring(L, -1);
        if (type_name) {
                type = cpu_type_from_name(type_name);
                if (type < 0 || cpu_type_base(type) != model.cpu_type) {
                        pclog("Lua plugin %s: model '%s' cannot be of type '%s': it is a copy of a %s\n", name,
                              model.name, type_name, cpu_type_name(model.cpu_type));
                        lua_pop(L, 1);
                        return -1;
                }
        }
        lua_pop(L, 1);

        if (get_int_field(L, "speed", &v))
                model.rspeed = v;
        if (get_int_field(L, "multi", &v))
                model.multi = v;
        if (get_int_field(L, "pci_speed", &v))
                model.pci_speed = v;
        if (get_int_field(L, "cpuid_model", &v))
                model.cpuid_model = (uint32_t)v;
        if (get_int_field(L, "edx_reset", &v))
                model.edx_reset = (uint32_t)v;

        index = cpu_table_add(table, &model, &error);
        if (index < 0) {
                pclog("Lua plugin %s: cannot add model '%s' to table '%s': %s\n", name, model.name, table, error);
                return -1;
        }
        snprintf(added[added_count].table, sizeof(added[added_count].table), "%s", table);
        added[added_count].index = index;
        added[added_count].core = core;
        added[added_count].type = type;
        added_count++;
        return 0;
}

static int add_models(lua_State *L, const char *name, int core) {
        int c;

        lua_getfield(L, -1, "models");
        if (lua_isnil(L, -1)) {
                lua_pop(L, 1);
                return 0;
        }
        if (!lua_istable(L, -1)) {
                pclog("Lua plugin %s: models must be a list\n", name);
                lua_pop(L, 1);
                return -1;
        }
        for (c = 1;; c++) {
                lua_rawgeti(L, -1, c);
                if (lua_isnil(L, -1)) {
                        lua_pop(L, 1);
                        break;
                }
                if (!lua_istable(L, -1) || add_model(L, name, core)) {
                        lua_pop(L, 2);
                        return -1;
                }
                lua_pop(L, 1);
        }
        lua_pop(L, 1);
        return 0;
}

int lua_cpu_attach(lua_State *L, const char *name) {
        int types[MAX_TYPES], type_count, c, core = core_count, version = 1, exec_ref;
        const char *plugin_name;

        if (core_count >= MAX_CORES) {
                pclog("Lua plugin %s: too many CPU cores\n", name);
                return -1;
        }
        if (get_int_field(L, "api", &version) && version > LUA_CPU_API_VERSION) {
                pclog("Lua plugin %s: needs version %d of the plugin API, this MetaPC has version %d\n", name, version,
                      LUA_CPU_API_VERSION);
                return -1;
        }
        if (add_types(L, name))
                return -1;
        type_count = read_implements(L, name, types);
        if (type_count < 0)
                return -1;

        lua_getfield(L, -1, "init");
        if (!lua_isfunction(L, -1)) {
                pclog("Lua plugin %s: no init function\n", name);
                lua_pop(L, 1);
                return -1;
        }
        push_api(L);
        if (lua_pcall(L, 1, 1, 0)) {
                pclog("Lua plugin %s: init failed: %s\n", name, lua_tostring(L, -1));
                lua_pop(L, 1);
                return -1;
        }
        if (lua_istable(L, -1)) {
                lua_getfield(L, -1, "exec");
                lua_remove(L, -2);
        }
        if (!lua_isfunction(L, -1)) {
                pclog("Lua plugin %s: init must return the core (a table with exec, or the exec function)\n", name);
                lua_pop(L, 1);
                return -1;
        }
        exec_ref = luaL_ref(L, LUA_REGISTRYINDEX);

        /*Models go in last: they cannot be taken out of the tables again, so
          only a plugin that loaded adds them.*/
        if (add_models(L, name, core)) {
                /*The models added before the bad one stay in the tables, but
                  run like the other models of their type.*/
                for (c = 0; c < added_count; c++)
                        if (added[c].core == core)
                                added[c].core = -1;
                luaL_unref(L, LUA_REGISTRYINDEX, exec_ref);
                return -1;
        }

        lua_getfield(L, -1, "name");
        plugin_name = lua_tostring(L, -1);
        snprintf(cores[core].name, sizeof(cores[core].name), "%s", plugin_name ? plugin_name : name);
        lua_pop(L, 1);
        cores[core].L = L;
        cores[core].exec_ref = exec_ref;
        core_count++;

        for (c = 0; c < type_count; c++) {
                if (type_core[types[c]])
                        pclog("Lua plugin %s: CPU type %s already runs on core %s, not taking it\n", name,
                              cpu_type_name(types[c]), cores[type_core[types[c]] - 1].name);
                else
                        type_core[types[c]] = core + 1;
        }
        selected_for = NULL;
        return 0;
}

int lua_cpu_load_file(const char *path) {
        lua_State *L = lua_engine_open_plugin(path);

        if (!L)
                return -1;
        if (lua_cpu_attach(L, path)) {
                lua_close(L);
                return -1;
        }
        return 0;
}

void lua_cpu_report(void) {
        int c, t;

        for (c = 0; c < core_count; c++) {
                char list[512] = "";

                for (t = 0; t < MAX_TYPES; t++) {
                        if (type_core[t] == c + 1) {
                                strncat(list, " ", sizeof(list) - strlen(list) - 1);
                                strncat(list, cpu_type_name(t), sizeof(list) - strlen(list) - 1);
                        }
                }
                for (t = 0; t < added_count; t++) {
                        if (added[t].core == c) {
                                CPU *cpus = cpu_table_get(added[t].table);

                                strncat(list, " ", sizeof(list) - strlen(list) - 1);
                                strncat(list, cpus[added[t].index].name, sizeof(list) - strlen(list) - 1);
                        }
                }
                pclog("Lua CPU core %s runs:%s\n", cores[c].name, list[0] ? list : " nothing");
        }
        if (!core_count)
                pclog("No Lua CPU cores loaded, every CPU runs on the built-in C cores\n");
}

static int core_for(CPU *cpu) {
        lua_cpu_model_t *m = added_model(cpu);
        int type = model_type(cpu);

        /*A model whose plugin failed to load runs on the core of its type if
          one runs it, or else like the other models of the built-in type it
          is set up like.*/
        if (m && m->core >= 0)
                return m->core;
        if (type >= 0 && type < MAX_TYPES && type_core[type])
                return type_core[type] - 1;
        type = cpu->cpu_type;
        if (type >= 0 && type < MAX_TYPES && type_core[type])
                return type_core[type] - 1;
        return -1;
}

int lua_cpu_ready(void) {
        if (!lua_cpu_enabled || !cpu_s)
                return 0;
        if (cpu_s != selected_for) {
                selected_for = cpu_s;
                selected_core = core_for(cpu_s);
        }
        return selected_core >= 0 && cores[selected_core].exec_ref != LUA_NOREF;
}

const char *lua_cpu_name(void) { return lua_cpu_ready() ? cores[selected_core].name : NULL; }

int lua_cpu_exec(int cycs) {
        lua_cpu_core_t *core = &cores[selected_core];

        lua_rawgeti(core->L, LUA_REGISTRYINDEX, core->exec_ref);
        lua_pushinteger(core->L, cycs);
        if (lua_pcall(core->L, 1, 0, 0)) {
                pclog("Lua CPU core %s failed: %s\n", core->name, lua_tostring(core->L, -1));
                pclog("Switching to the built-in C core\n");
                lua_pop(core->L, 1);
                luaL_unref(core->L, LUA_REGISTRYINDEX, core->exec_ref);
                core->exec_ref = LUA_NOREF;
                return -1;
        }
        return 0;
}
