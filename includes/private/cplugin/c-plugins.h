#ifndef _C_PLUGINS_H_
#define _C_PLUGINS_H_

/*
  C component plugins: plain C source that MetaPC compiles with TinyCC (libtcc)
  when a machine first needs it. See c-plugins.c and docs/c-plugins.md.

  They live next to the Lua plugins and do not replace them: both kinds are
  loaded, and a CPU that a Lua core runs stays on the Lua core.
*/

/*1: the first version.*/
#define C_PLUGIN_API_VERSION 1

/*Find the C plugins and read their manifests (plugin.ini). Nothing is
  compiled yet: a plugin is compiled the first time the machine needs it.*/
void c_plugins_load(void);

/*Where the plugin SDK (MetaPC's headers) and TinyCC's own files (its
  include/ and lib/) are. Found next to the installed plugins unless set
  (the tests set them).*/
void c_plugins_set_sdk_dir(const char *dir);
void c_plugins_set_tcc_dir(const char *dir);

/*Load one plugin directory as it is, enabled or not (used by the tests).
  Returns 0, or -1 if its manifest is wrong.*/
int c_plugins_load_dir(const char *dir);

/* ---- CPU cores (kind "cpu") ---- */

/*Non-zero when the current CPU (cpu_s) runs on a C core. The first call for
  a core compiles it; a core that fails to compile is dropped, and its CPUs
  run on the built-in C cores.*/
int c_cpu_ready(void);

/*Run the current CPU's C core for cycs cycles (after c_cpu_ready()).*/
void c_cpu_exec(int cycs);

/*Stop running the C core until the next c_cpu_ready(): MetaPC's opcode
  tables are put back (used by the tests, which run the built-in core in
  between).*/
void c_cpu_release(void);

/*Name of the C core that runs the current CPU, or NULL.*/
const char *c_cpu_name(void);

/*Log which CPUs run on which C cores.*/
void c_cpu_report(void);

#endif /* _C_PLUGINS_H_ */
