#ifndef _LUA_MEMWIN_H_
#define _LUA_MEMWIN_H_

#include <stdint.h>

/*Plugin API, RAM windows (see lua-memwin.c): a chipset plugin shows the RAM
  at other physical addresses, repeated or not there at all, the way a
  chipset's DRAM bank decoding does when a bank is configured bigger than the
  memory in it. Above 1 MB only; the emulated accesses are made in C.

  lua_mem_window(index, base, size, ram_offset, ram_size) sets window index
  (0 to LUA_MEM_WINDOWS - 1) to the physical range [base, base + size): the
  RAM from ram_offset on, repeated every ram_size bytes, or nothing (reads
  all ones, writes lost) if ram_size is 0. A size of 0 takes the window out.
  Returns 0, or -1 if the arguments are wrong or there are too many pieces
  (the window is then left out).

  The windows go before the RAM, so the RAM shows again where no window is.
  A machine reset (which empties the memory map) takes them out; the chipset
  sets them again when it starts.*/

#define LUA_MEM_WINDOWS 16

int lua_mem_window(int index, uint32_t base, uint32_t size, uint32_t ram_offset, uint32_t ram_size);

/*Take every window out.*/
void lua_mem_windows_clear(void);

#endif /* _LUA_MEMWIN_H_ */
