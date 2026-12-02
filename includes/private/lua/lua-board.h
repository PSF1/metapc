#ifndef _LUA_BOARD_H_
#define _LUA_BOARD_H_

/*Plugin API, board part (pcem_board_t, see lua-board.c): what a
  motherboard's chipset controls, such as where the BIOS and the shadow RAM
  are read and written, and the CPU caches.*/

struct lua_State;

/*Push the part's table (see lua-bridge.h).*/
void lua_board_push(struct lua_State *L);

/*Push the table of memory states for mem_set_mem_state (api.mem_state):
  READ_ANY, READ_INTERNAL, READ_EXTERNAL, WRITE_ANY, WRITE_INTERNAL,
  WRITE_EXTERNAL, WRITE_DISABLED. A state is one READ_ value plus one
  WRITE_ value.*/
void lua_board_push_mem_states(struct lua_State *L);

#endif /* _LUA_BOARD_H_ */
