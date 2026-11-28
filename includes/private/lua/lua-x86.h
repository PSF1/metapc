#ifndef _LUA_X86_H_
#define _LUA_X86_H_

/*Plugin API, x86 part (pcem_x86_t, see lua-x86.c): the emulator's x86 CPU
  state and the internals of the built-in C cores, for plugins that work on
  the same state as a C core.*/

struct lua_State;

/*Push the part's table (see lua-bridge.h).*/
void lua_x86_push(struct lua_State *L);

/*For the tests: when set, an x86 core calls it after every block it runs,
  with the number of instructions the block ran (counted as the C
  interpreter counts them: one per instruction started, including one that
  faults, after any exception or interrupt it led to has been delivered).
  NULL in the emulator. partial is non-zero when the block ended with a
  REP string instruction that has run part of its iterations and left EIP
  on itself to run the rest later: that pass is not counted in ins, and is
  not an instruction boundary (where the C core breaks a REP depends on
  cycle details that two cores need not share). A core tells this from
  what it ran, not from the bytes in memory afterwards: a REP may write
  over its own code.*/
extern void (*lua_x86_test_hook)(int ins, int partial);

#endif /* _LUA_X86_H_ */
