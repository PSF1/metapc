#ifndef _386_COMMON_H_
#define _386_COMMON_H_

#include "cpu_irq.h" /*smp_lock_ops, smp_load_order(), smp_store_order()*/
#include "mem.h"     /*mem_locked_ram()*/

#ifdef __TINYC__
#include <stdatomic.h> /*the __atomic builtins' memory orders, for LOCKED_RAM()*/
#ifndef __atomic_exchange_n
#define __atomic_exchange_n(ptr, val, order)                                                                                     \
        ({                                                                                                                       \
                __typeof__(*(ptr)) xchg_new_ = (val), xchg_old_;                                                                 \
                __atomic_exchange((ptr), &xchg_new_, &xchg_old_, (order));                                                       \
                xchg_old_;                                                                                                       \
        })
#endif
#endif

/*(MetaPC) An interrupt the CPU takes ends HLT: it returns to the instruction after it, and not to
  the HLT, which waits with PC on itself (opHLT()). Called before the interrupt pushes PC.*/
#define HLT_END()                                                                                                                \
        do {                                                                                                                     \
                if (cpu_halted && cs + cpu_state.pc == cpu_halted_pc)                                                            \
                        cpu_state.pc++;                                                                                          \
                cpu_halted = 0;                                                                                                  \
        } while (0)

/*(MetaPC) The host address of a locked instruction's memory operand (XCHG, CMPXCHG, CMPXCHG8B,
  XADD), for writing it with one host atomic while the CPUs run on their own threads
  (smp_lock_ops, cpu_irq.h): another CPU's plain store then never falls between the read and the
  write. Only for RAM the instruction may write (locked_ram() below), aligned to the operand's
  size; NULL otherwise, and then the instruction writes the plain way, under the bus lock still.*/
#define LOCKED_RAM(type)                                                                                                         \
        ((smp_lock_ops && cpu_mod != 3 && !((easeg + cpu_state.eaaddr) & (sizeof(type) - 1)))                                    \
                 ? (type *)locked_ram(easeg + cpu_state.eaaddr, sizeof(type))                                                    \
                 : (type *)NULL)

/*(MetaPC) The other locked instructions that write memory (LOCK ADD, ADC, SUB, SBB, AND, OR, XOR,
  INC, DEC, NOT, NEG, BTS, BTR, BTC) while the CPUs run on their own threads (smp_lock_ops). The
  bus lock keeps out the other CPUs' locked instructions, not their plain stores: a guest that
  takes a spinlock with LOCK DEC or LOCK BTS and frees it with a plain MOV (Linux, Windows NT)
  would lose the MOV that falls between the instruction's read and its write, and hang. So
  opLOCK arms cpu_lock_rmw, and the memory operand the instruction then takes (fetch_ea, or the
  bit instructions' own address) is copied to buf: 16 bytes around it, 8-byte aligned, inside
  one page of RAM (only the first 8 at the end of a page). The instruction reads and writes the copy
  (eal_r, eal_w). Then lock_rmw_commit() writes each 8 bytes it changed to RAM with a host
  compare-and-swap against what was read; when another CPU wrote them meanwhile, opLOCK runs
  the instruction again from its saved state. An operand across two 8-byte words (a split
  lock) is atomic for the first word only. Elsewhere (MMIO, an operand in the last three bytes
  of a page, which may go on in the next) the instruction runs the plain way, under the bus lock
  still. XCHG, CMPXCHG and XADD write RAM with their own
  atomics (LOCKED_RAM()) and leave the copy as it was.

  A plugin has one for each CPU, as it is compiled once for each; the built-in core one for all,
  as its CPUs take turns on one thread.*/
typedef struct lock_rmw_t {
        int state;      /*0: no locked instruction; 1: armed (opLOCK); 2: the operand is in buf*/
        uint64_t *host; /*the first of the two words in RAM*/
        uint64_t buf[2], old[2];
        int bus;           /*the instruction has the bus lock: LOCK_RAM_DONE() comes before it is freed*/
        page_t *code;      /*the operand is in a page with translated code: LOCK_RAM_DONE() marks the write*/
        uint32_t code_addr;
        int code_len;
} lock_rmw_t;
extern lock_rmw_t cpu_lock_rmw;

/*The RAM at a linear address, for a host atomic of len bytes inside its page; NULL when it is
  not RAM the instruction may read and write. A page the TLB does not have, or with translated
  code, is reached too (mem_locked_ram(), mem.c): the plain way would lose there another CPU's
  store as anywhere else, and an OS drops the TLB at each change of address space.*/
static inline void *locked_ram(uint32_t addr, int len) {
        uintptr_t entry = writelookup2[addr >> 12];
        page_t *code;
        void *host;

        if (entry != (uintptr_t)-1 && readlookup2[addr >> 12] == entry)
                return (void *)(entry + addr);
        host = mem_locked_ram(addr, &code);
        if (host && code) {
                if (!cpu_lock_rmw.bus)
                        return NULL; /*CMPXCHG or XADD without LOCK: need not be atomic*/
                cpu_lock_rmw.code = code;
                cpu_lock_rmw.code_addr = addr;
                cpu_lock_rmw.code_len = len;
        }
        return host;
}

/*After a locked instruction, still under the bus lock: what it wrote in a page with translated
  code, for the code caches (after the write, as mem_write_ram*_page() do)*/
#define LOCK_RAM_DONE()                                                                                                          \
        do {                                                                                                                     \
                if (cpu_lock_rmw.code)                                                                                           \
                        mem_locked_ram_written(cpu_lock_rmw.code, cpu_lock_rmw.code_addr, cpu_lock_rmw.code_len);                \
                cpu_lock_rmw.code = NULL;                                                                                        \
                cpu_lock_rmw.bus = 0;                                                                                            \
        } while (0)

static inline void lock_rmw_ea(void) {
        uint32_t addr = easeg + cpu_state.eaaddr;
        uint8_t *host;

        cpu_lock_rmw.state = 1;
        if (easeg == 0xFFFFFFFF || (addr & 0xFFF) > 0xFFC || !(host = locked_ram(addr, 4)))
                return; /*eal_r and eal_w stay as they are: RAM, MMIO or ROM, written the plain way*/
        cpu_lock_rmw.host = (uint64_t *)(host - (addr & 7));
        cpu_lock_rmw.old[0] = cpu_lock_rmw.buf[0] = __atomic_load_n(&cpu_lock_rmw.host[0], __ATOMIC_SEQ_CST);
        cpu_lock_rmw.old[1] = cpu_lock_rmw.buf[1] =
                ((addr & 0xFFF) < 0xFF8) ? __atomic_load_n(&cpu_lock_rmw.host[1], __ATOMIC_SEQ_CST) : 0;
        eal_r = eal_w = (uint32_t *)((uint8_t *)cpu_lock_rmw.buf + (addr & 7));
        cpu_lock_rmw.state = 2;
}

/*The instruction's memory operand from here on is the copy (only while opLOCK has armed it)*/
#define LOCK_RMW_EA()                                                                                                            \
        do {                                                                                                                     \
                if (cpu_lock_rmw.state)                                                                                          \
                        lock_rmw_ea();                                                                                           \
        } while (0)

/*Writes what the instruction changed in the copy to RAM; 0 when another CPU wrote it meanwhile
  and nothing was written: the instruction has to run again*/
static inline int lock_rmw_commit(void) {
        uint64_t was;

        if (cpu_lock_rmw.buf[0] != cpu_lock_rmw.old[0]) {
                was = cpu_lock_rmw.old[0];
                if (!__atomic_compare_exchange_n(&cpu_lock_rmw.host[0], &was, cpu_lock_rmw.buf[0], 0, __ATOMIC_SEQ_CST,
                                                 __ATOMIC_SEQ_CST))
                        return 0;
        }
        if (cpu_lock_rmw.buf[1] != cpu_lock_rmw.old[1]) {
                /*the bytes the instruction changed, keeping the others as they are now*/
                uint64_t mask = 0;
                int c;

                for (c = 0; c < 64; c += 8)
                        if (((cpu_lock_rmw.buf[1] ^ cpu_lock_rmw.old[1]) >> c) & 0xff)
                                mask |= (uint64_t)0xff << c;
                was = cpu_lock_rmw.old[1];
                if (cpu_lock_rmw.buf[0] == cpu_lock_rmw.old[0]) {
                        if (!__atomic_compare_exchange_n(&cpu_lock_rmw.host[1], &was, cpu_lock_rmw.buf[1], 0, __ATOMIC_SEQ_CST,
                                                         __ATOMIC_SEQ_CST))
                                return 0;
                } else
                        while (!__atomic_compare_exchange_n(&cpu_lock_rmw.host[1], &was, (was & ~mask) | (cpu_lock_rmw.buf[1] & mask),
                                                            0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                                ;
        }
        return 1;
}

#define readmemb(s, a)                                                                                                           \
        ((readlookup2[(uint32_t)((s) + (a)) >> 12] == -1)                                                                        \
                 ? readmembl((s) + (a))                                                                                          \
                 : ({ uint8_t v_ = *(uint8_t *)(readlookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))); smp_load_order(); v_; }))
#define readmemw(s, a)                                                                                                           \
        ((readlookup2[(uint32_t)((s) + (a)) >> 12] == -1 || (((s) + (a)) & 1))                                                   \
                 ? readmemwl((s) + (a))                                                                                          \
                 : ({ uint16_t v_ = *(uint16_t *)(readlookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))); smp_load_order(); v_; }))
#define readmeml(s, a)                                                                                                           \
        ((readlookup2[(uint32_t)((s) + (a)) >> 12] == -1 || (((s) + (a)) & 3))                                                   \
                 ? readmemll((s) + (a))                                                                                          \
                 : ({ uint32_t v_ = *(uint32_t *)(readlookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))); smp_load_order(); v_; }))
#define readmemq(s, a)                                                                                                           \
        ((readlookup2[(uint32_t)((s) + (a)) >> 12] == -1 || (((s) + (a)) & 7))                                                   \
                 ? readmemql((s) + (a))                                                                                          \
                 : ({ uint64_t v_ = *(uint64_t *)(readlookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))); smp_load_order(); v_; }))

#define writememb(s, a, v)                                                                                                       \
        if (writelookup2[(uint32_t)((s) + (a)) >> 12] == -1)                                                                     \
                writemembl((s) + (a), v);                                                                                        \
        else                                                                                                                     \
                *(uint8_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = (smp_store_order(), (v))
#define writememw(s, a, v)                                                                                                       \
        if (writelookup2[(uint32_t)((s) + (a)) >> 12] == -1 || (((s) + (a)) & 1))                                                \
                writememwl((s) + (a), v);                                                                                        \
        else                                                                                                                     \
                *(uint16_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = (smp_store_order(), (v))
#define writememl(s, a, v)                                                                                                       \
        if (writelookup2[(uint32_t)((s) + (a)) >> 12] == -1 || (((s) + (a)) & 3))                                                \
                writememll((s) + (a), v);                                                                                        \
        else                                                                                                                     \
                *(uint32_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = (smp_store_order(), (v))
#define writememq(s, a, v)                                                                                                       \
        if (writelookup2[(uint32_t)((s) + (a)) >> 12] == -1 || (((s) + (a)) & 7))                                                \
                writememql((s) + (a), v);                                                                                        \
        else                                                                                                                     \
                *(uint64_t *)(writelookup2[(uint32_t)((s) + (a)) >> 12] + (uint32_t)((s) + (a))) = (smp_store_order(), (v))

int checkio(int port);

#define check_io_perm(port)                                                                                                      \
        if (!IOPLp || (cpu_state.eflags & VM_FLAG)) {                                                                            \
                int tempi = checkio(port);                                                                                       \
                if (cpu_state.abrt)                                                                                              \
                        return 1;                                                                                                \
                if (tempi) {                                                                                                     \
                        if (cpu_state.eflags & VM_FLAG)                                                                          \
                                x86gpf_expected(NULL, 0);                                                                        \
                        else                                                                                                     \
                                x86gpf(NULL, 0);                                                                                 \
                        return 1;                                                                                                \
                }                                                                                                                \
        }

#define SEG_CHECK_READ(seg)                                                                                                      \
        do {                                                                                                                     \
                if ((seg)->base == 0xffffffff) {                                                                                 \
                        x86gpf("Segment can't read", 0);                                                                         \
                        return 1;                                                                                                \
                }                                                                                                                \
        } while (0)

#define SEG_CHECK_WRITE(seg)                                                                                                     \
        do {                                                                                                                     \
                if ((seg)->base == 0xffffffff) {                                                                                 \
                        x86gpf("Segment can't write", 0);                                                                        \
                        return 1;                                                                                                \
                }                                                                                                                \
        } while (0)

#define CHECK_READ(seg, low, high)                                                                                               \
        if ((low < (seg)->limit_low) || (high > (seg)->limit_high) ||                                                            \
            ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && (((seg)->access & 10) == 8))) {                                       \
                x86gpf("Limit check", 0);                                                                                        \
                return 1;                                                                                                        \
        }

#define CHECK_WRITE(seg, low, high)                                                                                              \
        if ((low < (seg)->limit_low) || (high > (seg)->limit_high) || !((seg)->access & 2) ||                                    \
            ((msw & 1) && !(cpu_state.eflags & VM_FLAG) && ((seg)->access & 8))) {                                               \
                x86gpf("Limit check", 0);                                                                                        \
                return 1;                                                                                                        \
        }

#define CHECK_WRITE_REP(seg, low, high)                                                                                          \
        if ((low < (seg)->limit_low) || (high > (seg)->limit_high)) {                                                            \
                x86gpf("Limit check", 0);                                                                                        \
                break;                                                                                                           \
        }

#define NOTRM                                                                                                                    \
        if (!(msw & 1) || (cpu_state.eflags & VM_FLAG)) {                                                                        \
                x86_int(6);                                                                                                      \
                return 1;                                                                                                        \
        }

static inline uint8_t fastreadb(uint32_t a) {
        uint8_t *t;

        if ((a >> 12) == pccache)
                return *((uint8_t *)&pccache2[a]);
        t = getpccache(a);
        if (cpu_state.abrt)
                return 0;
        pccache = a >> 12;
        pccache2 = t;
        return *((uint8_t *)&pccache2[a]);
}

static inline uint16_t fastreadw(uint32_t a) {
        uint8_t *t;
        uint16_t val;
        if ((a & 0xFFF) > 0xFFE) {
                val = fastreadb(a);
                val |= (fastreadb(a + 1) << 8);
                return val;
        }
        if ((a >> 12) == pccache)
                return *((uint16_t *)&pccache2[a]);
        t = getpccache(a);
        if (cpu_state.abrt)
                return 0;

        pccache = a >> 12;
        pccache2 = t;
        return *((uint16_t *)&pccache2[a]);
}

static inline uint32_t fastreadl(uint32_t a) {
        uint8_t *t;
        uint32_t val;
        if ((a & 0xFFF) < 0xFFD) {
                if ((a >> 12) != pccache) {
                        t = getpccache(a);
                        if (cpu_state.abrt)
                                return 0;
                        pccache2 = t;
                        pccache = a >> 12;
                        // return *((uint32_t *)&pccache2[a]);
                }
                return *((uint32_t *)&pccache2[a]);
        }
        val = fastreadw(a);
        val |= (fastreadw(a + 2) << 16);
        return val;
}

/*From the 386 on, LOCK is only for an instruction that reads and writes memory, and only
  for these; before any other it is an invalid opcode. addr is the linear address of what
  follows the LOCK prefix; it reads no further than the ModR/M byte. A page fault there is
  left in cpu_state.abrt. (MetaPC)*/
static inline int cpu_lock_allowed(uint32_t addr) {
        uint8_t opcode, modrm, reg;
        int is_0f = 0;

        do {
                opcode = fastreadb(addr++);
                if (cpu_state.abrt)
                        return 0;
        } while ((opcode & 0xe7) == 0x26 || (opcode >= 0x64 && opcode <= 0x67) || opcode == 0xf0 || opcode == 0xf2 ||
                 opcode == 0xf3);
        if (opcode == 0x0f) {
                is_0f = 1;
                opcode = fastreadb(addr++);
                if (cpu_state.abrt)
                        return 0;
                if (opcode != 0xab && opcode != 0xb3 && opcode != 0xbb && opcode != 0xba && /*BTS, BTR, BTC*/
                    (opcode & 0xfe) != 0xb0 && (opcode & 0xfe) != 0xc0 && opcode != 0xc7)   /*CMPXCHG, XADD, CMPXCHG8B*/
                        return 0;
        } else if (!(opcode < 0x38 && (opcode & 6) == 0) &&          /*ADD, OR, ADC, SBB, AND, SUB, XOR*/
                   !(opcode >= 0x80 && opcode <= 0x83) &&            /*the same with an immediate*/
                   (opcode & 0xfe) != 0x86 &&                        /*XCHG*/
                   (opcode & 0xfe) != 0xf6 && (opcode & 0xfe) != 0xfe) /*NOT, NEG; INC, DEC*/
                return 0;
        modrm = fastreadb(addr);
        if (cpu_state.abrt || (modrm & 0xc0) == 0xc0)
                return 0;
        reg = (modrm >> 3) & 7;
        if (is_0f)
                return opcode == 0xba ? reg >= 5 : opcode == 0xc7 ? reg == 1 : 1;
        if (opcode >= 0x80 && opcode <= 0x83)
                return reg != 7; /*CMP*/
        if ((opcode & 0xfe) == 0xf6)
                return reg == 2 || reg == 3;
        if ((opcode & 0xfe) == 0xfe)
                return reg < 2;
        return 1;
}

static inline void *get_ram_ptr(uint32_t a) {
        if ((a >> 12) == pccache)
                return &pccache2[a];
        else {
                uint8_t *t = getpccache(a);
                return &t[a];
        }
}

static inline uint8_t getbyte() {
        cpu_state.pc++;
        return fastreadb(cs + (cpu_state.pc - 1));
}

static inline uint16_t getword() {
        cpu_state.pc += 2;
        return fastreadw(cs + (cpu_state.pc - 2));
}

static inline uint32_t getlong() {
        cpu_state.pc += 4;
        return fastreadl(cs + (cpu_state.pc - 4));
}

static inline uint64_t getquad() {
        cpu_state.pc += 8;
        return fastreadl(cs + (cpu_state.pc - 8)) | ((uint64_t)fastreadl(cs + (cpu_state.pc - 4)) << 32);
}

static inline uint8_t geteab() {
        if (cpu_mod == 3)
                return (cpu_rm & 4) ? cpu_state.regs[cpu_rm & 3].b.h : cpu_state.regs[cpu_rm & 3].b.l;
        if (eal_r)
                return ({ uint8_t v_ = *(uint8_t *)eal_r; smp_load_order(); v_; });
        return readmemb(easeg, cpu_state.eaaddr);
}

static inline uint16_t geteaw() {
        if (cpu_mod == 3)
                return cpu_state.regs[cpu_rm].w;
        if (eal_r)
                return ({ uint16_t v_ = *(uint16_t *)eal_r; smp_load_order(); v_; });
        return readmemw(easeg, cpu_state.eaaddr);
}

static inline uint32_t geteal() {
        if (cpu_mod == 3)
                return cpu_state.regs[cpu_rm].l;
        if (eal_r)
                return ({ uint32_t v_ = *eal_r; smp_load_order(); v_; });
        return readmeml(easeg, cpu_state.eaaddr);
}

static inline uint64_t geteaq() { return readmemq(easeg, cpu_state.eaaddr); }

static inline uint8_t geteab_mem() {
        if (eal_r)
                return ({ uint8_t v_ = *(uint8_t *)eal_r; smp_load_order(); v_; });
        return readmemb(easeg, cpu_state.eaaddr);
}
static inline uint16_t geteaw_mem() {
        if (eal_r)
                return ({ uint16_t v_ = *(uint16_t *)eal_r; smp_load_order(); v_; });
        return readmemw(easeg, cpu_state.eaaddr);
}
static inline uint32_t geteal_mem() {
        if (eal_r)
                return ({ uint32_t v_ = *eal_r; smp_load_order(); v_; });
        return readmeml(easeg, cpu_state.eaaddr);
}

static inline void seteaq(uint64_t v) { writememql(easeg + cpu_state.eaaddr, v); }

#define seteab(v)                                                                                                                \
        if (cpu_mod != 3) {                                                                                                      \
                if (eal_w)                                                                                                       \
                        *(uint8_t *)eal_w = (smp_store_order(), (v));                                                                                   \
                else                                                                                                             \
                        writemembl(easeg + cpu_state.eaaddr, v);                                                                 \
        } else if (cpu_rm & 4)                                                                                                   \
                cpu_state.regs[cpu_rm & 3].b.h = v;                                                                              \
        else                                                                                                                     \
                cpu_state.regs[cpu_rm].b.l = v
#define seteaw(v)                                                                                                                \
        if (cpu_mod != 3) {                                                                                                      \
                if (eal_w)                                                                                                       \
                        *(uint16_t *)eal_w = (smp_store_order(), (v));                                                                                  \
                else                                                                                                             \
                        writememwl(easeg + cpu_state.eaaddr, v);                                                                 \
        } else                                                                                                                   \
                cpu_state.regs[cpu_rm].w = v
#define seteal(v)                                                                                                                \
        if (cpu_mod != 3) {                                                                                                      \
                if (eal_w)                                                                                                       \
                        *eal_w = (smp_store_order(), (v));                                                                                              \
                else                                                                                                             \
                        writememll(easeg + cpu_state.eaaddr, v);                                                                 \
        } else                                                                                                                   \
                cpu_state.regs[cpu_rm].l = v

#define seteab_mem(v)                                                                                                            \
        if (eal_w)                                                                                                               \
                *(uint8_t *)eal_w = (smp_store_order(), (v));                                                                                           \
        else                                                                                                                     \
                writemembl(easeg + cpu_state.eaaddr, v);
#define seteaw_mem(v)                                                                                                            \
        if (eal_w)                                                                                                               \
                *(uint16_t *)eal_w = (smp_store_order(), (v));                                                                                          \
        else                                                                                                                     \
                writememwl(easeg + cpu_state.eaaddr, v);
#define seteal_mem(v)                                                                                                            \
        if (eal_w)                                                                                                               \
                *eal_w = (smp_store_order(), (v));                                                                                                      \
        else                                                                                                                     \
                writememll(easeg + cpu_state.eaaddr, v);

#define getbytef()                                                                                                               \
        ((uint8_t)(fetchdat));                                                                                                   \
        cpu_state.pc++
#define getwordf()                                                                                                               \
        ((uint16_t)(fetchdat));                                                                                                  \
        cpu_state.pc += 2
#define getbyte2f()                                                                                                              \
        ((uint8_t)(fetchdat >> 8));                                                                                              \
        cpu_state.pc++
#define getword2f()                                                                                                              \
        ((uint16_t)(fetchdat >> 8));                                                                                             \
        cpu_state.pc += 2

#endif /* _386_COMMON_H_ */
