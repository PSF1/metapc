#ifndef _LUA_CPU808X_H_
#define _LUA_CPU808X_H_

#include <stddef.h>

/*Run the 8088/8086 on a Lua core (a "cpu808x" plugin) when one is loaded.
  Set from the global configuration (cpu808x_lua, on by default).*/
extern int cpu808x_use_lua;

struct lua_State;

/*Hand the plugin table at the top of L's stack to the 808x core: calls its
  init() and keeps the exec function it returns. Returns 0 on success.*/
int cpu808x_lua_attach(struct lua_State *L, const char *name);

/*Load a cpu808x plugin from a file (used by the tests). Returns 0 on success.*/
int cpu808x_lua_load_file(const char *path);

/*Non-zero when a Lua core is loaded and selected.*/
int cpu808x_lua_ready(void);

/*Name of the loaded Lua core, or NULL.*/
const char *cpu808x_lua_name(void);

/*Run the Lua core for cycs cycles, like execx86(). If the plugin raises an
  error the core is dropped and the C core finishes the slice.*/
void cpu808x_lua_exec(int cycs);

#endif /* _LUA_CPU808X_H_ */
