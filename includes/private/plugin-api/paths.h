#ifndef _PATHS_H_
#define _PATHS_H_

#include <pcem/api.h>

PCEM_API extern int num_roms_paths;
PCEM_API extern char pcem_path[512];
PCEM_API extern char configs_path[512];
PCEM_API extern char nvr_path[512];
PCEM_API extern char logs_path[512];
PCEM_API extern char screenshots_path[512];
PCEM_API extern char nvr_default_path[512];

PCEM_API void get_pcem_path(char *s, int size);
/* Uses this folder as the data folder instead of the usual one (--data-dir). Call before paths_init(). */
PCEM_API void set_pcem_path_override(const char *s);
PCEM_API char get_path_separator();
PCEM_API void paths_init();
PCEM_API int dir_exists(char *path);

PCEM_API int get_roms_path(int p, char *s, int size);

/* A path as pcem.cfg keeps it (relative to the program when it is in its
   folder or below, so the folder can be moved) and back. */
PCEM_API void path_to_config(char *out, const char *path, int size);
PCEM_API void path_from_config(char *out, const char *path, int size);

/* A file or folder of a machine (a disk, a floppy, the CD image, the BIOS,
   its ROM folder, the tape) as its configuration keeps it: relative to the
   data folder when it is in it, "<program>/..." when it is in the program's
   folder, absolute otherwise; so that the folders can be moved. */
PCEM_API void machine_path_to_config(char *out, const char *path, int size);
/* And back. An absolute path to a file that is no longer there is looked for
   where it would be after the data or program folder was moved: the same
   folders and name (at least one folder) under the data folder or the
   program's folder. */
PCEM_API void machine_path_from_config(char *out, const char *path, int size);
/* True if a file or folder is there. */
PCEM_API int machine_path_exists(const char *path);

/* set the default paths to make them permanent */
PCEM_API void set_default_roms_paths(char *s);
PCEM_API void set_default_nvr_path(char *s);
PCEM_API void set_default_logs_path(char *s);
PCEM_API void set_default_configs_path(char *s);
PCEM_API void set_default_screenshots_path(char *s);
PCEM_API void set_default_nvr_default_path(char *s);

/* set the paths temporarily for this session */
PCEM_API void set_roms_paths(char *path);
PCEM_API void set_nvr_path(char *s);
PCEM_API void set_logs_path(char *s);
PCEM_API void set_configs_path(char *s);
PCEM_API void set_screenshots_path(char *s);

#define safe_strncpy(a, b, n)                                                                                                    \
        do {                                                                                                                     \
                strncpy((a), (b), (n)-1);                                                                                        \
                (a)[(n)-1] = 0;                                                                                                  \
        } while (0)

#endif /* _PATHS_H_ */
