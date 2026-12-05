#ifndef _LUA_BRIDGE_H_
#define _LUA_BRIDGE_H_

/*Helpers shared by the parts of the plugin API.

  Each part of the API a plugin can use (the machine, the I/O ports, ...) is
  handed to it as a table:

        {
                type   = "pcem_machine_t *",  -- C type to cast ptr to
                ptr    = <lightuserdata>,      -- the C structure
                cdef   = "...",                -- its declarations, for ffi.cdef
                layout = { ["type"] = sizeof, ["type.field"] = offsetof, ... },
        }

  pcem.bind(part) (see lua-state.c) declares the types, checks the layout
  against what the FFI makes of the declarations and returns the cast
  pointer. Parts only ever grow at the end, so a plugin written for an older
  version of a part keeps working.*/

#include <stddef.h>

struct lua_State;

/*Push the table above.*/
void lua_bridge_push_part(struct lua_State *L, const char *type, void *ptr, const char *cdef,
                          void (*push_layout)(struct lua_State *L));

/*Inside a push_layout function, with the layout table on top of the stack.*/
#define LUA_LAYOUT_SIZE(L, type)                                                                                                 \
        do {                                                                                                                     \
                lua_pushinteger(L, sizeof(type));                                                                                \
                lua_setfield(L, -2, #type);                                                                                      \
        } while (0)
#define LUA_LAYOUT_FIELD(L, type, field)                                                                                         \
        do {                                                                                                                     \
                lua_pushinteger(L, offsetof(type, field));                                                                       \
                lua_setfield(L, -2, #type "." #field);                                                                           \
        } while (0)

#endif /* _LUA_BRIDGE_H_ */
