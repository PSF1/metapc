/*
  Minimal stand-ins for the parts of MetaPC that the 808x CPU core talks to,
  so the core can run on its own inside the test program.

  Memory, I/O, the PIC and the timer are simulated deterministically and every
  access the core makes through them is fed to the trace hash (see
  test_808x.c), so two cores that behave the same produce the same hash.
*/
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x87.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "codegen.h"
#include "paths.h"
#include "model.h"

#include "test_808x.h"

/* ---- Globals the core expects to find elsewhere in the emulator ---- */

cpu_state_t cpu_state;
int AT = 0, is386 = 0, is486 = 0;
int cgate16, cgate32;
int cpu_16bitbus;
int cpu_block_end;
int cpu_cache_int_enabled;
uint16_t cpu_cur_status;
uint32_t cr2, cr3, cr4;
int fpu_type;
int fpucount;
int mem_size = 1024;
int mmu_perm;
int readlnum, writelnum;
int stack32;
uint32_t use32;
int timing_rr;
char logs_path[512] = ".";
int hasfpu;
uint32_t rammask = 0xfffff;
uint8_t *ram;
uint64_t tsc;
uint32_t timer_target;
int nmi_enable;
int nmi_mask;
int insc;
x86seg gdt, ldt, idt, tr;
PIC pic, pic2;
int pic_intpending;
/* The CPU the "machine" runs: the Lua core is picked by its type. */
static CPU test_cpu = {"8088/4.77", CPU_8088, NULL, 0, 4772728, 1};
CPU *cpu_s = &test_cpu;
MODEL *models[ROM_MAX];
uintptr_t *readlookup2;
uintptr_t *writelookup2;

/* ---- Test environment ---- */

test_env_t test_env;

static uint32_t env_rand() {
        /* xorshift32, separate from the program generator's generator */
        uint32_t x = test_env.rng;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        test_env.rng = x;
        return x;
}

void test_hash_event(int kind, uint32_t a, uint32_t b) {
        uint32_t words[3] = {(uint32_t)kind, a, b};
        test_hash_bytes(words, sizeof(words));
        if (test_env.verbose)
                printf("    %c %05X %04X\n", kind, a, b);
}

void test_mem_init() {
        int c;

        if (!ram)
                ram = malloc(RAM_ALLOC);
        if (!readlookup2) {
                readlookup2 = malloc((1 << 20) * sizeof(uintptr_t));
                writelookup2 = malloc((1 << 20) * sizeof(uintptr_t));
        }
        for (c = 0; c < (1 << 20); c++) {
                /* RAM below DIRECT_LIMIT is reached through the lookup tables,
                   everything above it through readmembl() and friends. */
                if ((uint32_t)c < (DIRECT_LIMIT >> 12)) {
                        readlookup2[c] = (uintptr_t)ram;
                        writelookup2[c] = (uintptr_t)ram;
                } else {
                        readlookup2[c] = (uintptr_t)-1;
                        writelookup2[c] = (uintptr_t)-1;
                }
        }
}

uint8_t readmembl(uint32_t addr) {
        uint8_t v = ram[addr & 0xfffff];
        test_hash_event('r', addr, v);
        return v;
}
void writemembl(uint32_t addr, uint8_t val) {
        test_hash_event('w', addr, val);
        ram[addr & 0xfffff] = val;
}
uint16_t readmemwl(uint32_t addr) {
        uint16_t v = ram[addr & 0xfffff] | (ram[(addr + 1) & 0xfffff] << 8);
        test_hash_event('R', addr, v);
        return v;
}
void writememwl(uint32_t addr, uint16_t val) {
        test_hash_event('W', addr, val);
        ram[addr & 0xfffff] = val & 0xff;
        ram[(addr + 1) & 0xfffff] = val >> 8;
}

uint8_t inb(uint16_t port) {
        uint8_t v = test_env.io_ff ? 0xff : (uint8_t)((port * 0x9e3779b1u + test_env.io_count++ * 0x85ebca6bu) >> 13);
        test_hash_event('i', port, v);
        return v;
}
void outb(uint16_t port, uint8_t val) { test_hash_event('o', port, val); }

/* The 808x core never makes 32-bit or word port accesses through these, but
   the plugin API offers them, so they must exist. */
uint32_t readmemll(uint32_t addr) { return readmemwl(addr) | ((uint32_t)readmemwl(addr + 2) << 16); }
void writememll(uint32_t addr, uint32_t val) {
        writememwl(addr, val & 0xffff);
        writememwl(addr + 2, val >> 16);
}
uint16_t inw(uint16_t port) { return inb(port) | (inb(port + 1) << 8); }
void outw(uint16_t port, uint16_t val) {
        outb(port, val & 0xff);
        outb(port + 1, val >> 8);
}
uint32_t inl(uint16_t port) { return inw(port) | ((uint32_t)inw(port + 2) << 16); }
void outl(uint16_t port, uint32_t val) {
        outw(port, val & 0xffff);
        outw(port + 2, val >> 16);
}

int loadseg(uint16_t seg, x86seg *s) {
        s->seg = seg;
        s->base = seg << 4;
        return 0;
}
void loadcs(uint16_t seg) {
        cpu_state.seg_cs.seg = seg;
        cpu_state.seg_cs.base = seg << 4;
}

uint8_t picinterrupt() {
        uint8_t p = pic.pend & ~pic.mask;
        int c;

        for (c = 0; c < 8; c++) {
                if (p & (1 << c)) {
                        pic.pend &= ~(1 << c);
                        test_hash_event('I', c, 0);
                        return 8 + c;
                }
        }
        test_hash_event('I', 0xff, 0);
        return 0xff;
}
void picint(uint16_t num) { pic.pend |= num; }

void timer_process() {
        uint32_t r = env_rand();

        test_hash_event('T', (uint32_t)tsc, timer_target);
        timer_target = (uint32_t)tsc + 16 + (r % 400);
        if ((r >> 12) % 3 == 0)
                pic.pend |= 1 << ((r >> 16) & 7);
        if (test_env.allow_nmi && ((r >> 20) % 64) == 0)
                nmi = 1;
}

void x86_int(int num) { test_hash_event('X', num, 0); }

/* ---- Things the core only touches from reset/debug paths ---- */

void codegen_reset() {}
void codegen_set_rounding_mode(int mode) {}
void cpu_set_edx() {}
void cpu_update_waitstates() {}
void flushmmucache() {}
void resetreadlookup() {}
void x86seg_reset() {}

void pclog(const char *format, ...) {
        if (test_env.verbose) {
                va_list ap;
                va_start(ap, format);
                vprintf(format, ap);
                va_end(ap);
        }
}

void fatal(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vfprintf(stderr, format, ap);
        va_end(ap);
        exit(2);
}

/* ---- The 386-and-later core's state, which the plugin API also offers ---- */

#include "x86_ops.h"
OpFn *x86_opcodes, *x86_opcodes_0f;
int cpu_end_block_after_ins;
int trap;
uint32_t abrt_error;
void x86_doabrt(int x86_abrt) {}
void pmodeint(int num, int soft) {}
uint32_t mmutranslatereal(uint32_t addr, int rw) { return addr; }
uint32_t mmutranslate_noabrt(uint32_t addr, int rw) { return addr; }
uint32_t get_phys_virt, get_phys_phys;
uint32_t pccache;
uint8_t *pccache2;
void x86_smi_enter(void) {}
uint8_t *getpccache(uint32_t a) { return ram; }
int mem_addr_is_ram(uint32_t addr) { return 1; }
void addreadlookup(uint32_t virt, uint32_t phys) {}
page_t *pages;
void mem_flush_write_page(uint32_t addr, uint32_t virt) {}
int cpu_use_dynarec;
/*The dynarec's timing model, which the x86 part of the API passes on to
  386-and-later cores; there is no dynarec here and the 8088 never uses it.*/
int codegen_block_cycles;
void (*codegen_timing_start)();
void (*codegen_timing_prefix)(uint8_t prefix, uint32_t fetchdat);
void (*codegen_timing_opcode)(uint8_t opcode, uint32_t fetchdat, int op_32, uint32_t op_pc);
void (*codegen_timing_block_start)();
void (*codegen_timing_block_end)();
int (*codegen_timing_jump_cycles)();
