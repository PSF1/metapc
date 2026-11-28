#ifndef _LUA_X86_H_
#define _LUA_X86_H_

/*Plugin API, x86 part (pcem_x86_t, see lua-x86.c): the emulator's x86 CPU
  state and the internals of the built-in C cores, for plugins that work on
  the same state as a C core.*/

struct lua_State;

/*Push the part's table (see lua-bridge.h).*/
void lua_x86_push(struct lua_State *L);

#endif /* _LUA_X86_H_ */
