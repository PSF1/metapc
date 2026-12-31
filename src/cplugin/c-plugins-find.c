/*
  Finding the C plugins: the user's plugins first (<plugin path>/c), then the
  ones installed with MetaPC (plugins/c next to the executable, or
  share/pcem/plugins/c on Linux). A plugin found earlier replaces one of the
  same name found later, so a user can change a copy of an installed plugin.

  A plugin is a directory with a plugin.ini. The installed ones are sorted
  by kind (plugins/c/cpu/808x, plugins/c/chipset/acc, as plugins/ in the
  source tree): a directory without a plugin.ini is looked into one level
  down, so a user's plugin can be at <plugin path>/c/NAME or in a kind's
  directory.

  The plugin SDK (plugins/c/include) and TinyCC's own files (plugins/c/tcc)
  are taken from the installed plugins directory.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include <SDL.h>

#include "ibm.h"
#include "c-plugins.h"

extern char plugin_path[512];
void c_plugins_found(const char *dir);

static int is_dir(const char *path) {
#if defined(_WIN32)
        DWORD a = GetFileAttributesA(path);
        return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
#else
        struct stat st;
        return !stat(path, &st) && S_ISDIR(st.st_mode);
#endif
}

static int is_file(const char *path) {
        FILE *f = fopen(path, "rb");
        if (f)
                fclose(f);
        return f != NULL;
}

/*realpath() needs a PATH_MAX buffer: glibc's _FORTIFY_SOURCE check aborts
  with a smaller one, even when the path would fit.*/
#if defined(_WIN32) || !defined(PATH_MAX)
#define CANON_MAX 1100
#else
#define CANON_MAX PATH_MAX
#endif

/*Whether dir was scanned already (the same directory can be found by two
  of the paths below).*/
static int already_scanned(const char *dir) {
        static char *scanned[16];
        static int scanned_count;
        char canon[CANON_MAX];
        int c;

#if defined(_WIN32)
        if (!GetFullPathNameA(dir, sizeof(canon), canon, NULL))
                snprintf(canon, sizeof(canon), "%s", dir);
        for (c = 0; canon[c]; c++)
                if (canon[c] == '/')
                        canon[c] = '\\';
        for (c = 0; c < scanned_count; c++)
                if (!_stricmp(scanned[c], canon))
                        return 1;
#else
        if (!realpath(dir, canon))
                snprintf(canon, sizeof(canon), "%s", dir);
        for (c = 0; c < scanned_count; c++)
                if (!strcmp(scanned[c], canon))
                        return 1;
#endif
        if (scanned_count < 16)
                scanned[scanned_count++] = strdup(canon);
        return 0;
}

/*Every subdirectory of dir with a plugin.ini, in name order; depth 0 also
  looks into the subdirectories without one (the kinds' directories).*/
static void scan_level(const char *dir, int depth) {
        char *names[256];
        int count = 0, c, d;
        char full[1100];

        if (!depth && already_scanned(dir))
                return;

#if defined(_WIN32)
        WIN32_FIND_DATAA fd;
        HANDLE h;

        snprintf(full, sizeof(full), "%s\\*", dir);
        h = FindFirstFileA(full, &fd);
        if (h == INVALID_HANDLE_VALUE)
                return;
        do {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.' && count < 256)
                        names[count++] = strdup(fd.cFileName);
        } while (FindNextFileA(h, &fd));
        FindClose(h);
#else
        DIR *dp = opendir(dir);
        struct dirent *e;

        if (!dp)
                return;
        while ((e = readdir(dp)) != NULL && count < 256)
                if (e->d_name[0] != '.')
                        names[count++] = strdup(e->d_name);
        closedir(dp);
#endif
        /*name order, so the result does not depend on the file system*/
        for (c = 0; c < count; c++)
                for (d = c + 1; d < count; d++)
                        if (strcmp(names[d], names[c]) < 0) {
                                char *t = names[c];
                                names[c] = names[d];
                                names[d] = t;
                        }
        for (c = 0; c < count; c++) {
                char ini[1200];

                snprintf(full, sizeof(full), "%s/%s", dir, names[c]);
                snprintf(ini, sizeof(ini), "%s/plugin.ini", full);
                if (is_file(ini))
                        c_plugins_found(full);
                else if (!depth && strcmp(names[c], "include") && strcmp(names[c], "tcc"))
                        scan_level(full, 1); /*a kind's directory; the SDK and TinyCC's are not*/
                free(names[c]);
        }
}

static void scan(const char *dir) { scan_level(dir, 0); }

/*An installed plugins directory: the SDK and TinyCC's files come from the
  first one that has them.*/
static void installed(const char *dir, int *have_sdk) {
        char path[1100];

        if (!is_dir(dir))
                return;
        if (!*have_sdk) {
                snprintf(path, sizeof(path), "%s/include", dir);
                if (is_dir(path)) {
                        c_plugins_set_sdk_dir(path);
                        snprintf(path, sizeof(path), "%s/tcc", dir);
                        c_plugins_set_tcc_dir(path);
                        *have_sdk = 1;
                }
        }
        scan(dir);
}

void c_plugins_load(void) {
        char dir[1100];
        char *base = SDL_GetBasePath();
        int have_sdk = 0;

        if (plugin_path[0]) {
                size_t len = strlen(plugin_path);
                snprintf(dir, sizeof(dir), "%s%sc", plugin_path,
                         (plugin_path[len - 1] == '/' || plugin_path[len - 1] == '\\') ? "" : "/");
                if (is_dir(dir))
                        scan(dir);
        }
        if (base) {
                snprintf(dir, sizeof(dir), "%splugins/c", base); /*Windows, macOS bundle*/
                installed(dir, &have_sdk);
                snprintf(dir, sizeof(dir), "%s../share/pcem/plugins/c", base); /*Linux*/
                installed(dir, &have_sdk);
                SDL_free(base);
        }
        c_cpu_report();
        c_chipset_report();
        c_card_report();
}
