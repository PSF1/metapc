/*
  Names for the CPU types and tables, and CPU models added at run time.

  The CPU tables in cpu_tables.c are fixed arrays that the machines point to
  (MODEL.cpu[].cpus). A model is added by copying the table into a larger
  array and pointing every machine that used the old array at the new one.
  The old arrays are never freed, so a pointer taken before the change stays
  valid.
*/
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "model.h"
#include "cpu_plugins.h"

static const char *type_names[] = {
        "8088",    "8086",       "286",     "386SX",       "386DX",    "486SLC",  "486DLC",  "i486SX",    "Am486SX",
        "Cx486S",  "i486DX",     "Am486DX", "Cx486DX",     "iDX4",     "Cx5x86",  "WinChip", "WinChip2",  "Pentium",
        "PentiumMMX", "Cx6x86",  "Cx6x86MX", "Cx6x86L",    "CxGX1",    "K6",      "K6-2",    "K6-3",      "K6-2+",
        "K6-3+",   "PentiumPro", "Pentium2", "Celeron",    "Celeron-A", "CyrixIII",
};

#define BUILTIN_TYPES ((int)(sizeof(type_names) / sizeof(type_names[0])))
#define MAX_ADDED_TYPES 16

/*Types added by plugins, numbered from BUILTIN_TYPES on.*/
static struct {
        char name[32];
        int like;
} added_types[MAX_ADDED_TYPES];
static int added_type_count;

int cpu_type_from_name(const char *name) {
        int c;

        for (c = 0; c < BUILTIN_TYPES; c++)
                if (!strcmp(type_names[c], name))
                        return c;
        for (c = 0; c < added_type_count; c++)
                if (!strcmp(added_types[c].name, name))
                        return BUILTIN_TYPES + c;
        return -1;
}

const char *cpu_type_name(int type) {
        if (type >= 0 && type < BUILTIN_TYPES)
                return type_names[type];
        if (type >= BUILTIN_TYPES && type < BUILTIN_TYPES + added_type_count)
                return added_types[type - BUILTIN_TYPES].name;
        return NULL;
}

int cpu_type_base(int type) {
        if (type >= 0 && type < BUILTIN_TYPES)
                return type;
        if (type >= BUILTIN_TYPES && type < BUILTIN_TYPES + added_type_count)
                return added_types[type - BUILTIN_TYPES].like;
        return -1;
}

int cpu_type_add(const char *name, int like, const char **error) {
        int type = cpu_type_from_name(name);

        if (like < 0 || like >= BUILTIN_TYPES) {
                *error = "a new type must be set up like a built-in type";
                return -1;
        }
        if (type >= 0) {
                if (cpu_type_base(type) == like && type >= BUILTIN_TYPES)
                        return type;
                *error = "a different type with that name already exists";
                return -1;
        }
        if (!name[0] || strlen(name) >= sizeof(added_types[0].name)) {
                *error = "the name is empty or too long";
                return -1;
        }
        if (added_type_count >= MAX_ADDED_TYPES) {
                *error = "too many CPU types";
                return -1;
        }
        strcpy(added_types[added_type_count].name, name);
        added_types[added_type_count].like = like;
        return BUILTIN_TYPES + added_type_count++;
}

typedef struct cpu_table_t {
        const char *name;
        CPU *cpus;
} cpu_table_t;

#define TABLE(n) {#n, cpus_##n}
static cpu_table_t tables[] = {
        TABLE(8088),       TABLE(pcjr),        TABLE(europc),     TABLE(8086),         TABLE(pc1512),     TABLE(286),
        TABLE(super286tr), TABLE(ibmat),       TABLE(ibmxt286),   TABLE(ps1_m2011),    TABLE(ps2_m30_286), TABLE(i386SX),
        TABLE(i386DX),     TABLE(acer),        TABLE(Am386SX),    TABLE(Am386DX),      TABLE(486SLC),     TABLE(486DLC),
        TABLE(i486),       TABLE(Am486),       TABLE(Cx486),      TABLE(6x86),         TABLE(6x86_SS7),   TABLE(WinChip),
        TABLE(WinChip_SS7), TABLE(Pentium5V),  TABLE(PentiumS5),  TABLE(Pentium),      TABLE(K6_S7),      TABLE(K6_SS7),
        TABLE(PentiumPro), TABLE(Slot1_100MHz), TABLE(VIA_100MHz),
};
#undef TABLE

static cpu_table_t *find_table(const char *name) {
        size_t c;

        for (c = 0; c < sizeof(tables) / sizeof(tables[0]); c++)
                if (!strcmp(tables[c].name, name))
                        return &tables[c];
        return NULL;
}

CPU *cpu_table_get(const char *table) {
        cpu_table_t *t = find_table(table);
        return t ? t->cpus : NULL;
}

const char *cpu_table_name(int index) {
        return (index >= 0 && index < (int)(sizeof(tables) / sizeof(tables[0]))) ? tables[index].name : NULL;
}

int cpu_table_add(const char *table, const CPU *model, const char **error) {
        cpu_table_t *t = find_table(table);
        CPU *cpus;
        int count, c, m;

        if (!t) {
                *error = "no CPU table with that name";
                return -1;
        }
        if (!model->name[0] || model->cpu_type < 0) {
                *error = "the model needs a name and a CPU type";
                return -1;
        }
        for (count = 0; t->cpus[count].cpu_type != -1; count++) {
                if (!strcmp(t->cpus[count].name, model->name)) {
                        *error = "the table already has a model with that name";
                        return -1;
                }
        }

        cpus = malloc((count + 2) * sizeof(CPU));
        if (!cpus) {
                *error = "out of memory";
                return -1;
        }
        memcpy(cpus, t->cpus, count * sizeof(CPU));
        cpus[count] = *model;
        cpus[count + 1] = t->cpus[count]; /*the terminator*/

        for (m = 0; m < ROM_MAX && models[m]; m++)
                for (c = 0; c < 5; c++)
                        if (models[m]->cpu[c].cpus == t->cpus)
                                models[m]->cpu[c].cpus = cpus;
        /*The old array is left alone: something may still point into it.*/
        t->cpus = cpus;
        return count;
}
