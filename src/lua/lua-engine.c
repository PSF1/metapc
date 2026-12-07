/*
  Lua component plugins: finds the .lua files, gives each one a LuaJIT state
  and hands the component it describes to the part of the emulator that
  uses that kind of component. See lua-engine.h.
*/
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ctype.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <limits.h>
#endif

#include <SDL.h>

#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>

#include "ibm.h"
#include "paths.h"
#include "plugin.h"
#include "lua-engine.h"
#include "lua-chipset.h"

#include <pcem/logging.h>

extern char plugin_path[512];

typedef struct lua_component_kind_t {
        const char *kind;
        int (*attach)(lua_State *L, const char *name);
        int multiple; /*several plugins of this kind can be loaded*/
        int loaded;
} lua_component_kind_t;

static lua_component_kind_t kinds[] = {
        {"chipset", lua_chipset_attach, 1, 0},
};

static lua_component_kind_t *find_kind(const char *kind) {
        size_t c;

        for (c = 0; c < sizeof(kinds) / sizeof(kinds[0]); c++)
                if (!strcmp(kinds[c].kind, kind))
                        return &kinds[c];
        return NULL;
}

static void load_plugin(const char *path) {
        lua_component_kind_t *k;
        const char *kind;
        lua_State *L = lua_engine_open_plugin(path);

        if (!L)
                return;
        /*Lua CPU cores are no longer supported (MetaPC's CPU plugins are in C):
          one left in the folder by an older MetaPC is skipped without a word.*/
        lua_getfield(L, -1, "kind");
        kind = lua_tostring(L, -1);
        if (kind && !strcmp(kind, "cpu")) {
                lua_close(L);
                return;
        }
        lua_pop(L, 1);
        /*enabled = false: the plugin stays in its folder but is not used, and
          what it stands in for runs on the C code (change it to true to try
          the plugin). No enabled field means enabled.*/
        lua_getfield(L, -1, "enabled");
        if (!lua_isnil(L, -1) && !lua_isboolean(L, -1)) {
                pclog("Lua plugin %s: enabled must be true or false, not using it\n", path);
                lua_close(L);
                return;
        }
        if (lua_isboolean(L, -1) && !lua_toboolean(L, -1)) {
                pclog("Lua plugin %s: not enabled (enabled = false), not using it\n", path);
                lua_close(L);
                return;
        }
        lua_pop(L, 1);
        lua_getfield(L, -1, "kind");
        kind = lua_tostring(L, -1);
        k = kind ? find_kind(kind) : NULL;
        lua_pop(L, 1);
        if (!k) {
                pclog("Lua plugin %s: unknown kind '%s'\n", path, kind ? kind : "(none)");
                lua_close(L);
                return;
        }
        if (k->loaded && !k->multiple) {
                pclog("Lua plugin %s: a %s component is already loaded, ignoring this one\n", path, k->kind);
                lua_close(L);
                return;
        }
        if (k->attach(L, path)) {
                lua_close(L);
                return;
        }
        k->loaded = 1;
        pclog("Lua plugin loaded: %s (%s)\n", path, k->kind);
}

static int has_lua_extension(const char *name) {
        const char *dot = strrchr(name, '.');
        return dot && !strcmp(dot, ".lua");
}

static int name_compare(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/*The same folder can be reached by more than one of the paths searched (the
  install prefix and the executable's folder are often the same place), so
  each folder is scanned once.*/
/*realpath() needs a PATH_MAX buffer: glibc's _FORTIFY_SOURCE check aborts
  with a smaller one, even when the path would fit.*/
#if defined(_WIN32) || !defined(PATH_MAX)
#define CANON_MAX 1024
#else
#define CANON_MAX PATH_MAX
#endif
static char scanned[8][CANON_MAX];
static int scanned_count;

static int already_scanned(const char *dir) {
        char canon[CANON_MAX];
        int c;

#if defined(_WIN32)
        if (!_fullpath(canon, dir, sizeof(canon)))
                return 1;
        for (c = 0; canon[c]; c++)
                canon[c] = (canon[c] == '\\') ? '/' : tolower((unsigned char)canon[c]);
        if (c > 0 && canon[c - 1] == '/')
                canon[c - 1] = 0;
#else
        if (!realpath(dir, canon))
                return 1; /*the folder does not exist*/
#endif
        for (c = 0; c < scanned_count; c++)
                if (!strcmp(scanned[c], canon))
                        return 1;
        if (scanned_count < 8)
                strcpy(scanned[scanned_count++], canon);
        return 0;
}

/*File names of the plugins already found: a plugin with the same file name
  in a later folder is the one it replaces, so it is skipped.*/
static char *seen[256];
static int seen_count;

static int already_seen(const char *name) {
        int c;

        for (c = 0; c < seen_count; c++)
#if defined(_WIN32)
                if (!_stricmp(seen[c], name))
#else
                if (!strcmp(seen[c], name))
#endif
                        return 1;
        if (seen_count < 256)
                seen[seen_count++] = strdup(name);
        return 0;
}

/*Load every .lua file in dir, in name order so the result does not depend on
  the file system.*/
static void load_dir_files(const char *dir) {
        char *names[256];
        int count = 0, c;
        char full[1024];
        size_t len = strlen(dir);
        int sep = len > 0 && dir[len - 1] != '/' && dir[len - 1] != '\\';

#if defined(_WIN32)
        WIN32_FIND_DATAA fd;
        HANDLE h;

        snprintf(full, sizeof(full), "%s%s*.lua", dir, sep ? "\\" : "");
        h = FindFirstFileA(full, &fd);
        if (h == INVALID_HANDLE_VALUE)
                return;
        do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && has_lua_extension(fd.cFileName) && count < 256)
                        names[count++] = strdup(fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
#else
        DIR *d = opendir(dir);
        struct dirent *e;

        if (!d)
                return;
        while ((e = readdir(d)) != NULL)
                if (has_lua_extension(e->d_name) && count < 256)
                        names[count++] = strdup(e->d_name);
        closedir(d);
#endif
        qsort(names, count, sizeof(names[0]), name_compare);
        for (c = 0; c < count; c++) {
                snprintf(full, sizeof(full), "%s%s%s", dir, sep ? "/" : "", names[c]);
                if (already_seen(names[c]))
                        pclog("Lua plugin %s: replaced by the %s found earlier\n", full, names[c]);
                else
                        load_plugin(full);
                free(names[c]);
        }
}

static void load_dir(const char *dir) {
        if (!already_scanned(dir))
                load_dir_files(dir);
}

void lua_engine_load_plugins(void) {
        char dir[1024];
        char *base = SDL_GetBasePath();

        /*1: the user's plugins*/
        if (plugin_path[0]) {
                snprintf(dir, sizeof(dir), "%s%slua", plugin_path,
                         (plugin_path[strlen(plugin_path) - 1] == '/' || plugin_path[strlen(plugin_path) - 1] == '\\') ? ""
                                                                                                                      : "/");
                load_dir(dir);
        }
        /*2: the plugins installed with MetaPC*/
        if (base) {
                snprintf(dir, sizeof(dir), "%splugins/lua", base); /*Windows, macOS bundle*/
                load_dir(dir);
                snprintf(dir, sizeof(dir), "%s../share/pcem/plugins/lua", base); /*Linux*/
                load_dir(dir);
                SDL_free(base);
        }
#ifdef PLUGIN_DIR
        snprintf(dir, sizeof(dir), "%s/lua", PLUGIN_DIR); /*the install prefix the build was made for*/
        load_dir(dir);
#endif
        lua_chipset_report();
}
