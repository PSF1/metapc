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

static void make_file(const char *path) {
        FILE *f = fopen(path, "wb");

        if (f) {
                fputs("x", f);
                fclose(f);
        } else {
                fprintf(stdout, "FAIL could not create %s\n", path);
                failures++;
        }
}

/* The files of a machine (disks, floppies, CD, BIOS, ROM folder, tape) in
   its configuration: relative to the data folder when they are in it, to
   the program's folder (<program>/) when they are in that, absolute
   otherwise; a file named by an absolute path that is no longer there is
   looked for where it would be now, after the data or program folder was
   moved. */
static void machine_paths(const char *program, const char *data) {
        char s[512], got[512], want[512];

        /* in the data folder: relative to it */
        snprintf(s, sizeof(s), "%smachines/m/disk.img", data);
        machine_path_to_config(got, s, sizeof(got));
        same("machine: in the data folder", got, "machines/m/disk.img");
        machine_path_from_config(got, "machines/m/disk.img", sizeof(got));
        same("machine: relative, read back", got, s);
        machine_path_from_config(got, "./machines/m/disk.img", sizeof(got));
        same("machine: ./relative, read back", got, s);

        /* in the program's folder, outside the data folder */
        snprintf(s, sizeof(s), "%sdisks/win95.img", program);
        machine_path_to_config(got, s, sizeof(got));
        same("machine: in the program's folder", got, "<program>/disks/win95.img");
        machine_path_from_config(got, "<program>/disks/win95.img", sizeof(got));
        same("machine: <program>/, read back", got, s);

        /* elsewhere, empty, a host disk: as they are */
#ifdef _WIN32
#define ELSEWHERE "Q:\\elsewhere\\disk.img"
        machine_path_to_config(got, "\\\\.\\PhysicalDrive1", sizeof(got));
        same("machine: host disk", got, "\\\\.\\PhysicalDrive1");
        machine_path_from_config(got, "\\\\.\\PhysicalDrive1", sizeof(got));
        same("machine: host disk, read back", got, "\\\\.\\PhysicalDrive1");
#else
#define ELSEWHERE "/elsewhere/disk.img"
#endif
        machine_path_to_config(got, ELSEWHERE, sizeof(got));
        same("machine: elsewhere, stays absolute", got, ELSEWHERE);
        machine_path_from_config(got, ELSEWHERE, sizeof(got));
        same("machine: elsewhere, missing, read back", got, ELSEWHERE);
        machine_path_to_config(got, "", sizeof(got));
        same("machine: empty", got, "");
        machine_path_from_config(got, "", sizeof(got));
        same("machine: empty, read back", got, "");

        /* absolute paths written before the folders were moved */
        snprintf(s, sizeof(s), "%smachines", data);
        pcem_create_directory(s);
        snprintf(s, sizeof(s), "%smachines/old", data);
        pcem_create_directory(s);
        snprintf(s, sizeof(s), "%smachines/old/disk.img", data);
        make_file(s);
        snprintf(s, sizeof(s), "%spaths-program-files", program);
        pcem_create_directory(s);
        snprintf(s, sizeof(s), "%spaths-program-files/x.img", program);
        make_file(s);
#ifdef _WIN32
        machine_path_from_config(got, "Q:\\old place\\.pcem\\machines\\old\\disk.img", sizeof(got));
        snprintf(want, sizeof(want), "%smachines\\old\\disk.img", data);
        same("machine: moved with the data folder", got, want);
        machine_path_from_config(got, "Q:\\old place\\metapc\\paths-program-files\\x.img", sizeof(got));
        snprintf(want, sizeof(want), "%spaths-program-files\\x.img", program);
        same("machine: moved with the program's folder", got, want);
        machine_path_from_config(got, "Q:\\old place\\.pcem\\machines\\old\\", sizeof(got));
        snprintf(want, sizeof(want), "%smachines\\old\\", data);
        same("machine: a folder moved with the data folder", got, want);
        /* only the file's name matches: not taken for it */
        machine_path_from_config(got, "Q:\\old place\\other\\x.img", sizeof(got));
        same("machine: only the name matches", got, "Q:\\old place\\other\\x.img");
#else
        machine_path_from_config(got, "/old place/.pcem/machines/old/disk.img", sizeof(got));
        snprintf(want, sizeof(want), "%smachines/old/disk.img", data);
        same("machine: moved with the data folder", got, want);
        machine_path_from_config(got, "/old place/metapc/paths-program-files/x.img", sizeof(got));
        snprintf(want, sizeof(want), "%spaths-program-files/x.img", program);
        same("machine: moved with the program's folder", got, want);
        machine_path_from_config(got, "/old place/.pcem/machines/old/", sizeof(got));
        snprintf(want, sizeof(want), "%smachines/old/", data);
        same("machine: a folder moved with the data folder", got, want);
        machine_path_from_config(got, "/old place/other/x.img", sizeof(got));
        same("machine: only the name matches", got, "/old place/other/x.img");
#endif
        /* an existing file is never looked for elsewhere */
        snprintf(s, sizeof(s), "%smachines/old/disk.img", data);
        machine_path_from_config(got, s, sizeof(got));
        same("machine: existing, as it is", got, s);
        /* the file's state, for the settings window */
        same("machine: exists", machine_path_exists(s) ? "yes" : "no", "yes");
        same("machine: missing", machine_path_exists(ELSEWHERE) ? "yes" : "no", "no");
        snprintf(s, sizeof(s), "%smachines/old/", data);
        same("machine: folder exists", machine_path_exists(s) ? "yes" : "no", "yes");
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

        machine_paths(program, data);

        fprintf(stdout, failures ? "FAILED\n" : "ALL PASSED\n");
        return failures ? 1 : 0;
}
