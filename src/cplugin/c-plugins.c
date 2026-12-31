/*
  C component plugins, compiled with TinyCC (libtcc) when first needed.

  A plugin is a directory with a manifest, plugin.ini, and C source files:

    name = k6                 the plugin's name
    kind = cpu                what it is: "cpu", "chipset" or "card"
    api = 1                   the C_PLUGIN_API_VERSION it was written for
    enabled = 1               0 leaves it out (MetaPC uses its built-in code)
    description = ...
    types = V20 like 8088     (cpu, api 2) new CPU types, each set up by the
                              rest of MetaPC like a built-in type (see
                              cpu_type_add()); a comma-separated list
    implements = K6-2, K6-2+  (cpu) the CPU types it runs instead of the C
                              core (names as in cpu_plugins.c, or new types);
                              (chipset, api 3) the chipsets it sets up
                              instead of their C code (names in
                              chipset_names below); (card, api 5) the
                              expansion cards it runs instead of their C code
                              (names in cards below)
    model = 8088, 8088/8, V20/8, V20
                              (cpu, api 2; one line per model) a new model in
                              the CPU table 8088: a copy of its model 8088/8
                              named V20/8, of the type V20 (left out: of the
                              type of the model it copies), followed by any
                              of speed=, multi=, pci_speed=, cpuid_model=,
                              edx_reset= to change those fields
    hosts = x86_64            the host processors it runs on (x86_64, arm64);
                              left out, any. On another host it is left out,
                              and its CPUs run on the built-in C cores.
    base = dynarec            (api 4) the plugin is built on the plugin of
                              that name: see "Plugins built on another" below

  A new model keeps the CPU type of the model it copies, which decides how
  the rest of MetaPC sets the machine up for it; "type" (one set up like that
  type) is what this plugin, and "implements" of every plugin, see. A model
  always runs on the plugin that added it. Models go into the tables when
  the plugin is found (MetaPC's configuration names a model by its place in
  its table, so plugins are found in name order, and a plugin's models in
  the order of its lines); if the plugin fails to compile later, they run on
  the built-in core of the type they copy.

  Every .c file in the directory and its subdirectories is compiled, in name
  order, with every directory of the plugin on the include path ahead of the
  plugin SDK: MetaPC's own headers, so the plugin sees MetaPC's structures as
  MetaPC's code does. A header the plugin has a copy of is the plugin's
  (looked up first); the others are MetaPC's. The C library headers are
  TinyCC's on Windows; on Linux and macOS they are the SDK's own (libc/),
  which declare only what c-exports.h lists, as the system's may not be
  installed.

  Plugins built on another (base = NAME): the plugin compiles the files of
  plugin NAME (and of NAME's own base, and so on) together with its own. A
  file of its own replaces the base's file at the same path within the
  plugin (sub/step.c replaces the base's sub/step.c); its directories come
  ahead of the base's on the include path. Only files are taken from the
  base, nothing of its plugin.ini: the plugin says itself what it
  implements, its hosts and so on. A base that implements nothing is only
  there to be built on, and runs nothing itself. The base must be loaded
  (found, enabled, for this host): otherwise the plugin does not compile,
  and its CPUs run on the built-in cores. Each plugin built on a base is
  compiled on its own, the first time one of its CPUs runs, with its own
  copy of the code and of the code's variables.

  Linking: what c-exports.h lists is MetaPC's. Functions are linked to
  MetaPC's (tcc_add_symbol). Variables are reached through a pointer: each
  NAME is a macro, (*metapc_host_NAME), and this file fills the pointer in
  once the plugin is in memory. (On Windows x64, TinyCC turns a symbol given
  with tcc_add_symbol into a DLL import, which a variable can only be reached
  through when declared dllimport; a pointer works everywhere, and the
  headers stay plain C: "extern cpu_state_t cpu_state;" becomes the
  declaration of the pointer.) So a plugin must not use the name of a listed
  variable for anything else.

  CPU plugins define:

    void metapc_cpu_exec(int cycles)  run the CPU for that many cycles, as
                                      exec386_dynarec() does (required)
    int metapc_cpu_init(void)         after loading; non-zero refuses the
                                      plugin (optional)
    void metapc_cpu_reset(void)       the CPU was reset, or the core is about
                                      to run again after other cores ran:
                                      forget translated code (optional)
    void metapc_cpu_run(void)         (api 4) run blocks until the CPU has
                                      used up its cycles (cycles <= 0), as
                                      exec386_dynarec_run() does: the
                                      multiprocessor scheduler (cpu/smp.c)
                                      runs the other CPUs' turns through it,
                                      from metapc_cpu_exec(). Optional; a
                                      core without it does not run the CPUs
                                      of a multiprocessor board

  and may have their own copies of MetaPC's opcode tables (ops_386,
  dynarec_ops_386, ...): while the plugin runs, the table pointers
  (x86_opcodes, ...) that point at a table of MetaPC's point at the plugin's
  table of the same name instead.

  A plugin that fails to compile or link is dropped with the reasons in the
  log, and its CPUs run on the built-in C cores.

  Chipset plugins (api 3) define:

    int metapc_chipset_start(const char *name)
                                      the machine starts (or was reset) with
                                      chipset name, where its C code would
                                      set it up: set the ports up (the
                                      machine start took every port handler
                                      out) and put the chipset in its state
                                      after a reset; non-zero if it cannot,
                                      and the plugin is dropped (required)
    int metapc_chipset_init(void)     after loading; non-zero refuses the
                                      plugin (optional)
    void metapc_chipset_reset(const char *name)
                                      the PC was reset where the C code of
                                      chipset name resets it without the
                                      machine starting again (the ALi M1429
                                      on every reset of the PC, also right
                                      after a start; the i430FX, i430HX,
                                      i430VX, i440FX and i440BX when the PIIX
                                      resets the PCI bus): put the
                                      chipset in its state after a reset
                                      (optional)

  and use MetaPC's functions as its C chipsets do: io_sethandler() for their
  ports, mem_set_mem_state(), mem_window() (mem_window.h), ... A chipset
  plugin is compiled the first time a machine with one of its chipsets
  starts; if it fails to compile, or its start fails, the chipset is set up
  by its C code (a chipset with no C code of its own is then missing, and
  the BIOS does not start). The port handlers set by a start that fails are
  taken out again.

  Card plugins (api 5) define:

    device_t *metapc_card_device(const char *name)
                                      the device of card name (required;
                                      NULL if it has none): a device_t
                                      (device.h) as the C code of a card has.
                                      Its init is called each time a machine
                                      with the card starts, and returns the
                                      card's instance, which its close (when
                                      the machine stops or starts again),
                                      speed_changed, force_redraw and
                                      add_status_info get

  The card's name, flags, settings (config) and available() are those of its C
  code, whatever the plugin's device_t says: the settings dialog and the
  machines' configurations are the same with the plugin or without it. If the
  plugin fails to compile, has no device for the card, or its init returns
  NULL, the card runs on its C code from then on. The port handlers set by an
  init that fails are taken out again; nothing else is, so an init that can
  fail does so before it adds a memory mapping, a timer or a sound handler.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include <ctype.h>
#include <time.h>
#include <fenv.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "libtcc.h"

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "codegen.h"
#include "cpu_plugins.h"
#include "device.h"
#include "io.h"
#include "mem_window.h"
#include "c-exports-table.h"
#include "c-plugins.h"

#define MAX_PLUGINS 256
#define MAX_BASE_DEPTH 8 /*plugins built on plugins built on ...*/
#define MAX_TYPES 64
#define MAX_FILES 512
#define MAX_TABLES 128
#define MAX_LOGGED_MESSAGES 40
#define MAX_MODELS 64
#define MAX_MODEL_LINES 32
#define MAX_PARTS 8 /*chipsets or cards per plugin*/

typedef struct c_plugin_t {
        char name[64];
        char dir[1024];
        char kind[16];
        char description[256];
        int api;
        int enabled;
        int other_host; /*hosts = leaves this host out*/
        char base[64];  /*base =: the plugin whose files it is built on*/
        int types[MAX_TYPES];
        int type_count;
        const char *parts[MAX_PARTS]; /*kinds chipset and card: what it implements*/
        int part_count;
        /*Read from the manifest, put to use once the plugin is taken.*/
        char types_line[512];
        char implements_line[512];
        char *model_lines[MAX_MODEL_LINES];
        int model_line_count;

        int state; /*0: not compiled yet, 1: ready, -1: failed*/
        TCCState *tcc;
        int messages;
        void (*exec)(int cycs);
        void (*reset)(void);
        void (*run)(void);
        int (*chipset_start)(const char *name);
        void (*chipset_reset)(const char *name);
        device_t *(*card_device)(const char *name);
        struct {
                void *host, *own;
        } tables[MAX_TABLES];
        int table_count;

        /*A CPU core is compiled once for each CPU of the machine (cpu_ctx.h): this copy's
          variables are those of CPU cpu. The first CPU's is the plugin itself, the others'
          are in cpu_copy[], made when the CPU first runs.*/
        int cpu;
        struct c_plugin_t *cpu_copy[CPU_CTX_MAX];
        int tables_in; /*a copy for another CPU: its tables are in that CPU's table pointers*/
} c_plugin_t;

static c_plugin_t plugins[MAX_PLUGINS];
static int plugin_count;
/*The names of plugins left out with enabled = 0: one found later with the
  same name is left out too, so a user's copy with enabled = 0 turns an
  installed plugin off.*/
static char disabled_names[MAX_PLUGINS][64];
static int disabled_count;
static int type_plugin[MAX_TYPES]; /*plugin + 1 that runs each CPU type, 0 for none*/

/*The models plugins added to the CPU tables.*/
typedef struct c_plugin_model_t {
        char table[32];
        int index;
        int plugin; /*the plugin that runs it*/
        int type;   /*as the plugins see it: a type added by a plugin, or the model's cpu_type*/
} c_plugin_model_t;

static c_plugin_model_t models_added[MAX_MODELS];
static int model_count;

static char sdk_dir[1024];
static char tcc_dir[1024];

void c_plugins_set_sdk_dir(const char *dir) { snprintf(sdk_dir, sizeof(sdk_dir), "%s", dir); }
void c_plugins_set_tcc_dir(const char *dir) { snprintf(tcc_dir, sizeof(tcc_dir), "%s", dir); }

#if defined(_WIN32)
/*TinyCC's fenv.h on Windows (MinGW's older one) gives the rounding modes as
  the bits of the x87 control word, which is what a plugin passes; MetaPC's
  C library (UCRT) numbers them otherwise.*/
int c_export_fesetround(int mode) {
        switch (mode) {
        case 0x000:
                return fesetround(FE_TONEAREST);
        case 0x400:
                return fesetround(FE_DOWNWARD);
        case 0x800:
                return fesetround(FE_UPWARD);
        case 0xc00:
                return fesetround(FE_TOWARDZERO);
        }
        return -1;
}
#endif

/* ---- Files ---- */

typedef struct name_list_t {
        char *names[MAX_FILES];
        int count;
} name_list_t;

static void list_add(name_list_t *l, const char *s) {
        if (l->count < MAX_FILES)
                l->names[l->count++] = strdup(s);
}

static void list_free(name_list_t *l) {
        int c;

        for (c = 0; c < l->count; c++)
                free(l->names[c]);
        l->count = 0;
}

static int name_compare(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int ends_with(const char *s, const char *end) {
        size_t ls = strlen(s), le = strlen(end);
        return ls >= le && !strcmp(s + ls - le, end);
}

/*The entries of dir (names only), split into files and directories, sorted.*/
static void read_dir(const char *dir, name_list_t *files, name_list_t *dirs) {
#if defined(_WIN32)
        WIN32_FIND_DATAA fd;
        HANDLE h;
        char pattern[1100];

        snprintf(pattern, sizeof(pattern), "%s\\*", dir);
        h = FindFirstFileA(pattern, &fd);
        if (h == INVALID_HANDLE_VALUE)
                return;
        do {
                if (fd.cFileName[0] == '.')
                        continue;
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                        list_add(dirs, fd.cFileName);
                else
                        list_add(files, fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
#else
        DIR *d = opendir(dir);
        struct dirent *e;

        if (!d)
                return;
        while ((e = readdir(d)) != NULL) {
                char full[1100];
                struct stat st;

                if (e->d_name[0] == '.')
                        continue;
                snprintf(full, sizeof(full), "%s/%s", dir, e->d_name);
                if (stat(full, &st))
                        continue;
                if (S_ISDIR(st.st_mode))
                        list_add(dirs, e->d_name);
                else
                        list_add(files, e->d_name);
        }
        closedir(d);
#endif
        qsort(files->names, files->count, sizeof(char *), name_compare);
        qsort(dirs->names, dirs->count, sizeof(char *), name_compare);
}

/*Every directory under dir (dir first) and every .c file under it, in name
  order.*/
static void walk(const char *dir, name_list_t *all_dirs, name_list_t *c_files) {
        name_list_t files = {{0}, 0}, dirs = {{0}, 0};
        char full[1100];
        int c;

        list_add(all_dirs, dir);
        read_dir(dir, &files, &dirs);
        for (c = 0; c < files.count; c++) {
                if (ends_with(files.names[c], ".c")) {
                        snprintf(full, sizeof(full), "%s/%s", dir, files.names[c]);
                        list_add(c_files, full);
                }
        }
        for (c = 0; c < dirs.count; c++) {
                snprintf(full, sizeof(full), "%s/%s", dir, dirs.names[c]);
                walk(full, all_dirs, c_files);
        }
        list_free(&files);
        list_free(&dirs);
}

/* ---- Manifests ---- */

static char *trim(char *s) {
        char *e;

        while (isspace((unsigned char)*s))
                s++;
        e = s + strlen(s);
        while (e > s && isspace((unsigned char)e[-1]))
                *--e = 0;
        return s;
}

/*Add the types of "types = NAME like TYPE, ...". Adding a type again (the
  same plugin found again) gives the same type.*/
static int add_types(c_plugin_t *p) {
        char list[sizeof(p->types_line)];
        char *t;

        snprintf(list, sizeof(list), "%s", p->types_line);
        for (t = strtok(list, ","); t; t = strtok(NULL, ",")) {
                char *item = trim(t), *like, *name_end;
                const char *error = "too many CPU types";
                int like_type, type;

                if (!item[0])
                        continue;
                like = strstr(item, " like ");
                if (!like) {
                        pclog("C plugin %s: types: '%s' is not NAME like TYPE\n", p->name, item);
                        return -1;
                }
                name_end = like;
                *name_end = 0;
                like = trim(like + 6);
                item = trim(item);
                like_type = cpu_type_from_name(like);
                if (!item[0] || like_type < 0 || cpu_type_base(like_type) != like_type) {
                        pclog("C plugin %s: type '%s' needs a name, and a built-in type to be set up like (not '%s')\n",
                              p->name, item, like);
                        return -1;
                }
                type = cpu_type_add(item, like_type, &error);
                if (type < 0 || type >= MAX_TYPES) {
                        pclog("C plugin %s: cannot add CPU type '%s': %s\n", p->name, item, error);
                        return -1;
                }
        }
        return 0;
}

/*The chipsets whose C code asks for a plugin (c_chipset_start()). A chipset
  with no C code of its own (opti802g, suntac286) is asked for by the hardware MetaPC
  has for boards with it (model.c), which does not start without the
  plugin.*/
static const char *const chipset_names[] = {"opti495", "opti802g", "acc2036", "acc2168", "acc3221", "ali1429", "cs8230", "neat", "sl82c460", "vl82c480", "wd76c10", "um8669f", "um8881f", "fdc37c669", "fdc37c669_370", "fdc37c665", "fdc37c932fr", "pc87306", "pc87307", "w83877f", "w83877tf", "w83977tf", "i82091aa", "f82c710", "compaq", "i430fx", "i430lx", "i430hx", "i430vx", "i440fx", "i440bx", "mvp3", "scamp", "acer386sx", "sis496", "dells200", "intel_batman", "intel_endeavor", "intel_zappa", "piix", "piix4", "vt82c586b", "sio", "cmd640", "scat", "scatsx", "headland", "suntac286", "apic", "ioapic", NULL};

/*The cards a plugin can run, by the names plugins call them, and the name of
  each one's device_t, by which device_add() finds it (c_card_add()).*/
#define MAX_CARDS 64
static const struct {
        const char *name;
        const char *device;
} cards[] = {{"cms", "Creative Music System / Game Blaster"}, {NULL, NULL}};

/*The name of a chipset or a card (kind) as in the lists above, or NULL.*/
static const char *known_part(const char *kind, const char *name) {
        int c;

        if (!strcmp(kind, "card")) {
                for (c = 0; cards[c].name; c++)
                        if (!strcmp(cards[c].name, name))
                                return cards[c].name;
        } else {
                for (c = 0; chipset_names[c]; c++)
                        if (!strcmp(chipset_names[c], name))
                                return chipset_names[c];
        }
        return NULL;
}

/*The plugin that has chipset or card name, or NULL.*/
static c_plugin_t *part_plugin(const char *kind, const char *name) {
        int c, i;

        for (c = 0; c < plugin_count; c++)
                for (i = 0; i < plugins[c].part_count; i++)
                        if (!strcmp(plugins[c].kind, kind) && !strcmp(plugins[c].parts[i], name))
                                return &plugins[c];
        return NULL;
}

/*The chipsets or the cards of "implements"; one another plugin has taken
  already is left to that plugin.*/
static int read_parts(c_plugin_t *p) {
        char list[sizeof(p->implements_line)];
        char *t;

        snprintf(list, sizeof(list), "%s", p->implements_line);
        for (t = strtok(list, ","); t; t = strtok(NULL, ",")) {
                const char *name = trim(t), *part;

                if (!name[0])
                        continue;
                part = known_part(p->kind, name);
                if (!part || p->part_count >= MAX_PARTS) {
                        pclog("C plugin %s: unknown %s '%s'\n", p->name, p->kind, name);
                        return -1;
                }
                if (part_plugin(p->kind, part)) {
                        pclog("C plugin %s: %s %s already runs on plugin %s, not taking it\n", p->name, p->kind, part,
                              part_plugin(p->kind, part)->name);
                        continue;
                }
                p->parts[p->part_count++] = part;
        }
        if (!p->part_count) {
                pclog("C plugin %s: implements no %s that is free\n", p->name, p->kind);
                return -1;
        }
        return 0;
}

static int read_implements(c_plugin_t *p) {
        char list[sizeof(p->implements_line)];
        char *t;

        if (strcmp(p->kind, "cpu"))
                return read_parts(p);
        snprintf(list, sizeof(list), "%s", p->implements_line);
        for (t = strtok(list, ","); t; t = strtok(NULL, ",")) {
                char *name = trim(t);
                int type = cpu_type_from_name(name);

                if (name[0]) {
                        if (type < 0 || type >= MAX_TYPES || p->type_count >= MAX_TYPES) {
                                pclog("C plugin %s: unknown CPU type '%s'\n", p->name, name);
                                return -1;
                        }
                        p->types[p->type_count++] = type;
                }
        }
        return 0;
}

/*Add the model of one "model = TABLE, LIKE, NAME[, TYPE][, field=value...]"
  line for plugin number plugin.*/
static int add_model(c_plugin_t *p, int plugin, const char *line) {
        char copy[512];
        char *fields[16], *t;
        const char *error = NULL;
        int count = 0, c, index, type;
        CPU *cpus, model;

        snprintf(copy, sizeof(copy), "%s", line);
        for (t = strtok(copy, ","); t && count < 16; t = strtok(NULL, ","))
                fields[count++] = trim(t);
        if (count < 3 || !fields[0][0] || !fields[1][0] || !fields[2][0]) {
                pclog("C plugin %s: model = '%s' needs a table, the model it copies and a name\n", p->name, line);
                return -1;
        }
        cpus = cpu_table_get(fields[0]);
        if (!cpus) {
                pclog("C plugin %s: no CPU table '%s'\n", p->name, fields[0]);
                return -1;
        }
        for (c = 0; cpus[c].cpu_type != -1; c++)
                if (!strcmp(cpus[c].name, fields[1]))
                        break;
        if (cpus[c].cpu_type == -1) {
                pclog("C plugin %s: CPU table '%s' has no model '%s'\n", p->name, fields[0], fields[1]);
                return -1;
        }
        if (strlen(fields[2]) >= sizeof(model.name) || model_count >= MAX_MODELS) {
                pclog("C plugin %s: model name '%s' too long, or too many models\n", p->name, fields[2]);
                return -1;
        }
        model = cpus[c];
        strcpy(model.name, fields[2]);
        type = model.cpu_type;
        for (c = 3; c < count; c++) {
                char *eq = strchr(fields[c], '=');

                if (!eq) {
                        if (c != 3) {
                                pclog("C plugin %s: model %s: '%s' is not field=value\n", p->name, model.name, fields[c]);
                                return -1;
                        }
                        type = cpu_type_from_name(fields[c]);
                        if (type < 0 || cpu_type_base(type) != model.cpu_type) {
                                pclog("C plugin %s: model '%s' cannot be of type '%s': it is a copy of a %s\n", p->name,
                                      model.name, fields[c], cpu_type_name(model.cpu_type));
                                return -1;
                        }
                        continue;
                }
                *eq = 0;
                if (!strcmp(trim(fields[c]), "speed"))
                        model.rspeed = atoi(eq + 1);
                else if (!strcmp(trim(fields[c]), "multi"))
                        model.multi = atoi(eq + 1);
                else if (!strcmp(trim(fields[c]), "pci_speed"))
                        model.pci_speed = atoi(eq + 1);
                else if (!strcmp(trim(fields[c]), "cpuid_model"))
                        model.cpuid_model = (uint32_t)strtoul(eq + 1, NULL, 0);
                else if (!strcmp(trim(fields[c]), "edx_reset"))
                        model.edx_reset = (uint32_t)strtoul(eq + 1, NULL, 0);
                else {
                        pclog("C plugin %s: model %s: unknown field '%s'\n", p->name, model.name, fields[c]);
                        return -1;
                }
        }
        index = cpu_table_add(fields[0], &model, &error);
        if (index < 0) {
                pclog("C plugin %s: cannot add model '%s' to table '%s': %s\n", p->name, model.name, fields[0], error);
                return -1;
        }
        snprintf(models_added[model_count].table, sizeof(models_added[model_count].table), "%s", fields[0]);
        models_added[model_count].index = index;
        models_added[model_count].plugin = plugin;
        models_added[model_count].type = type;
        model_count++;
        return 0;
}

#if defined(__x86_64__) || defined(_M_X64)
#define HOST_NAME "x86_64"
#elif defined(__aarch64__) || defined(_M_ARM64)
#define HOST_NAME "arm64"
#elif defined(__i386__) || defined(_M_IX86)
#define HOST_NAME "i386"
#else
#define HOST_NAME "other"
#endif

/*Whether this host is in the list of hosts = (aarch64 is a name for arm64).*/
static int read_hosts(char *list) {
        char *t = strtok(list, ",");

        while (t) {
                char *name = trim(t);

                if (!strcmp(name, HOST_NAME) || (!strcmp(name, "aarch64") && !strcmp(HOST_NAME, "arm64")))
                        return 1;
                t = strtok(NULL, ",");
        }
        return 0;
}

static int read_manifest(c_plugin_t *p) {
        char path[1100], line[1024];
        FILE *f;
        int n = 0;

        snprintf(path, sizeof(path), "%s/plugin.ini", p->dir);
        f = fopen(path, "rt");
        if (!f)
                return -1;
        p->api = 1;
        p->enabled = 1;
        while (fgets(line, sizeof(line), f)) {
                char *eq, *key, *value;

                n++;
                key = trim(line);
                if (!key[0] || key[0] == '#' || key[0] == ';')
                        continue;
                eq = strchr(key, '=');
                if (!eq) {
                        pclog("C plugin %s: line %d of plugin.ini is not key = value\n", p->dir, n);
                        fclose(f);
                        return -1;
                }
                *eq = 0;
                value = trim(eq + 1);
                key = trim(key);
                if (!strcmp(key, "name"))
                        snprintf(p->name, sizeof(p->name), "%s", value);
                else if (!strcmp(key, "kind"))
                        snprintf(p->kind, sizeof(p->kind), "%s", value);
                else if (!strcmp(key, "description"))
                        snprintf(p->description, sizeof(p->description), "%s", value);
                else if (!strcmp(key, "api"))
                        p->api = atoi(value);
                else if (!strcmp(key, "enabled"))
                        p->enabled = atoi(value) != 0;
                else if (!strcmp(key, "hosts"))
                        p->other_host = !read_hosts(value);
                else if (!strcmp(key, "base"))
                        snprintf(p->base, sizeof(p->base), "%s", value);
                else if (!strcmp(key, "types"))
                        snprintf(p->types_line, sizeof(p->types_line), "%s", value);
                else if (!strcmp(key, "implements"))
                        snprintf(p->implements_line, sizeof(p->implements_line), "%s", value);
                else if (!strcmp(key, "model")) {
                        if (p->model_line_count >= MAX_MODEL_LINES) {
                                pclog("C plugin %s: too many models\n", p->dir);
                                fclose(f);
                                return -1;
                        }
                        p->model_lines[p->model_line_count++] = strdup(value);
                } else
                        pclog("C plugin %s: plugin.ini: unknown key '%s' left out\n", p->dir, key);
        }
        fclose(f);
        if (!p->name[0] || (strcmp(p->kind, "cpu") && strcmp(p->kind, "chipset") && strcmp(p->kind, "card"))) {
                pclog("C plugin %s: plugin.ini needs a name, and kind = cpu, chipset or card\n", p->dir);
                return -1;
        }
        if (p->api > C_PLUGIN_API_VERSION) {
                pclog("C plugin %s: needs version %d of the plugin API, this MetaPC has version %d\n", p->name, p->api,
                      C_PLUGIN_API_VERSION);
                return -1;
        }
        if (p->api < 2 && (p->types_line[0] || p->model_line_count)) {
                pclog("C plugin %s: types and model need api = 2\n", p->name);
                return -1;
        }
        if (p->api < 4 && p->base[0]) {
                pclog("C plugin %s: base needs api = 4\n", p->name);
                return -1;
        }
        if (!strcmp(p->kind, "chipset") && (p->api < 3 || p->types_line[0] || p->model_line_count)) {
                pclog("C plugin %s: a chipset plugin needs api = 3, and has no types or model\n", p->name);
                return -1;
        }
        if (!strcmp(p->kind, "card") && (p->api < 5 || p->types_line[0] || p->model_line_count)) {
                pclog("C plugin %s: a card plugin needs api = 5, and has no types or model\n", p->name);
                return -1;
        }
        return 0;
}

static void free_model_lines(c_plugin_t *p) {
        int c;

        for (c = 0; c < p->model_line_count; c++)
                free(p->model_lines[c]);
        p->model_line_count = 0;
}

/*Add the plugin in dir. force: load it even if its manifest says enabled = 0.
  Returns 0, 1 if it is left out (disabled, or a plugin of the same name came
  first), or -1.*/
static int add_plugin(const char *dir, int force) {
        c_plugin_t *p;
        int c;

        if (plugin_count >= MAX_PLUGINS) {
                pclog("C plugin %s: too many C plugins\n", dir);
                return -1;
        }
        p = &plugins[plugin_count];
        memset(p, 0, sizeof(*p));
        snprintf(p->dir, sizeof(p->dir), "%s", dir);
        if (read_manifest(p)) {
                free_model_lines(p);
                return -1;
        }
        for (c = 0; c < plugin_count; c++) {
                if (!strcmp(plugins[c].name, p->name)) {
                        pclog("C plugin %s: replaced by the %s found earlier (%s)\n", dir, p->name, plugins[c].dir);
                        free_model_lines(p);
                        return 1;
                }
        }
        for (c = 0; c < disabled_count && !force; c++) {
                if (!strcmp(disabled_names[c], p->name)) {
                        pclog("C plugin %s: left out, the %s found earlier is disabled\n", dir, p->name);
                        free_model_lines(p);
                        return 1;
                }
        }
        if (!p->enabled && !force) {
                pclog("C plugin %s: disabled in its plugin.ini\n", p->name);
                if (disabled_count < MAX_PLUGINS)
                        snprintf(disabled_names[disabled_count++], sizeof(disabled_names[0]), "%s", p->name);
                free_model_lines(p);
                return 1;
        }
        if (p->other_host) {
                pclog("C plugin %s: not for this host (%s), see hosts in its plugin.ini\n", p->name, HOST_NAME);
                free_model_lines(p);
                return 1;
        }
        if (add_types(p) || read_implements(p)) {
                free_model_lines(p);
                return -1;
        }
        /*Models go in last: they cannot be taken out of the tables again. The
          ones added before a bad line stay, but run like the other models of
          their type.*/
        for (c = 0; c < p->model_line_count; c++) {
                if (add_model(p, plugin_count, p->model_lines[c])) {
                        int m;

                        for (m = 0; m < model_count; m++)
                                if (models_added[m].plugin == plugin_count)
                                        models_added[m].plugin = -1;
                        free_model_lines(p);
                        return -1;
                }
        }
        free_model_lines(p);
        plugin_count++;
        for (c = 0; c < p->type_count; c++) {
                if (type_plugin[p->types[c]])
                        pclog("C plugin %s: CPU type %s already runs on C core %s, not taking it\n", p->name,
                              cpu_type_name(p->types[c]), plugins[type_plugin[p->types[c]] - 1].name);
                else
                        type_plugin[p->types[c]] = plugin_count;
        }
        return 0;
}

int c_plugins_load_dir(const char *dir) { return add_plugin(dir, 1) < 0 ? -1 : 0; }

/*Called by c-plugins-find.c for each plugin directory it finds.*/
void c_plugins_found(const char *dir) { add_plugin(dir, 0); }

/* ---- Compiling ---- */

static void tcc_message(void *opaque, const char *msg) {
        c_plugin_t *p = opaque;

        if (p->messages++ < MAX_LOGGED_MESSAGES)
                pclog("C plugin %s: %s\n", p->name, msg);
        else if (p->messages == MAX_LOGGED_MESSAGES + 1)
                pclog("C plugin %s: more messages left out\n", p->name);
}

/*Sizes the plugin must agree on with MetaPC: if a header the plugin compiled
  against differs from MetaPC's (a stale SDK, a copy of a header that changed
  a structure), the plugin would read the wrong fields.*/
#define LAYOUT_CHECK                                                                                                             \
        "#include <stddef.h>\n"                                                                                                  \
        "#include \"ibm.h\"\n"                                                                                                   \
        "#include \"cpu.h\"\n"                                                                                                   \
        "#include \"x86.h\"\n"                                                                                                   \
        "#include \"mem.h\"\n"                                                                                                   \
        "#include \"device.h\"\n"                                                                                                \
        "const unsigned metapc_layout[] = {sizeof(cpu_state_t), offsetof(cpu_state_t, ST), offsetof(cpu_state_t, MM),\n"       \
        "        sizeof(x86seg), sizeof(page_t), offsetof(page_t, dirty_mask), sizeof(CPU),\n"                                   \
        "        sizeof(device_t)};\n"

static const unsigned host_layout[] = {sizeof(cpu_state_t), offsetof(cpu_state_t, ST), offsetof(cpu_state_t, MM),
                                       sizeof(x86seg),      sizeof(page_t),              offsetof(page_t, dirty_mask),
                                       sizeof(CPU),         sizeof(device_t)};

static void add_sdk_paths(TCCState *s) {
        name_list_t files = {{0}, 0}, dirs = {{0}, 0};
        char path[1100];
        int c;

        snprintf(path, sizeof(path), "%s/private", sdk_dir);
        tcc_add_include_path(s, path);
        read_dir(path, &files, &dirs);
        for (c = 0; c < dirs.count; c++) {
                snprintf(path, sizeof(path), "%s/private/%s", sdk_dir, dirs.names[c]);
                tcc_add_include_path(s, path);
        }
        snprintf(path, sizeof(path), "%s/public", sdk_dir);
        tcc_add_include_path(s, path);
        list_free(&files);
        list_free(&dirs);
}

static void define_host_build(TCCState *s) {
        char v[16];

        /*What MetaPC's own build defines that its headers look at.*/
#ifdef RELEASE_BUILD
        tcc_define_symbol(s, "RELEASE_BUILD", NULL);
#endif
#ifdef PLUGIN_ENGINE
        tcc_define_symbol(s, "PLUGIN_ENGINE", NULL);
#endif
#ifdef _FILE_OFFSET_BITS
        tcc_define_symbol(s, "_FILE_OFFSET_BITS", "64");
#endif
#if defined(_WIN32)
        /*MinGW gcc defines these, TinyCC only _WIN32 and _WIN64; the dynarec's
          x86-64 backend picks the calling convention with #if WIN64.*/
        tcc_define_symbol(s, "WIN32", "1");
#endif
#if defined(_WIN64)
        tcc_define_symbol(s, "WIN64", "1");
#endif
        snprintf(v, sizeof(v), "%d", C_PLUGIN_API_VERSION);
        tcc_define_symbol(s, "METAPC_C_PLUGIN", v);
}

/*The loaded plugin named name, or NULL.*/
static c_plugin_t *find_plugin(const char *name) {
        int c;

        for (c = 0; c < plugin_count; c++)
                if (!strcmp(plugins[c].name, name))
                        return &plugins[c];
        return NULL;
}

/*The directories and the .c files p compiles: its own, then those of its
  base, the base's base, ... (each directory ahead of the bases' on the
  include path), where a file of a plugin replaces the file at the same path
  in the plugins it is built on.*/
static int plugin_files(c_plugin_t *p, name_list_t *dirs, name_list_t *files) {
        c_plugin_t *chain[MAX_BASE_DEPTH + 1];
        name_list_t rels = {{0}, 0}; /*the paths of files within their plugin*/
        int depth = 0, c, f, g;

        chain[depth++] = p;
        while (chain[depth - 1]->base[0]) {
                c_plugin_t *base = find_plugin(chain[depth - 1]->base);

                if (!base || strcmp(base->kind, p->kind)) {
                        pclog("C plugin %s: its base %s is not loaded (missing, disabled, for another host, or not a %s "
                              "plugin)\n",
                              p->name, chain[depth - 1]->base, p->kind);
                        return -1;
                }
                for (c = 0; c < depth; c++) {
                        if (chain[c] == base) {
                                pclog("C plugin %s: its bases make a loop (%s)\n", p->name, base->name);
                                return -1;
                        }
                }
                if (depth > MAX_BASE_DEPTH) {
                        pclog("C plugin %s: more than %d bases deep\n", p->name, MAX_BASE_DEPTH);
                        return -1;
                }
                chain[depth++] = base;
        }
        for (c = 0; c < depth; c++) {
                name_list_t own = {{0}, 0};
                size_t len = strlen(chain[c]->dir);

                walk(chain[c]->dir, dirs, &own);
                for (f = 0; f < own.count; f++) {
                        const char *rel = own.names[f] + len;

                        for (g = 0; g < rels.count; g++)
                                if (!strcmp(rels.names[g], rel))
                                        break;
                        if (g == rels.count) {
                                list_add(&rels, rel);
                                list_add(files, own.names[f]);
                        }
                }
                list_free(&own);
        }
        list_free(&rels);
        return 0;
}

/*The address of a variable of MetaPC's (or a table's) for the plugin compiled for CPU cpu.*/
static void *export_addr(const c_export_t *e, int cpu) { return e->cpu_addr ? e->cpu_addr(&cpu_ctxs[cpu]) : e->addr; }

/*A chipset or card plugin is compiled once, and runs on the thread of any CPU of the machine: a
  variable of each CPU (cpu_ctx.h) has to be the running CPU's there, as in MetaPC's own code. Where
  the variable is in the CPU's context, or -1: one variable for every CPU, or a CPU plugin, which has
  a copy for each.*/
static ptrdiff_t running_cpu_offset(const c_plugin_t *p, const c_export_t *e) {
        ptrdiff_t offset;

        if (!strcmp(p->kind, "cpu") || !e->cpu_addr)
                return -1;
        offset = (char *)export_addr(e, 0) - (char *)&cpu_ctxs[0];
        if (offset < 0 || offset >= (ptrdiff_t)sizeof(cpu_ctx_t) || (char *)export_addr(e, 1) != (char *)&cpu_ctxs[1] + offset)
                return -1;
        return offset;
}

/*The running CPU's context, which those plugins call.*/
static void *running_cpu(void) { return cpu_cur; }

static int compile(c_plugin_t *p) {
        name_list_t dirs = {{0}, 0}, files = {{0}, 0};
        const c_export_t *e;
        char *glue = NULL;
        size_t glue_size = 1;
        const unsigned *layout;
        int (*init)(void);
        int c, ok = 0;
        clock_t t0 = clock();

        if (!sdk_dir[0] || !tcc_dir[0]) {
                pclog("C plugin %s: the plugin SDK or TinyCC's files were not found next to MetaPC\n", p->name);
                return -1;
        }
        p->tcc = tcc_new();
        if (!p->tcc) {
                pclog("C plugin %s: TinyCC could not start\n", p->name);
                return -1;
        }
        tcc_set_error_func(p->tcc, p, tcc_message);
        tcc_set_lib_path(p->tcc, tcc_dir);
#if !defined(_WIN32)
        /*Not the system's headers and C library, which may not be installed:
          the SDK's own headers, TinyCC's (stddef.h, stdarg.h, ...), and its
          run-time library, added after the plugin's files. MetaPC gives the
          C library functions (c-exports.h).*/
        tcc_set_options(p->tcc, "-nostdinc -nostdlib");
        {
                char path[1100];

                snprintf(path, sizeof(path), "%s/libc", sdk_dir);
                tcc_add_sysinclude_path(p->tcc, path);
                snprintf(path, sizeof(path), "%s/include", tcc_dir);
                tcc_add_sysinclude_path(p->tcc, path);
        }
#endif
        tcc_set_output_type(p->tcc, TCC_OUTPUT_MEMORY);

        if (plugin_files(p, &dirs, &files))
                goto out;
        for (c = 0; c < dirs.count; c++)
                tcc_add_include_path(p->tcc, dirs.names[c]);
        add_sdk_paths(p->tcc);
        define_host_build(p->tcc);

        /*The pointers to MetaPC's variables, on their own (the headers declare
          them with their real types once the macros are in), then a macro for
          each one. A variable of the running CPU (running_cpu_offset()) has a
          function that gives its address in place of a pointer.*/
        for (e = c_exports; e->name; e++)
                if (e->kind == C_EXPORT_DATA || e->kind == C_EXPORT_TABLE_PTR)
                        glue_size += strlen(e->name) + 112;
        glue_size += 64; /*metapc_running_cpu()*/
        glue = malloc(glue_size);
        strcpy(glue, "void *metapc_running_cpu(void);\n");
        for (e = c_exports; e->name; e++) {
                if (e->kind == C_EXPORT_DATA || e->kind == C_EXPORT_TABLE_PTR) {
                        ptrdiff_t offset = running_cpu_offset(p, e);
                        size_t used = strlen(glue);

                        if (offset >= 0)
                                snprintf(glue + used, glue_size - used,
                                         "void *metapc_host_%s(void) { return (char *)metapc_running_cpu() + %d; }\n", e->name,
                                         (int)offset);
                        else
                                snprintf(glue + used, glue_size - used, "void *metapc_host_%s;\n", e->name);
                }
        }
        if (tcc_compile_string(p->tcc, glue) < 0) {
                pclog("C plugin %s: the pointers to MetaPC's variables do not compile\n", p->name);
                goto out;
        }
        for (e = c_exports; e->name; e++) {
                if (e->kind == C_EXPORT_DATA || e->kind == C_EXPORT_TABLE_PTR) {
                        char macro[128];

                        snprintf(macro, sizeof(macro), running_cpu_offset(p, e) >= 0 ? "(*metapc_host_%s())" : "(*metapc_host_%s)",
                                 e->name);
                        tcc_define_symbol(p->tcc, e->name, macro);
                }
        }
        if (tcc_compile_string(p->tcc, LAYOUT_CHECK) < 0) {
                pclog("C plugin %s: the plugin SDK does not compile\n", p->name);
                goto out;
        }
        for (c = 0; c < files.count; c++) {
                if (tcc_add_file(p->tcc, files.names[c]) < 0) {
                        pclog("C plugin %s: %s does not compile\n", p->name, files.names[c]);
                        goto out;
                }
        }
        /*MetaPC's functions before TinyCC's run-time library, so that the
          library does not bring in its own copy of one (__clear_cache on
          Linux arm64) to clash with MetaPC's.*/
        for (e = c_exports; e->name; e++)
                if (e->kind == C_EXPORT_FUNC)
                        tcc_add_symbol(p->tcc, e->name, e->addr);
        tcc_add_symbol(p->tcc, "metapc_running_cpu", running_cpu);
#if !defined(_WIN32)
        {
                char path[1100];

                snprintf(path, sizeof(path), "%s/libtcc1.a", tcc_dir);
                if (tcc_add_file(p->tcc, path) < 0) {
                        pclog("C plugin %s: TinyCC's run-time library %s is missing\n", p->name, path);
                        goto out;
                }
        }
#endif
        if (tcc_relocate(p->tcc) < 0) {
                pclog("C plugin %s: does not link\n", p->name);
                goto out;
        }

        layout = tcc_get_symbol(p->tcc, "metapc_layout");
        if (!layout || memcmp(layout, host_layout, sizeof(host_layout))) {
                pclog("C plugin %s: it sees MetaPC's structures laid out differently from MetaPC (an old plugin SDK, or a "
                      "copy of a header that differs)\n",
                      p->name);
                goto out;
        }
        for (e = c_exports; e->name; e++) {
                if (e->kind == C_EXPORT_DATA || e->kind == C_EXPORT_TABLE_PTR) {
                        char name[128];
                        void **ptr;

                        if (running_cpu_offset(p, e) >= 0)
                                continue;
                        snprintf(name, sizeof(name), "metapc_host_%s", e->name);
                        ptr = tcc_get_symbol(p->tcc, name);
                        *ptr = export_addr(e, p->cpu);
                } else if (e->kind == C_EXPORT_TABLE) {
                        void *own = tcc_get_symbol(p->tcc, e->name);

                        if (own && p->table_count < MAX_TABLES) {
                                p->tables[p->table_count].host = e->addr;
                                p->tables[p->table_count].own = own;
                                p->table_count++;
                        }
                }
        }
        if (!strcmp(p->kind, "chipset")) {
                p->chipset_start = (int (*)(const char *))tcc_get_symbol(p->tcc, "metapc_chipset_start");
                p->chipset_reset = (void (*)(const char *))tcc_get_symbol(p->tcc, "metapc_chipset_reset");
                init = (int (*)(void))tcc_get_symbol(p->tcc, "metapc_chipset_init");
                if (!p->chipset_start) {
                        pclog("C plugin %s: no metapc_chipset_start()\n", p->name);
                        goto out;
                }
                if (init && init()) {
                        pclog("C plugin %s: metapc_chipset_init() refused to start\n", p->name);
                        goto out;
                }
        } else if (!strcmp(p->kind, "card")) {
                p->card_device = (device_t * (*)(const char *)) tcc_get_symbol(p->tcc, "metapc_card_device");
                if (!p->card_device) {
                        pclog("C plugin %s: no metapc_card_device()\n", p->name);
                        goto out;
                }
        } else {
                p->exec = (void (*)(int))tcc_get_symbol(p->tcc, "metapc_cpu_exec");
                p->reset = (void (*)(void))tcc_get_symbol(p->tcc, "metapc_cpu_reset");
                p->run = (void (*)(void))tcc_get_symbol(p->tcc, "metapc_cpu_run");
                init = (int (*)(void))tcc_get_symbol(p->tcc, "metapc_cpu_init");
                if (!p->exec) {
                        pclog("C plugin %s: no metapc_cpu_exec()\n", p->name);
                        goto out;
                }
                if (init) {
                        /*It sets its CPU's code cache up, which MetaPC's functions it calls see as the
                          running CPU's.*/
                        cpu_ctx_t *cur = cpu_cur;
                        int refused;

                        cpu_cur_set(&cpu_ctxs[p->cpu]);
                        refused = init();
                        cpu_cur_set(cur);
                        if (refused) {
                                pclog("C plugin %s: metapc_cpu_init() refused to start\n", p->name);
                                goto out;
                        }
                }
        }
        ok = 1;
        if (strcmp(p->kind, "cpu"))
                pclog("C plugin %s: %d files compiled with TinyCC in %.0f ms\n", p->name, files.count,
                      (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC);
        else
                pclog("C plugin %s: %d files compiled with TinyCC in %.0f ms, %d opcode tables of its own\n", p->name,
                      files.count, (double)(clock() - t0) * 1000.0 / CLOCKS_PER_SEC, p->table_count);
out:
        free(glue);
        list_free(&dirs);
        list_free(&files);
        if (!ok) {
                tcc_delete(p->tcc);
                p->tcc = NULL;
                return -1;
        }
        return 0;
}

/* ---- CPU cores ---- */

static CPU *selected_for;
static c_plugin_t *selected;
static c_plugin_t *running; /*the core whose tables are in, or NULL*/
static int in_exec;         /*running is in c_cpu_exec()*/

int c_cpu_contexts = 1;

/*The entry of models_added for a model, or NULL for a built-in model.*/
static c_plugin_model_t *added_model(CPU *cpu) {
        int c;

        for (c = 0; c < model_count; c++)
                if (cpu == cpu_table_get(models_added[c].table) + models_added[c].index)
                        return &models_added[c];
        return NULL;
}

/*The plugin that runs cpu, or NULL for the built-in core.*/
static c_plugin_t *plugin_for(CPU *cpu) {
        c_plugin_model_t *m = added_model(cpu);
        int type = m ? m->type : cpu->cpu_type;

        /*A model whose plugin was refused runs on the plugin that runs its
          type, or else like the other models of the built-in type it is set
          up like.*/
        if (m && m->plugin >= 0 && m->plugin < plugin_count)
                return &plugins[m->plugin];
        if (type >= 0 && type < MAX_TYPES && type_plugin[type])
                return &plugins[type_plugin[type] - 1];
        type = cpu->cpu_type;
        if (type >= 0 && type < MAX_TYPES && type_plugin[type])
                return &plugins[type_plugin[type] - 1];
        return NULL;
}

/*Point the table pointers at the plugin's tables (in = 1) or back at
  MetaPC's (in = 0).*/
static void swap_tables(c_plugin_t *p, int in) {
        const c_export_t *e;
        int c;

        for (e = c_exports; e->name; e++) {
                void **ptr;

                if (e->kind != C_EXPORT_TABLE_PTR)
                        continue;
                ptr = export_addr(e, p->cpu);
                for (c = 0; c < p->table_count; c++) {
                        if (*ptr == (in ? p->tables[c].host : p->tables[c].own)) {
                                *ptr = in ? p->tables[c].own : p->tables[c].host;
                                break;
                        }
                }
        }
}

/*The core that runs CPU cpu: the running core, or its copy for that CPU (NULL if not made yet).*/
static c_plugin_t *core_for_cpu(int cpu) {
        if (!running)
                return NULL;
        return cpu ? running->cpu_copy[cpu] : running;
}

/*MetaPC reset the CPU (codegen_reset(), for the running CPU): its core forgets its translations
  too.*/
static void reset_hook(void) {
        c_plugin_t *core = core_for_cpu(cpu_cur->index);

        if (core && core->reset)
                core->reset();
}

static void stop_running(void) {
        if (running) {
                swap_tables(running, 0);
                running = NULL;
                codegen_reset_hook = NULL;
        }
}

void c_cpu_release(void) {
        stop_running();
        selected_for = NULL;
}

int c_cpu_ready(void) {
        if (!cpu_s) {
                stop_running();
                return 0;
        }
        if (cpu_s != selected_for) {
                selected_for = cpu_s;
                selected = plugin_for(cpu_s);
        }
        /*The plugin always runs its CPUs, whatever the machine's settings
          ask of the built-in cores (the recompiler on or off); only a core
          that cannot run the other CPUs' turns steps aside, on a
          multiprocessor board.*/
        if (!selected) {
                stop_running();
                return 0;
        }
        if (!selected->state)
                selected->state = compile(selected) ? -1 : 1;
        if (selected->state < 0 || (c_cpu_contexts > 1 && !selected->run)) {
                stop_running();
                return 0;
        }
        if (running != selected) {
                stop_running();
                running = selected;
                codegen_reset_hook = reset_hook;
                /*Pages may have changed while other cores ran.*/
                if (running->reset)
                        running->reset();
        }
        return 1;
}

void c_cpu_exec(int cycs) {
        /*cpu_set() points the table pointers at MetaPC's tables again whenever
          it sets the CPU up.*/
        swap_tables(running, 1);
        in_exec = 1;
        running->exec(cycs);
        in_exec = 0;
}

void c_cpu_exec_with(void (*exec)(int cycs), int cycs) {
        swap_tables(running, 1);
        in_exec = 1;
        exec(cycs);
        in_exec = 0;
}

/*The running core's copy for CPU cpu (> 0), compiled the first time: NULL if it cannot be.*/
static c_plugin_t *cpu_copy(int cpu) {
        c_plugin_t *copy = running->cpu_copy[cpu];

        if (!copy) {
                copy = malloc(sizeof(c_plugin_t));
                *copy = *running;
                copy->state = 0;
                copy->tcc = NULL;
                copy->messages = 0;
                copy->exec = NULL;
                copy->reset = NULL;
                copy->run = NULL;
                copy->table_count = 0;
                copy->cpu = cpu;
                copy->tables_in = 0;
                memset(copy->cpu_copy, 0, sizeof(copy->cpu_copy));
                running->cpu_copy[cpu] = copy;
        }
        if (!copy->state) {
                copy->state = compile(copy) ? -1 : 1;
                if (copy->state > 0)
                        pclog("C plugin %s compiled again for CPU %d\n", copy->name, cpu);
        }
        if (copy->state < 0 || !copy->run)
                return NULL;
        if (!copy->tables_in) {
                swap_tables(copy, 1);
                copy->tables_in = 1;
        }
        return copy;
}

void c_cpu_run(void) {
        int cpu = cpu_cur->index;

        if (!cpu)
                running->run();
        else
                cpu_copy(cpu)->run();
}

int c_cpu_can_run(int cpu) { return c_cpu_running() && (!cpu || cpu_copy(cpu)); }

void c_cpu_cpus_reset(void) {
        int c, cpu;

        for (c = 0; c < plugin_count; c++) {
                for (cpu = 1; cpu < CPU_CTX_MAX; cpu++) {
                        c_plugin_t *copy = plugins[c].cpu_copy[cpu];

                        if (copy && copy->state > 0) {
                                cpu_ctx_t *cur = cpu_cur;

                                copy->tables_in = 0;
                                cpu_cur_set(&cpu_ctxs[cpu]);
                                if (copy->reset)
                                        copy->reset();
                                cpu_cur_set(cur);
                        }
                }
        }
}

int c_cpu_running(void) { return in_exec && running && running->run; }

const char *c_cpu_name(void) { return c_cpu_ready() ? running->name : NULL; }

void c_cpu_report(void) {
        int c, t;

        for (c = 0; c < plugin_count; c++) {
                char list[512] = "";

                if (strcmp(plugins[c].kind, "cpu"))
                        continue;
                for (t = 0; t < MAX_TYPES; t++) {
                        if (type_plugin[t] == c + 1) {
                                strncat(list, " ", sizeof(list) - strlen(list) - 1);
                                strncat(list, cpu_type_name(t), sizeof(list) - strlen(list) - 1);
                        }
                }
                for (t = 0; t < model_count; t++) {
                        if (models_added[t].plugin == c) {
                                CPU *cpus = cpu_table_get(models_added[t].table);

                                strncat(list, " ", sizeof(list) - strlen(list) - 1);
                                strncat(list, cpus[models_added[t].index].name, sizeof(list) - strlen(list) - 1);
                        }
                }
                pclog("C CPU core %s (%s) runs:%s\n", plugins[c].name, plugins[c].dir, list[0] ? list : " nothing");
        }
}

/* ---- Chipsets (kind "chipset") ---- */

int c_chipset_enabled = 1;

int chipset_pci_card;
int chipset_apic_cpus;
uint32_t chipset_ioapic_base;
uint8_t chipset_ioapic_id;
void (*chipset_pci_reset)(void);

/*The port handlers a chipset or card plugin sets while it starts, taken out
  again if the start fails.*/
#define MAX_START_HANDLERS 64

typedef struct start_handler_t {
        uint16_t base;
        int size;
        uint8_t (*inb)(uint16_t addr, void *priv);
        uint16_t (*inw)(uint16_t addr, void *priv);
        uint32_t (*inl)(uint16_t addr, void *priv);
        void (*outb)(uint16_t addr, uint8_t val, void *priv);
        void (*outw)(uint16_t addr, uint16_t val, void *priv);
        void (*outl)(uint16_t addr, uint32_t val, void *priv);
        void *priv;
} start_handler_t;

static start_handler_t start_handlers[MAX_START_HANDLERS];
static int start_handler_count;
static int starting; /*a chipset plugin's start, or a card's init, is running*/

void c_export_io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                            uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                            void (*outb)(uint16_t addr, uint8_t val, void *priv),
                            void (*outw)(uint16_t addr, uint16_t val, void *priv),
                            void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv) {
        if (starting && start_handler_count < MAX_START_HANDLERS) {
                start_handler_t *h = &start_handlers[start_handler_count++];

                h->base = base;
                h->size = size;
                h->inb = inb;
                h->inw = inw;
                h->inl = inl;
                h->outb = outb;
                h->outw = outw;
                h->outl = outl;
                h->priv = priv;
        }
        io_sethandler(base, size, inb, inw, inl, outb, outw, outl, priv);
}

static void start_handlers_begin(void) {
        start_handler_count = 0;
        starting = 1;
}

/*The start is over: if it failed, its port handlers go.*/
static void start_handlers_end(int failed) {
        int c;

        starting = 0;
        for (c = 0; failed && c < start_handler_count; c++) {
                start_handler_t *h = &start_handlers[c];

                io_removehandler(h->base, h->size, h->inb, h->inw, h->inl, h->outb, h->outw, h->outl, h->priv);
        }
}

int c_chipset_start(const char *name) {
        c_plugin_t *p;
        int failed;

        if (!c_chipset_enabled)
                return 0;
        p = part_plugin("chipset", name);
        if (!p || p->state < 0)
                return 0;
        if (!p->state)
                p->state = compile(p) ? -1 : 1;
        if (p->state < 0) {
                pclog("C chipset plugin %s could not be loaded (see above), chipset %s runs on its built-in C code\n", p->name,
                      name);
                return 0;
        }
        /*The windows of the machine before (its memory map is gone).*/
        mem_windows_clear();
        start_handlers_begin();
        failed = p->chipset_start(name);
        start_handlers_end(failed);
        if (failed) {
                mem_windows_clear();
                p->state = -1;
                pclog("C chipset plugin %s: metapc_chipset_start() failed, dropped: chipset %s runs on its built-in C "
                      "code\n",
                      p->name, name);
                return 0;
        }
        pclog("Chipset %s set up by C plugin %s\n", name, p->name);
        return 1;
}

int c_chipset_reset(const char *name) {
        c_plugin_t *p;

        if (!c_chipset_enabled)
                return 0;
        p = part_plugin("chipset", name);
        if (!p || p->state <= 0)
                return 0;
        if (p->chipset_reset)
                p->chipset_reset(name);
        return 1;
}

static void report_parts(const char *kind) {
        int c, i;

        for (c = 0; c < plugin_count; c++) {
                char list[256] = "";

                if (strcmp(plugins[c].kind, kind))
                        continue;
                for (i = 0; i < plugins[c].part_count; i++) {
                        strncat(list, " ", sizeof(list) - strlen(list) - 1);
                        strncat(list, plugins[c].parts[i], sizeof(list) - strlen(list) - 1);
                }
                pclog("C %s plugin %s (%s) runs:%s\n", kind, plugins[c].name, plugins[c].dir, list);
        }
}

void c_chipset_report(void) { report_parts("chipset"); }

/* ---- Expansion cards (kind "card") ---- */

/*The device of each card that runs on a plugin: its C code's, with the
  plugin's functions.*/
static device_t card_devices[MAX_CARDS];

device_t *c_card_add(device_t *d, void **priv) {
        const device_t *own;
        c_plugin_t *p;
        int c;

        for (c = 0; cards[c].name; c++)
                if (!strcmp(cards[c].device, d->name))
                        break;
        if (!cards[c].name)
                return NULL;
        p = part_plugin("card", cards[c].name);
        if (!p || p->state < 0)
                return NULL;
        if (!p->state)
                p->state = compile(p) ? -1 : 1;
        if (p->state < 0) {
                pclog("C card plugin %s could not be loaded (see above), card %s runs on its built-in C code\n", p->name,
                      cards[c].name);
                return NULL;
        }
        own = p->card_device(cards[c].name);
        start_handlers_begin();
        *priv = own && own->init ? own->init() : NULL;
        start_handlers_end(!*priv);
        if (!*priv) {
                p->state = -1;
                pclog("C card plugin %s: %s, dropped: card %s runs on its built-in C code\n", p->name,
                      own && own->init ? "the card's init failed" : "it has no device with an init for the card",
                      cards[c].name);
                return NULL;
        }
        card_devices[c] = *d;
        card_devices[c].init = own->init;
        card_devices[c].close = own->close;
        card_devices[c].speed_changed = own->speed_changed;
        card_devices[c].force_redraw = own->force_redraw;
        card_devices[c].add_status_info = own->add_status_info;
        pclog("Card %s runs on C plugin %s\n", cards[c].name, p->name);
        return &card_devices[c];
}

void c_card_report(void) { report_parts("card"); }
