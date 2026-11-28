/*
  Plugin API, machine part: what any component needs to talk to the rest of
  the emulated PC. Memory and its lookup tables, the I/O ports, the
  interrupt controllers and NMI, and the clock. Nothing here belongs to a
  particular CPU, so a CPU core of any kind (and later other components)
  uses the same part.

  Everything is reached through pointers to the emulator's own state, so
  nothing is copied and the C code sees every change at once.
*/
#include <stdint.h>

#include <lua.h>
#include <lauxlib.h>

#include "ibm.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "lua-bridge.h"
#include "lua-machine.h"

extern int nmi, ins, insc;
extern uint64_t xt_cpu_multi;

typedef struct pcem_machine_t {
        /*Memory. The lookup tables map a 4 KB page (address >> 12) to a host
          pointer the page's address can be added to, or to -1 when the page
          must go through the read/write functions.*/
        uint8_t **ram;
        uint32_t *rammask;
        uintptr_t **readlookup2, **writelookup2;
        uint8_t (*readmembl)(uint32_t addr);
        void (*writemembl)(uint32_t addr, uint8_t val);
        uint16_t (*readmemwl)(uint32_t addr);
        void (*writememwl)(uint32_t addr, uint16_t val);
        uint32_t (*readmemll)(uint32_t addr);
        void (*writememll)(uint32_t addr, uint32_t val);

        /*I/O ports*/
        uint8_t (*inb)(uint16_t port);
        void (*outb)(uint16_t port, uint8_t val);
        uint16_t (*inw)(uint16_t port);
        void (*outw)(uint16_t port, uint16_t val);
        uint32_t (*inl)(uint16_t port);
        void (*outl)(uint16_t port, uint32_t val);

        /*Interrupts: the two 8259s, whether one of them has a request
          pending, the call that acknowledges it (returns the vector, or 0xff),
          and the NMI latch with its enable and mask.*/
        PIC *pic, *pic2;
        int *pic_intpending;
        uint8_t (*picinterrupt)(void);
        int *nmi, *nmi_enable, *nmi_mask;

        /*Clock. tsc counts CPU cycles; timer_process() runs the timers due
          once tsc passes timer_target. On XT-class machines the timers run on
          the PIT clock instead, and xt_cpu_multi is PIT ticks per CPU cycle in
          32.32 fixed point.*/
        uint64_t *tsc;
        uint32_t *timer_target;
        void (*timer_process)(void);
        uint64_t *xt_cpu_multi;

        /*Instruction counters shown in the status bar*/
        int *ins, *insc;

        /*RAM pages (by physical address >> 12), for a core that translates
          code: setting ext_code on a page sends writes to it through the
          page's write functions, which mark the 64-byte regions written in
          dirty_mask. mem_flush_write_page() drops the direct write mapping
          a page may already have.*/
        page_t **pages;
        void (*mem_flush_write_page)(uint32_t phys, uint32_t virt);
        /*RAM size in KB; pages has (mem_size + 384) * 1024 / 4096 entries*/
        int *mem_size;
} pcem_machine_t;

static const char machine_cdef[] =
        "typedef struct { uint8_t icw1, icw4, mask, ins, pend, mask2; int icw; uint8_t vector; int read;\n"
        "                 uint8_t level_sensitive; } PIC;\n"
        "typedef struct page_t { void *write_b, *write_l, *write_w; uint8_t *mem; uint16_t block, block_2;\n"
        "                        uint16_t ext_code; uint16_t head; uint64_t code_present_mask, dirty_mask;\n"
        "                        uint32_t evict_prev, evict_next; uint64_t *byte_dirty_mask;\n"
        "                        uint64_t *byte_code_present_mask; } page_t;\n"
        "typedef struct pcem_machine_t {\n"
        "        uint8_t **ram;\n"
        "        uint32_t *rammask;\n"
        "        uint8_t ***readlookup2, ***writelookup2;\n"
        "        uint8_t (*readmembl)(uint32_t addr);\n"
        "        void (*writemembl)(uint32_t addr, uint8_t val);\n"
        "        uint16_t (*readmemwl)(uint32_t addr);\n"
        "        void (*writememwl)(uint32_t addr, uint16_t val);\n"
        "        uint32_t (*readmemll)(uint32_t addr);\n"
        "        void (*writememll)(uint32_t addr, uint32_t val);\n"
        "        uint8_t (*inb)(uint16_t port);\n"
        "        void (*outb)(uint16_t port, uint8_t val);\n"
        "        uint16_t (*inw)(uint16_t port);\n"
        "        void (*outw)(uint16_t port, uint16_t val);\n"
        "        uint32_t (*inl)(uint16_t port);\n"
        "        void (*outl)(uint16_t port, uint32_t val);\n"
        "        PIC *pic, *pic2;\n"
        "        int *pic_intpending;\n"
        "        uint8_t (*picinterrupt)(void);\n"
        "        int *nmi, *nmi_enable, *nmi_mask;\n"
        "        uint64_t *tsc;\n"
        "        uint32_t *timer_target;\n"
        "        void (*timer_process)(void);\n"
        "        uint64_t *xt_cpu_multi;\n"
        "        int *ins, *insc;\n"
        "        page_t **pages;\n"
        "        void (*mem_flush_write_page)(uint32_t phys, uint32_t virt);\n"
        "        int *mem_size;\n"
        "} pcem_machine_t;\n";

static pcem_machine_t machine;

static void machine_init(void) {
        machine.ram = &ram;
        machine.rammask = &rammask;
        machine.readlookup2 = &readlookup2;
        machine.writelookup2 = &writelookup2;
        machine.readmembl = readmembl;
        machine.writemembl = writemembl;
        machine.readmemwl = readmemwl;
        machine.writememwl = writememwl;
        machine.readmemll = readmemll;
        machine.writememll = writememll;
        machine.inb = inb;
        machine.outb = outb;
        machine.inw = inw;
        machine.outw = outw;
        machine.inl = inl;
        machine.outl = outl;
        machine.pic = &pic;
        machine.pic2 = &pic2;
        machine.pic_intpending = &pic_intpending;
        machine.picinterrupt = picinterrupt;
        machine.nmi = &nmi;
        machine.nmi_enable = &nmi_enable;
        machine.nmi_mask = &nmi_mask;
        machine.tsc = &tsc;
        machine.timer_target = &timer_target;
        machine.timer_process = timer_process;
        machine.xt_cpu_multi = &xt_cpu_multi;
        machine.ins = &ins;
        machine.insc = &insc;
        machine.pages = &pages;
        machine.mem_flush_write_page = mem_flush_write_page;
        machine.mem_size = &mem_size;
}

static void push_layout(lua_State *L) {
        lua_newtable(L);
        LUA_LAYOUT_SIZE(L, PIC);
        LUA_LAYOUT_FIELD(L, PIC, mask);
        LUA_LAYOUT_FIELD(L, PIC, pend);
        LUA_LAYOUT_FIELD(L, PIC, vector);
        LUA_LAYOUT_FIELD(L, PIC, level_sensitive);
        LUA_LAYOUT_SIZE(L, pcem_machine_t);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, readlookup2);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, outl);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, pic);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, nmi_mask);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, tsc);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, xt_cpu_multi);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, insc);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, pages);
        LUA_LAYOUT_FIELD(L, pcem_machine_t, mem_flush_write_page);
        LUA_LAYOUT_SIZE(L, page_t);
        LUA_LAYOUT_FIELD(L, page_t, mem);
        LUA_LAYOUT_FIELD(L, page_t, ext_code);
        LUA_LAYOUT_FIELD(L, page_t, code_present_mask);
        LUA_LAYOUT_FIELD(L, page_t, dirty_mask);
        LUA_LAYOUT_FIELD(L, page_t, byte_code_present_mask);
}

void lua_machine_push(lua_State *L) {
        machine_init();
        lua_bridge_push_part(L, "pcem_machine_t *", &machine, machine_cdef, push_layout);
}
