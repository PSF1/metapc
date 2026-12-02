#ifndef _LUA_IO_H_
#define _LUA_IO_H_

/*Plugin API, I/O ports handled by Lua functions (see lua-io.c).

  A plugin gets them as api.io:

        local h = api.io.sethandler(base, size, {
                inb = function(port) return value end,      -- any of the six
                outb = function(port, value) end,
                inw = ..., outw = ..., inl = ..., outl = ...,
        })
        api.io.removehandler(h)

  The functions are called when the emulated software reads or writes the
  ports, like the handlers C code gives io_sethandler(). A read handler that
  returns no number reads 0xFF (0xFFFF, 0xFFFFFFFF).*/

struct lua_State;

/*Push the api.io table for the plugin whose state is L, named name in the
  log. Every plugin state that pushes it gets its own handlers.*/
void lua_io_push(struct lua_State *L, const char *name);

/*Take out every handler L's plugin has set, as if it had removed them.*/
void lua_io_release(struct lua_State *L);

/*Non-zero once a handler of L's plugin has raised an error. From then on
  its handlers do nothing (reads return all ones) and the error is in the
  log; lua_io_release() clears it.*/
int lua_io_failed(struct lua_State *L);

#endif /* _LUA_IO_H_ */
