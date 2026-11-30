/*
  Tests for the CPU plugin API (src/lua/lua-cpu.c, src/cpu/cpu_plugins.c):
  which CPUs a plugin's core runs, models added to the CPU tables, refused
  plugins, and a core that fails being dropped.

  Run after the 808x plugin is loaded, with the folder of the test plugins
  in tests/cpu808x/plugins.
*/
#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "model.h"
#include "cpu_plugins.h"
#include "lua-cpu.h"

#include "test_808x.h"

extern int ins;

static int failures;

#define CHECK(cond)                                                                                                              \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                                                   \
                        failures++;                                                                                              \
                }                                                                                                                \
        } while (0)

static int load(const char *dir, const char *file) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, file);
        return lua_cpu_load_file(path);
}

static CPU *find_model(CPU *cpus, const char *name) {
        int c;
        for (c = 0; cpus[c].cpu_type != -1; c++)
                if (!strcmp(cpus[c].name, name))
                        return &cpus[c];
        return NULL;
}

static const char *core_of(CPU *cpu) {
        cpu_s = cpu;
        return lua_cpu_name();
}

int test_plugins(const char *dir) {
        static MODEL machine = {"Test XT", 0, "testxt", {{"", cpus_8088}, {"", NULL}, {"", NULL}}};
        CPU *old_table = cpus_8088, *table, *model, *base;
        CPU at = {"286/8", CPU_286, NULL, 0, 8000000, 1};
        int count_before = 0, count_after = 0, start;

        models[0] = &machine;
        while (old_table[count_before].cpu_type != -1)
                count_before++;

        /* Names of types and tables. */
        CHECK(cpu_type_from_name("K6-2+") == CPU_K6_2P);
        CHECK(cpu_type_from_name("Z80") == -1);
        CHECK(!strcmp(cpu_type_name(CPU_8086), "8086"));
        CHECK(cpu_table_get("8088") == cpus_8088);
        CHECK(cpu_table_get("nothing") == NULL);

        /* The 808x plugin runs the built-in 8088. */
        CHECK(core_of(&cpus_8088[0]) && !strcmp(core_of(&cpus_8088[0]), "808x"));

        /* Refused plugins add nothing. */
        CHECK(load(dir, "future-api.lua") != 0);
        CHECK(load(dir, "bad-type.lua") != 0);
        CHECK(cpu_table_get("8088") == cpus_8088);

        /* A model added by a plugin: at the end of the table, offered by
           every machine that used the table, copied from its "like" model,
           and run by the plugin that added it. */
        CHECK(load(dir, "model.lua") == 0);
        table = cpu_table_get("8088");
        CHECK(table != old_table);
        CHECK(machine.cpu[0].cpus == table);
        while (table[count_after].cpu_type != -1)
                count_after++;
        CHECK(count_after == count_before + 1);
        model = &table[count_before];
        base = find_model(table, "8088/8");
        CHECK(!strcmp(model->name, "Test/9"));
        CHECK(model->cpu_type == CPU_8088 && model->rspeed == 9000000);
        CHECK(base && model->fpus == base->fpus && model->multi == base->multi);
        CHECK(memcmp(table, old_table, count_before * sizeof(CPU)) == 0);
        CHECK(core_of(model) && !strcmp(core_of(model), "test-model"));
        CHECK(core_of(&table[0]) && !strcmp(core_of(&table[0]), "808x"));

        CHECK(!strcmp(core_of(model), "test-model"));
        start = ins;
        CHECK(lua_cpu_exec(100) == 0);
        CHECK(ins == start + 100);

        /* A model name the table already has is refused. */
        CHECK(load(dir, "model.lua") != 0);

        /* A plugin that claims a CPU another core runs only gets the rest. */
        CHECK(load(dir, "claims-8088.lua") == 0);
        CHECK(!strcmp(core_of(&cpu_table_get("8088")[0]), "808x"));
        CHECK(core_of(&at) && !strcmp(core_of(&at), "test-claims-8088"));

        /* A plugin refused half-way: the models it added before the bad one
           stay, but run like the other models of their type. */
        CHECK(load(dir, "bad-model.lua") != 0);
        model = find_model(cpu_table_get("8088"), "Half/5");
        CHECK(model != NULL);
        CHECK(model && core_of(model) && !strcmp(core_of(model), "808x"));
        CHECK(find_model(cpu_table_get("8088"), "Never/99") == NULL);

        /* A type defined by a plugin: numbered after the built-in types, set
           up like the type it names, and its models keep that type in the
           tables but run on the plugin, which sees the new type. */
        CHECK(load(dir, "bad-type-like.lua") != 0);
        CHECK(cpu_type_from_name("TZ80") == -1);
        CHECK(load(dir, "new-type.lua") == 0);
        CHECK(cpu_type_from_name("T8088") > CPU_CYRIX_III);
        CHECK(cpu_type_base(cpu_type_from_name("T8088")) == CPU_8088);
        CHECK(cpu_type_base(CPU_K6_2P) == CPU_K6_2P);
        CHECK(!strcmp(cpu_type_name(cpu_type_from_name("T8088")), "T8088"));
        model = find_model(cpu_table_get("8088"), "TType/8");
        CHECK(model && model->cpu_type == CPU_8088);
        CHECK(model && core_of(model) && !strcmp(core_of(model), "test-new-type"));
        if (model) {
                start = ins;
                CHECK(lua_cpu_exec(50) == 0);
                CHECK(ins == start + 50);
        }
        /* The same type again is the same type; a model of it copied from a
           model set up differently is refused. */
        CHECK(load(dir, "bad-new-type.lua") != 0);
        CHECK(find_model(cpu_table_get("8086"), "TBad/8") == NULL);
        {
                const char *error = NULL;
                CHECK(cpu_type_add("T8088", CPU_8088, &error) == cpu_type_from_name("T8088"));
                CHECK(cpu_type_add("T8088", CPU_8086, &error) == -1 && error);
                CHECK(cpu_type_add("8086", CPU_8086, &error) == -1);
        }

        /* A core that raises an error is dropped. */
        model = find_model(cpu_table_get("8088"), "Test/9");
        CHECK(core_of(model) != NULL);
        test_env.verbose = 1;
        CHECK(lua_cpu_exec(13) == -1);
        test_env.verbose = 0;
        CHECK(!lua_cpu_ready());

        /* Lua cores switched off in the configuration. */
        lua_cpu_enabled = 0;
        CHECK(core_of(&cpu_table_get("8088")[0]) == NULL);
        lua_cpu_enabled = 1;

        models[0] = NULL;
        printf("%s: %d failure(s)\n", failures ? "FAILED" : "plugin API tests passed", failures);
        return failures ? 1 : 0;
}
