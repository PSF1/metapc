#ifndef _LUA_CHIPSET_H_
#define _LUA_CHIPSET_H_

/*Motherboard chipsets written as Lua plugins (kind "chipset"). See
  lua-chipset.c and docs/lua-plugins.md.*/

/*Run chipsets on Lua plugins when one is loaded for them. Set from the
  global configuration (lua_chipset, on by default); 0 runs every chipset on
  its built-in C code.*/
extern int lua_chipset_enabled;

struct lua_State;

/*Take the plugin table at the top of L's stack as a chipset: checks the
  chipsets it implements, calls its init() and keeps what it returns.
  Returns 0 on success; on failure nothing of the plugin is kept.*/
int lua_chipset_attach(struct lua_State *L, const char *name);

/*Load a chipset plugin from a file (used by the tests). Returns 0 on
  success.*/
int lua_chipset_load_file(const char *path);

/*Log which chipsets run on Lua plugins, once all plugins are loaded.*/
void lua_chipset_report(void);

/*Called by the C code of chipset name (one of the names in lua-chipset.c)
  when the machine starts, in place of setting the chipset up. Returns
  non-zero when a Lua plugin has set the chipset up, and the C code must do
  nothing; 0 when the C code sets it up as usual (no plugin for it, plugins
  turned off, or the plugin failed).*/
int lua_chipset_start(const char *name);

#endif /* _LUA_CHIPSET_H_ */
