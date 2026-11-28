#ifndef _LUA_MACHINE_H_
#define _LUA_MACHINE_H_

/*Plugin API, machine part (pcem_machine_t, see lua-machine.c): memory, I/O
  ports, interrupts and the clock, common to every kind of component.*/

struct lua_State;

/*Push the part's table (see lua-bridge.h).*/
void lua_machine_push(struct lua_State *L);

#endif /* _LUA_MACHINE_H_ */
