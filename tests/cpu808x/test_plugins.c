/*
  Tests for the CPU plugin API (src/cplugin/c-plugins.c,
  src/cpu/cpu_plugins.c): which CPUs a plugin runs, new types and models
  added to the CPU tables, refused plugins, and a plugin that does not
  compile leaving its CPUs to the built-in cores.

  Run after the 808x plugin is loaded, with the folder of the test plugins
  in tests/cpu808x/plugins (one plugin per folder).
*/
#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "model.h"
#include "cpu_plugins.h"
#include "c-plugins.h"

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

static int load(const char *dir, const char *name) {
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s", dir, name);
        return c_plugins_load_dir(path);
}

static CPU *find_model(CPU *cpus, const char *name) {
        int c;
        for (c = 0; cpus[c].cpu_type != -1; c++)
                if (!strcmp(cpus[c].name, name))
                        return &cpus[c];
        return NULL;
}

/*The C core that runs cpu (compiling it if it is the first time), or NULL.*/
static const char *core_of(CPU *cpu) {
        cpu_s = cpu;
        return c_cpu_name();
}

static int is(const char *core, const char *name) { return core && !strcmp(core, name); }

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
        CHECK(is(core_of(&cpus_8088[0]), "808x"));

        /* Refused plugins add nothing. */
        CHECK(load(dir, "future-api") != 0);
        CHECK(load(dir, "bad-type") != 0);
        CHECK(cpu_table_get("8088") == cpus_8088);
        CHECK(cpu_type_from_name("Z80") == -1);

        /* A model added by a plugin: at the end of the table, offered by
           every machine that used the table, copied from the model it names,
           and run by the plugin that added it. */
        CHECK(load(dir, "model") == 0);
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
        CHECK(is(core_of(model), "test-model"));
        CHECK(is(core_of(&table[0]), "808x"));

        CHECK(is(core_of(model), "test-model"));
        start = ins;
        CHECK(c_cpu_ready());
        c_cpu_exec(100);
        CHECK(ins == start + 100);

        /* A plugin of the same name as one already loaded is left out. */
        CHECK(load(dir, "model") == 0);
        CHECK(find_model(cpu_table_get("8088"), "Test/9") == model);

        /* A plugin that claims a CPU another core runs only gets the rest. */
        CHECK(load(dir, "claims-8088") == 0);
        CHECK(is(core_of(&cpu_table_get("8088")[0]), "808x"));
        CHECK(is(core_of(&at), "test-claims-8088"));

        /* A plugin refused half-way: the models it added before the bad one
           stay, but run like the other models of their type. */
        CHECK(load(dir, "bad-model") != 0);
        model = find_model(cpu_table_get("8088"), "Half/5");
        CHECK(model != NULL);
        CHECK(model && is(core_of(model), "808x"));
        CHECK(find_model(cpu_table_get("8088"), "Never/99") == NULL);

        /* A type defined by a plugin: numbered after the built-in types, set
           up like the type it names, and its models keep that type in the
           tables but run on the plugin. */
        CHECK(load(dir, "bad-type-like") != 0);
        CHECK(cpu_type_from_name("TZ80") == -1);
        CHECK(load(dir, "new-type") == 0);
        CHECK(cpu_type_from_name("T8088") > CPU_CYRIX_III);
        CHECK(cpu_type_base(cpu_type_from_name("T8088")) == CPU_8088);
        CHECK(cpu_type_base(CPU_K6_2P) == CPU_K6_2P);
        CHECK(!strcmp(cpu_type_name(cpu_type_from_name("T8088")), "T8088"));
        model = find_model(cpu_table_get("8088"), "TType/8");
        CHECK(model && model->cpu_type == CPU_8088);
        CHECK(model && is(core_of(model), "test-new-type"));
        if (model) {
                start = ins;
                CHECK(c_cpu_ready());
                c_cpu_exec(50);
                CHECK(ins == start + 100);
        }
        /* The same type again is the same type; a model of it copied from a
           model set up differently is refused. */
        CHECK(load(dir, "bad-new-type") != 0);
        CHECK(find_model(cpu_table_get("8086"), "TBad/8") == NULL);
        {
                const char *error = NULL;
                CHECK(cpu_type_add("T8088", CPU_8088, &error) == cpu_type_from_name("T8088"));
                CHECK(cpu_type_add("T8088", CPU_8086, &error) == -1 && error);
                CHECK(cpu_type_add("8086", CPU_8086, &error) == -1);
        }

        /* A plugin built on another (base =, api 4) compiles the base's files
           with its own; a file of its own replaces the base's file at the
           same path. The base, which implements nothing, runs nothing. */
        CHECK(load(dir, "base-old-api") != 0);
        CHECK(find_model(cpu_table_get("8088"), "OldApi/8") == NULL);
        CHECK(load(dir, "inherits") == 0); /* found before its base */
        CHECK(load(dir, "base-lib") == 0);
        CHECK(load(dir, "overrides") == 0);
        model = find_model(cpu_table_get("8088"), "Inherits/8");
        CHECK(model && is(core_of(model), "test-inherits"));
        if (model && core_of(model)) {
                start = ins;
                c_cpu_exec(100);
                CHECK(ins == start + 100);
        }
        model = find_model(cpu_table_get("8088"), "Overrides/8");
        CHECK(model && is(core_of(model), "test-overrides"));
        if (model && core_of(model)) {
                start = ins;
                c_cpu_exec(100);
                CHECK(ins == start + 200);
        }

        /* A base that is not loaded, or a loop of bases: the plugin does not
           compile, and its model runs on the built-in core. */
        CHECK(load(dir, "bad-base") == 0);
        model = find_model(cpu_table_get("8088"), "BadBase/8");
        CHECK(model && core_of(model) == NULL);
        CHECK(load(dir, "base-loop-a") == 0);
        CHECK(load(dir, "base-loop-b") == 0);
        model = find_model(cpu_table_get("8088"), "LoopA/8");
        CHECK(model && core_of(model) == NULL);

        /* dynarec = 1: the core runs only when the machine has the dynamic
           recompiler on (or its CPU needs it); otherwise the built-in core
           does. */
        CHECK(load(dir, "dynarec-only") == 0);
        model = find_model(cpu_table_get("8088"), "Dynarec/8");
        CHECK(model != NULL);
        if (model) {
                cpu_use_dynarec = 0;
                CHECK(core_of(model) == NULL);
                model->cpu_flags |= CPU_REQUIRES_DYNAREC;
                CHECK(is(core_of(model), "test-dynarec-only"));
                model->cpu_flags &= ~CPU_REQUIRES_DYNAREC;
                CHECK(core_of(model) == NULL);
                cpu_use_dynarec = 1;
                CHECK(is(core_of(model), "test-dynarec-only"));
                cpu_use_dynarec = 0;
        }

        /* More than one CPU context (a multiprocessor board, cpu/smp.c): only
           a core with metapc_cpu_run() runs the CPUs, which the scheduler
           runs through c_cpu_run(). */
        c_cpu_contexts = 2;
        CHECK(core_of(find_model(cpu_table_get("8088"), "Test/9")) == NULL);
        model = find_model(cpu_table_get("8088"), "Inherits/8");
        CHECK(model && is(core_of(model), "test-inherits"));
        if (model && core_of(model)) {
                start = ins;
                c_cpu_run();
                CHECK(ins == start + 1000);
        }
        c_cpu_contexts = 1;
        CHECK(is(core_of(find_model(cpu_table_get("8088"), "Test/9")), "test-model"));

        /* A plugin that does not compile: its model runs on the built-in core,
           from then on without trying the plugin again. */
        CHECK(load(dir, "broken") == 0);
        model = find_model(cpu_table_get("8088"), "Broken/7");
        CHECK(model != NULL);
        if (model) {
                test_env.verbose = 1; /* the compiler's messages */
                CHECK(core_of(model) == NULL);
                test_env.verbose = 0;
                CHECK(core_of(model) == NULL);
        }
        CHECK(is(core_of(&cpu_table_get("8088")[0]), "808x"));

        c_cpu_release();
        cpu_s = &cpus_8088[0];
        models[0] = NULL;
        printf("%s: %d failure(s)\n", failures ? "FAILED" : "plugin API tests passed", failures);
        return failures ? 1 : 0;
}
