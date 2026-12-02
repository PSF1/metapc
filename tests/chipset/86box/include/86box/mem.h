/*Stand-in for 86Box's mem.h. The memory states have MetaPC's values; 86Box's
  EXTANY states (the bus, or whatever answers) are MetaPC's EXTERNAL, as in
  plugins/lua/opti802g.lua.*/
#ifndef TEST_86BOX_MEM_H
#define TEST_86BOX_MEM_H
#include <stdint.h>
#define MEM_READ_INTERNAL 0x10
#define MEM_READ_EXTERNAL 0x20
#define MEM_READ_EXTANY MEM_READ_EXTERNAL
#define MEM_WRITE_INTERNAL 0x01
#define MEM_WRITE_EXTERNAL 0x02
#define MEM_WRITE_DISABLED 0x03
#define MEM_WRITE_EXTANY MEM_WRITE_EXTERNAL
extern int shadowbios, shadowbios_write;
void mem_set_mem_state_both(uint32_t base, uint32_t size, int state);
void mem_set_mem_state_cpu_both(uint32_t base, uint32_t size, int state);
void flushmmucache_nopc(void);
#endif
