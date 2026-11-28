#ifndef _LUA_CPU_H_
#define _LUA_CPU_H_

/*CPU cores written as Lua plugins (kind "cpu"). See lua-cpu.c and
  docs/lua-plugins.md.*/

/*Run CPUs on Lua cores when one is loaded for them. Set from the global
  configuration (lua_cpu, on by default); 0 runs everything on the built-in
  C cores.*/
extern int lua_cpu_enabled;

struct lua_State;

/*Take the plugin table at the top of L's stack as a CPU core: registers the
  models it adds, calls its init() and keeps the core it returns. Returns 0 on
  success; on failure nothing of the plugin is kept.*/
int lua_cpu_attach(struct lua_State *L, const char *name);

/*Load a CPU plugin from a file (used by the tests). Returns 0 on success.*/
int lua_cpu_load_file(const char *path);

/*Log which CPUs run on which Lua cores, once all plugins are loaded.*/
void lua_cpu_report(void);

/*Non-zero when the current CPU (cpu_s) runs on a Lua core.*/
int lua_cpu_ready(void);

/*Name of the Lua core that runs the current CPU, or NULL.*/
const char *lua_cpu_name(void);

/*Run the current CPU's Lua core for cycs cycles. Returns 0, or -1 if the
  core raised an error: it is then dropped, and the caller should let the
  built-in C core finish the slice with 0 cycles (cores that share the C
  core's state add the slice's cycles to it before they start).*/
int lua_cpu_exec(int cycs);

#endif /* _LUA_CPU_H_ */
