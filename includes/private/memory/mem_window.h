#ifndef _MEM_WINDOW_H_
#define _MEM_WINDOW_H_

#include <stdint.h>

/*RAM windows (see mem_window.c): a chipset shows the RAM at other physical
  addresses, repeated or not there at all, the way a chipset's DRAM bank
  decoding does when a bank is configured bigger than the memory in it.
  Above 1 MB only.

  mem_window(index, base, size, ram_offset, ram_size) sets window index
  (0 to MEM_WINDOWS - 1) to the physical range [base, base + size): the RAM
  from ram_offset on, repeated every ram_size bytes, or nothing (reads all
  ones, writes lost) if ram_size is 0. A size of 0 takes the window out.
  base, size, ram_offset and ram_size are multiples of 16 KB. Returns 0, or
  -1 if the arguments are wrong or there are too many pieces (the window is
  then left out).

  The windows go before the RAM, so the RAM shows again where no window is.
  A machine reset (which empties the memory map) takes them out; the chipset
  sets them again when it starts.*/

#define MEM_WINDOWS 16

int mem_window(int index, uint32_t base, uint32_t size, uint32_t ram_offset, uint32_t ram_size);

/*Take every window out.*/
void mem_windows_clear(void);

#endif /* _MEM_WINDOW_H_ */
