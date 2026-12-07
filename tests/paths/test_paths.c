/* The data paths in pcem.cfg (src/plugin-api/paths.c): a path in the
   program's folder or below it is kept relative to the program, so that the
   folder can be moved; one outside it stays absolute; a folder from pcem.cfg
   that no longer exists (the folder was moved before paths were relative)
   falls back to the data folder's own.

   The program's folder is the folder of this test program: the test makes
   its data folder there (paths-data/). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <SDL.h>
#include "config.h"
#include "paths.h"
#include "fs-utils.h"

void paths_loadconfig();
void paths_saveconfig();
void paths_onconfigloaded();

void pclog(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vfprintf(stdout, format, ap);
        va_end(ap);
}

static int failures;

static void same(const char *what, const char *got, const char *want) {
        if (strcmp(got, want)) {
                fprintf(stdout, "FAIL %s: \"%s\", expected \"%s\"\n", what, got, want);
                failures++;
        } else
                fprintf(stdout, "ok   %s: \"%s\"\n", what, got);
}

int main(int argc, char **argv) {
        char program[512], data[512], s[4096], want[4096];
        char *base = SDL_GetBasePath();

        (void)argc;
        (void)argv;
        if (!base) {
                fprintf(stdout, "SDL_GetBasePath failed\n");
                return 1;
        }
        snprintf(program, sizeof(program), "%s", base);
        SDL_free(base);

        snprintf(data, sizeof(data), "%spaths-data/", program);
        pcem_create_directory(data);
        snprintf(s, sizeof(s), "%sroms/", data);
        pcem_create_directory(s);
        snprintf(s, sizeof(s), "%snvr/", data);
        pcem_create_directory(s);
        set_pcem_path_override(data);
        paths_init();

        /* to pcem.cfg and back */
        snprintf(s, sizeof(s), "%spaths-data/roms/", program);
        path_to_config(want, s, sizeof(want));
        same("in the program's folder", want, "paths-data/roms/");
        path_from_config(want, "paths-data/roms/", sizeof(want));
        same("relative, read back", want, s);
        path_to_config(want, program, sizeof(want));
        same("the program's folder itself", want, "./");
        path_from_config(want, "./", sizeof(want));
        same("./, read back", want, program);
#ifdef _WIN32
        path_to_config(want, "Q:\\elsewhere\\roms\\", sizeof(want));
        same("outside, stays absolute", want, "Q:\\elsewhere\\roms\\");
        path_from_config(want, "Q:\\elsewhere\\roms\\", sizeof(want));
        same("absolute, read back", want, "Q:\\elsewhere\\roms\\");
#else
        path_to_config(want, "/elsewhere/roms/", sizeof(want));
        same("outside, stays absolute", want, "/elsewhere/roms/");
        path_from_config(want, "/elsewhere/roms/", sizeof(want));
        same("absolute, read back", want, "/elsewhere/roms/");
#endif

        /* a pcem.cfg written before the folder was moved: absolute paths to
           a place that no longer exists */
#ifdef _WIN32
#define OLD "Q:\\old\\place\\.pcem/"
#else
#define OLD "/old/place/.pcem/"
#endif
        config_set_string(CFG_GLOBAL, "Paths", "roms_paths", OLD "roms/");
        config_set_string(CFG_GLOBAL, "Paths", "nvr_path", OLD "nvr/");
        paths_loadconfig();
        paths_onconfigloaded();
        get_roms_path(0, s, sizeof(s));
        snprintf(want, sizeof(want), "%sroms/", data);
        same("moved: ROM folder", s, want);
        snprintf(want, sizeof(want), "%snvr/", data);
        same("moved: nvr folder", nvr_path, want);

        /* saved relative, and read back the same */
        paths_saveconfig();
        same("saved roms_paths", config_get_string(CFG_GLOBAL, "Paths", "roms_paths", ""), "paths-data/roms/");
        same("saved nvr_path", config_get_string(CFG_GLOBAL, "Paths", "nvr_path", ""), "paths-data/nvr/");
        paths_loadconfig();
        paths_onconfigloaded();
        get_roms_path(0, s, sizeof(s));
        snprintf(want, sizeof(want), "%sroms/", data);
        same("read back: ROM folder", s, want);

        /* a list with a folder outside the program's folder */
        snprintf(s, sizeof(s), "%s%c%sroms/", OLD "roms/", get_path_separator(), data);
        set_default_roms_paths(s);
        paths_saveconfig();
        snprintf(want, sizeof(want), "%s%cpaths-data/roms/", OLD "roms/", get_path_separator());
        same("saved list", config_get_string(CFG_GLOBAL, "Paths", "roms_paths", ""), want);

        fprintf(stdout, failures ? "FAILED\n" : "ALL PASSED\n");
        return failures ? 1 : 0;
}
