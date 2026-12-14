#include "paths.h"
#include "config.h"
#include <stdio.h>
#include <string.h>
#include <SDL.h>
#include <sys/stat.h>
#include "ibm.h"
#include "fs-utils.h"

char default_roms_paths[4096];
char default_nvr_path[512];
char default_configs_path[512];
char default_logs_path[512];
char default_screenshots_path[512];

/* the number of roms paths */
int num_roms_paths;
char roms_paths[4096];
/* this is where pcem.cfg is */
char pcem_path[512];
/* this is where nvr-files as stored */
char nvr_path[512];
/* this is where configs as stored */
char configs_path[512];
/* this is where log-files as stored */
char logs_path[512];
/* this is where screenshots as stored */
char screenshots_path[512];
/* this is where plugins are stored */
char plugins_default_path[512];

char nvr_default_path[512];

char get_path_separator() {
#ifdef _WIN32
        return ';';
#else
        return ':';
#endif
}

int get_roms_path(int pos, char *s, int size) {
        int j, i, z, len;
        char path_separator;

        path_separator = get_path_separator();
        len = strlen(roms_paths);
        j = 0;
        for (i = 0; i < len; i++) {
                if (roms_paths[i] == path_separator || i == len - 1) {
                        if ((pos--) == 0) {
                                z = (i - j) + ((i == len - 1) ? 1 : 0);
                                safe_strncpy(s, roms_paths + j, size);
                                s[(size - 1 < z) ? size - 1 : z] = 0;
                                return 1;
                        }
                        j = i + 1;
                }
        }
        return 0;
}

void set_roms_paths(char *path) {
        char s[512];
        int j, i, z, len;
        char path_separator[2];

        roms_paths[0] = 0;
        path_separator[0] = get_path_separator();
        path_separator[1] = 0;
        len = strlen(path);
        j = 0;
        num_roms_paths = 0;
        for (i = 0; i < len; i++) {
                if (path[i] == path_separator[0] || i == len - 1) {
                        z = (i - j) + ((i == len - 1) ? 1 : 0) + 1;
                        safe_strncpy(s, path + j, z);
                        s[(511 < z) ? 511 : z] = 0;
                        append_slash(s, 512);
                        if (dir_exists(s)) {
                                if (num_roms_paths > 0)
                                        strcat(roms_paths, path_separator);
                                strcat(roms_paths, s);
                                num_roms_paths++;
                        }
                        j = i + 1;
                }
        }
}

int dir_exists(char *path) { return pcem_dir_exists(path); }

void set_nvr_path(char *s) {
        safe_strncpy(nvr_path, s, 512);
        append_slash(nvr_path, 512);
}

void set_logs_path(char *s) {
        safe_strncpy(logs_path, s, 512);
        append_slash(logs_path, 512);
}

void set_configs_path(char *s) {
        safe_strncpy(configs_path, s, 512);
        append_slash(configs_path, 512);
}

void set_screenshots_path(char *s) {
        safe_strncpy(screenshots_path, s, 512);
        append_slash(screenshots_path, 512);
}

/* set the default roms paths, this makes them permanent */
void set_default_roms_paths(char *s) {
        safe_strncpy(default_roms_paths, s, 4096);
        set_roms_paths(s);
}

/* set the default nvr path, this makes it permanent */
void set_default_nvr_path(char *s) {
        safe_strncpy(default_nvr_path, s, 512);
        set_nvr_path(s);
}

void set_default_nvr_default_path(char *s) { safe_strncpy(nvr_default_path, s, 512); }

/* set the default logs path, this makes it permanent */
void set_default_logs_path(char *s) {
        safe_strncpy(default_logs_path, s, 512);
        set_logs_path(s);
}

/* set the default configs path, this makes it permanent */
void set_default_configs_path(char *s) {
        safe_strncpy(default_configs_path, s, 512);
        set_configs_path(s);
}

/* set the default screenshots path, this makes it permanent */
void set_default_screenshots_path(char *s) {
        safe_strncpy(default_screenshots_path, s, 512);
        set_screenshots_path(s);
}

/* The length of dir when path starts with it, else 0. '/' and '\' match each
   other; on Windows the case does not matter. */
static size_t path_starts_with(const char *path, const char *dir) {
        size_t i;

        for (i = 0; dir[i]; i++) {
                char a = path[i], b = dir[i];

                if (a == '\\')
                        a = '/';
                if (b == '\\')
                        b = '/';
#ifdef _WIN32
                if (a >= 'A' && a <= 'Z')
                        a += 'a' - 'A';
                if (b >= 'A' && b <= 'Z')
                        b += 'a' - 'A';
#endif
                if (a != b)
                        return 0;
        }
        return i;
}

static int path_is_absolute(const char *path) {
        if (path[0] == '/' || path[0] == '\\')
                return 1;
#ifdef _WIN32
        if (((path[0] >= 'A' && path[0] <= 'Z') || (path[0] >= 'a' && path[0] <= 'z')) && path[1] == ':')
                return 1;
#endif
        return 0;
}

/* The folder of the program (pcem.exe), with a slash at the end. */
static char program_path[512];

/* A path as pcem.cfg keeps it: one in the program's folder or below it is
   kept relative to the program, so that the whole folder can be moved (a
   portable .pcem beside pcem.exe); one outside it stays absolute. */
void path_to_config(char *out, const char *path, int size) {
        size_t n = program_path[0] ? path_starts_with(path, program_path) : 0;

        if (n)
                safe_strncpy(out, path[n] ? path + n : "./", size);
        else
                safe_strncpy(out, path, size);
}

/* A path from pcem.cfg: a relative one is in the program's folder. */
void path_from_config(char *out, const char *path, int size) {
        if (path[0] && !path_is_absolute(path))
                snprintf(out, size, "%s%s", program_path, (path[0] == '.' && (path[1] == '/' || path[1] == '\\')) ? path + 2 : path);
        else
                safe_strncpy(out, path, size);
}

/* What a machine's configuration puts before a path in the program's folder.
   '<' and '>' cannot be in a file name on Windows, and no absolute path
   starts with it. */
#define PROGRAM_PREFIX "<program>"

int machine_path_exists(const char *path) {
        struct stat st;

        return path[0] && stat(path, &st) == 0;
}

void machine_path_to_config(char *out, const char *path, int size) {
        size_t n;

        if (!path[0] || !path_is_absolute(path)) {
                safe_strncpy(out, path, size);
                return;
        }
        n = pcem_path[0] ? path_starts_with(path, pcem_path) : 0;
        if (n) {
                safe_strncpy(out, path[n] ? path + n : "./", size);
                return;
        }
        n = program_path[0] ? path_starts_with(path, program_path) : 0;
        if (n)
                snprintf(out, size, "%s/%s", PROGRAM_PREFIX, path + n);
        else
                safe_strncpy(out, path, size);
}

/* The folders and name at the end of a missing path under the data folder
   or the program's folder, the longest first; at least one folder and the
   name, so that another file of the same name is not taken for it. */
static int machine_path_moved(char *out, const char *path, int size) {
        size_t len = strlen(path), i;

        for (i = 0; i < len; i++) {
                const char *tail = path + i + 1;
                const char *bases[2];
                size_t j, parts = 0;
                int b;

                if (path[i] != '/' && path[i] != '\\')
                        continue;
                /* count the separators inside the tail (one at its end does not count) */
                for (j = 0; tail[j]; j++)
                        if ((tail[j] == '/' || tail[j] == '\\') && tail[j + 1])
                                parts++;
                if (parts < 1)
                        break;
                bases[0] = pcem_path;
                bases[1] = program_path;
                for (b = 0; b < 2; b++) {
                        char s[1024];

                        if (!bases[b][0])
                                continue;
                        snprintf(s, sizeof(s), "%s%s", bases[b], tail);
                        if (machine_path_exists(s) && (int)strlen(s) < size) {
                                safe_strncpy(out, s, size);
                                return 1;
                        }
                }
        }
        return 0;
}

void machine_path_from_config(char *out, const char *path, int size) {
        size_t n = strlen(PROGRAM_PREFIX);

        if (!path[0]) {
                out[0] = 0;
                return;
        }
        if (!strncmp(path, PROGRAM_PREFIX, n) && (path[n] == '/' || path[n] == '\\' || !path[n])) {
                snprintf(out, size, "%s%s", program_path, path[n] ? path + n + 1 : "");
                return;
        }
        if (!path_is_absolute(path)) {
                snprintf(out, size, "%s%s", pcem_path, (path[0] == '.' && (path[1] == '/' || path[1] == '\\')) ? path + 2 : path);
                return;
        }
        /* a host device (\\.\PhysicalDrive0) is never looked for elsewhere */
        if (machine_path_exists(path) || (path[0] == '\\' && path[1] == '\\') || !machine_path_moved(out, path, size)) {
                safe_strncpy(out, path, size);
                return;
        }
        pclog("%s is not there, using %s\n", path, out);
}

/* The same for a list of paths split by get_path_separator(). */
static void path_list_convert(char *out, const char *list, int size, void (*convert)(char *, const char *, int)) {
        char sep = get_path_separator();
        const char *p = list;
        int used = 0;

        out[0] = 0;
        while (*p) {
                const char *end = strchr(p, sep);
                size_t len = end ? (size_t)(end - p) : strlen(p);
                char one[512], conv[512];

                if (len > 0) {
                        if (len > sizeof(one) - 1)
                                len = sizeof(one) - 1;
                        memcpy(one, p, len);
                        one[len] = 0;
                        convert(conv, one, sizeof(conv));
                        if (used && used < size - 1)
                                used += snprintf(out + used, size - used, "%c%s", sep, conv);
                        else if (!used)
                                used = snprintf(out, size, "%s", conv);
                }
                if (!end)
                        break;
                p = end + 1;
        }
}

/* The paths of the data folder, set by paths_init(): what a path from
   pcem.cfg that does not exist (the folder was moved) falls back to. */
static char session_roms_path[512];
static char session_nvr_path[512];
static char session_configs_path[512];
static char session_logs_path[512];
static char session_screenshots_path[512];

void paths_loadconfig() {
        char *cfg_roms_paths = config_get_string(CFG_GLOBAL, "Paths", "roms_paths", 0);
        char *cfg_nvr_path = config_get_string(CFG_GLOBAL, "Paths", "nvr_path", 0);
        char *cfg_configs_path = config_get_string(CFG_GLOBAL, "Paths", "configs_path", 0);
        char *cfg_logs_path = config_get_string(CFG_GLOBAL, "Paths", "logs_path", 0);
        char *cfg_screenshots_path = config_get_string(CFG_GLOBAL, "Paths", "screenshots_path", 0);

        if (cfg_roms_paths)
                path_list_convert(default_roms_paths, cfg_roms_paths, 4096, path_from_config);
        if (cfg_nvr_path)
                path_from_config(default_nvr_path, cfg_nvr_path, 512);
        if (cfg_configs_path)
                path_from_config(default_configs_path, cfg_configs_path, 512);
        if (cfg_logs_path)
                path_from_config(default_logs_path, cfg_logs_path, 512);
        if (cfg_screenshots_path)
                path_from_config(default_screenshots_path, cfg_screenshots_path, 512);
}

void paths_saveconfig() {
        char s[4096];

        path_list_convert(s, default_roms_paths, 4096, path_to_config);
        config_set_string(CFG_GLOBAL, "Paths", "roms_paths", s);
        path_to_config(s, default_nvr_path, 512);
        config_set_string(CFG_GLOBAL, "Paths", "nvr_path", s);
        path_to_config(s, default_configs_path, 512);
        config_set_string(CFG_GLOBAL, "Paths", "configs_path", s);
        path_to_config(s, default_logs_path, 512);
        config_set_string(CFG_GLOBAL, "Paths", "logs_path", s);
        path_to_config(s, default_screenshots_path, 512);
        config_set_string(CFG_GLOBAL, "Paths", "screenshots_path", s);
}

/* A folder from pcem.cfg that does not exist, while the data folder's own
   does, is a folder that was moved with the data folder: use the data
   folder's own (it is then saved as a relative path). */
static void path_or_session(char *path, const char *session, const char *name) {
        if (path[0] && strcmp(path, session) && !dir_exists(path) && dir_exists((char *)session)) {
                pclog("%s %s does not exist, using %s\n", name, path, session);
                safe_strncpy(path, session, 512);
        }
}

void paths_onconfigloaded() {
        if (strlen(default_roms_paths) > 0) {
                set_roms_paths(default_roms_paths);
                if (num_roms_paths == 0 && dir_exists(session_roms_path)) {
                        pclog("no ROM folder of %s exists, using %s\n", default_roms_paths, session_roms_path);
                        set_default_roms_paths(session_roms_path);
                }
        }

        path_or_session(default_nvr_path, session_nvr_path, "nvr_path");
        path_or_session(default_configs_path, session_configs_path, "configs_path");
        path_or_session(default_logs_path, session_logs_path, "logs_path");
        path_or_session(default_screenshots_path, session_screenshots_path, "screenshots_path");

        if (strlen(default_nvr_path) > 0)
                set_nvr_path(default_nvr_path);

        if (strlen(default_configs_path) > 0)
                set_configs_path(default_configs_path);

        if (strlen(default_logs_path) > 0)
                set_logs_path(default_logs_path);

        if (strlen(default_screenshots_path) > 0)
                set_screenshots_path(default_screenshots_path);

        pclog("path = %s\n", pcem_path);
}

/* initialize default paths */
void paths_init() {
        char s[512];

        char *p;

        p = SDL_GetBasePath();
        if (p) {
                safe_strncpy(program_path, p, 512);
                SDL_free(p);
        }

        get_pcem_path(pcem_path, 512);
        /* pcem_path may be path to executable */
        p = get_filename(pcem_path);
        *p = 0;

        /* set up default paths for this session */
        append_filename(s, pcem_path, "roms/", 512);
        set_default_roms_paths(s);
        safe_strncpy(session_roms_path, s, 512);
        append_filename(s, pcem_path, "nvr/", 512);
        set_default_nvr_path(s);
        safe_strncpy(session_nvr_path, s, 512);
        append_filename(s, pcem_path, "configs/", 512);
        set_default_configs_path(s);
        safe_strncpy(session_configs_path, s, 512);
        append_filename(s, pcem_path, "screenshots/", 512);
        set_default_screenshots_path(s);
        safe_strncpy(session_screenshots_path, s, 512);
        append_filename(s, pcem_path, "logs/", 512);
        set_default_logs_path(s);
        safe_strncpy(session_logs_path, s, 512);
        append_filename(s, pcem_path, "nvr/default/", 512);
        set_default_nvr_default_path(s);

        add_config_callback(paths_loadconfig, paths_saveconfig, paths_onconfigloaded);
}

static char pcem_path_override[512];

void set_pcem_path_override(const char *s) { safe_strncpy(pcem_path_override, (char *)s, 512); }

void get_pcem_path(char *s, int size) {
        if (pcem_path_override[0]) {
                safe_strncpy(s, pcem_path_override, size);
                append_slash(s, size);
                return;
        }
#if defined(__APPLE__)
        /*TODO: Use CoreFoundation functions to get proper directory, in case
          the Application Support directory is different (I.E., with signing)*/
        pcem_get_home_directory(s);
        strcat(s, "Library/Application Support/PCem/");

        struct stat st = {0};

        // create ~/Library/Application Support/PCem/
        // if it doesn't exist
        if (stat(s, &st) == -1) {
                mkdir(s, 0700);
        }
#else
        char* sdlBasePath = SDL_GetBasePath();
        strcpy(s, sdlBasePath);
        strcat(s, ".pcem/");
        if(!pcem_dir_exists(s)) {
                pcem_get_home_directory(s);
                strcat(s, ".pcem/");
        }
#endif
}
