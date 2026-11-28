/*
  Random programs for the 386-and-later core tests.

  A program is a ring of chunks of random instructions, run in the 32-bit
  flat protected mode that programs.S sets up. Every chunk starts by saying
  where to resume if an exception happens, resets the stack pointer and
  points EBX, ESI, EDI and EBP into the data area, so most memory operands
  land there; the rest of the registers and the flags keep whatever the
  program left in them. Every exception vector goes to a handler that
  notes the vector and resumes at the next chunk, so faults (divide errors,
  #UD, #GP from writing through CS, ...) are tested too.

  Nothing in a program depends on time (no RDTSC, no interrupts), so two
  cores that behave the same leave the same state after the same number of
  instructions, whatever cycle counts they use.

  Layout in RAM:
    0x001000  IDT (256 interrupt gates)
    0x001800  IDTR
    0x002000  handler stubs, 16 bytes per vector
    0x003000  common handler
    0x003100  RESUME (where the handler goes), LASTVEC (the last vector)
    0x010000  the program: entry code, then the chunks
    0x09e000  stack top
    0x100000  data (random, filled by the test)
*/
#include <stdint.h>
#include <string.h>

#include "test_386.h"

#define IDT_ADDR 0x1000
#define IDTR_ADDR 0x1800
#define STUBS_ADDR 0x2000
#define COMMON_ADDR 0x3000
#define RESUME_ADDR 0x3100
#define LASTVEC_ADDR 0x3104
#define PROGRAM_ADDR TEST_PROGRAM_ENTRY
#define PROGRAM_END 0x90000
#define STACK_TOP 0x9e000
#define DATA_ADDR 0x100000
#define DATA_SIZE 0x60000

static uint32_t rng;

static uint32_t rnd(void) {
        /* xorshift32 */
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}
static uint32_t rnd_below(uint32_t n) { return rnd() % n; }
static int chance(int percent) { return (int)rnd_below(100) < percent; }

typedef struct buf_t {
        uint8_t *p;
        uint32_t addr; /* address of p[0] in the emulated machine */
        int len;
} buf_t;

static void b8(buf_t *b, uint32_t v) { b->p[b->len++] = v; }
static void b16(buf_t *b, uint32_t v) {
        b8(b, v);
        b8(b, v >> 8);
}
static void b32(buf_t *b, uint32_t v) {
        b16(b, v);
        b16(b, v >> 16);
}

/* ---- Operands ---- */

/* A register that may be written: anything but ESP (4), so the stack stays
   where the chunk put it. */
static int dst_reg(void) {
        int r;
        do
                r = rnd_below(8);
        while (r == 4);
        return r;
}

static uint32_t rnd_imm(int size) {
        switch (rnd_below(4)) {
        case 0:
                return rnd_below(4);
        case 1:
                return size == 1 ? 0x80 : (size == 2 ? 0x8000 : 0x80000000);
        case 2:
                return (uint32_t)-1 - rnd_below(3);
        default:
                return rnd();
        }
}

static void imm(buf_t *b, int size) {
        uint32_t v = rnd_imm(size);
        if (size == 1)
                b8(b, v);
        else if (size == 2)
                b16(b, v);
        else
                b32(b, v);
}

/* ModR/M (and SIB and displacement) for a memory operand based on one of the
   pointer registers, with reg in the middle field. */
static void modrm_mem(buf_t *b, int reg) {
        static const int bases[4] = {3, 5, 6, 7}; /* EBX EBP ESI EDI */
        int mod = rnd_below(3), base = bases[rnd_below(4)];

        if (chance(25)) {
                /* SIB: base + index * scale, the index any register but ESP,
                   or none */
                int index = rnd_below(8), scale = rnd_below(4);
                if (mod == 0 && base == 5)
                        mod = 1;
                b8(b, (mod << 6) | (reg << 3) | 4);
                b8(b, (scale << 6) | (index << 3) | base);
                /* the index registers hold anything: keep the address near
                   the base most of the time by using no index */
                if (index != 4 && !chance(20))
                        b->p[b->len - 1] = (scale << 6) | (4 << 3) | base;
        } else {
                if (mod == 0 && base == 5)
                        mod = 1;
                b8(b, (mod << 6) | (reg << 3) | base);
        }
        if (mod == 1)
                b8(b, rnd_below(256));
        else if (mod == 2)
                b32(b, (rnd_below(0x2000) - 0x1000));
}

/* r/m operand: a register (written to if dst) or memory. */
static void modrm_rm(buf_t *b, int reg, int dst, int byte) {
        if (chance(50)) {
                int rm = (dst && !byte) ? dst_reg() : (int)rnd_below(8);
                b8(b, 0xc0 | (reg << 3) | rm);
        } else
                modrm_mem(b, reg);
}

static void seg_prefix(buf_t *b) {
        static const uint8_t prefixes[6] = {0x26, 0x2e, 0x36, 0x3e, 0x64, 0x65};
        if (chance(8))
                b8(b, prefixes[rnd_below(6)]); /* a write through CS raises #GP */
}

/* Operand size for an instruction with 16/32-bit forms: returns 2 or 4 and
   emits the 0x66 prefix for 16 bits. */
static int opsize(buf_t *b) {
        if (chance(25)) {
                b8(b, 0x66);
                return 2;
        }
        return 4;
}

/* ---- Instructions ---- */

static void gen_insn(buf_t *b, int depth);
static int depth_guard_reached(void);
static int gen_depth; /* > 0 while generating the instruction a jump goes over */

static void gen_alu(buf_t *b) {
        int op = rnd_below(8), form = rnd_below(6), size;

        seg_prefix(b);
        switch (form) {
        case 0: /* r/m8, r8 */
                b8(b, op * 8);
                modrm_rm(b, rnd_below(8), 1, 1);
                break;
        case 1: /* r/m, r */
                opsize(b);
                b8(b, op * 8 + 1);
                modrm_rm(b, rnd_below(8), op != 7, 0);
                break;
        case 2: /* r8, r/m8 */
                b8(b, op * 8 + 2);
                modrm_rm(b, rnd_below(8), 0, 1);
                break;
        case 3: /* r, r/m */
                opsize(b);
                b8(b, op * 8 + 3);
                modrm_rm(b, op == 7 ? rnd_below(8) : dst_reg(), 0, 0);
                break;
        case 4: /* AL, imm8 */
                b8(b, op * 8 + 4);
                imm(b, 1);
                break;
        default: /* eAX, imm */
                size = opsize(b);
                b8(b, op * 8 + 5);
                imm(b, size);
                break;
        }
}

static void gen_group1(buf_t *b) {
        int op = rnd_below(8), size;

        seg_prefix(b);
        switch (rnd_below(3)) {
        case 0:
                b8(b, 0x80);
                modrm_rm(b, op, 1, 1);
                imm(b, 1);
                break;
        case 1:
                size = opsize(b);
                b8(b, 0x81);
                modrm_rm(b, op, op != 7, 0);
                imm(b, size);
                break;
        default:
                opsize(b);
                b8(b, 0x83);
                modrm_rm(b, op, op != 7, 0);
                imm(b, 1);
                break;
        }
}

static void gen_mov(buf_t *b) {
        int size;

        seg_prefix(b);
        switch (rnd_below(8)) {
        case 0:
                b8(b, 0x88);
                modrm_rm(b, rnd_below(8), 1, 1);
                break;
        case 1:
                opsize(b);
                b8(b, 0x89);
                modrm_rm(b, rnd_below(8), 1, 0);
                break;
        case 2:
                b8(b, 0x8a);
                modrm_rm(b, rnd_below(8), 0, 1);
                break;
        case 3:
                opsize(b);
                b8(b, 0x8b);
                modrm_rm(b, dst_reg(), 0, 0);
                break;
        case 4:
                b8(b, 0xb0 + rnd_below(8));
                imm(b, 1);
                break;
        case 5:
                size = opsize(b);
                b8(b, 0xb8 + dst_reg());
                imm(b, size);
                break;
        case 6:
                b8(b, 0xc6);
                modrm_rm(b, 0, 1, 1);
                imm(b, 1);
                break;
        default:
                size = opsize(b);
                b8(b, 0xc7);
                modrm_rm(b, 0, 1, 0);
                imm(b, size);
                break;
        }
}

static void gen_misc(buf_t *b) {
        int size;

        switch (rnd_below(22)) {
        case 0: /* INC/DEC r */
                opsize(b);
                b8(b, (chance(50) ? 0x40 : 0x48) + dst_reg());
                break;
        case 1: /* INC/DEC r/m8, r/m */
                seg_prefix(b);
                if (chance(50)) {
                        b8(b, 0xfe);
                        modrm_rm(b, rnd_below(2), 1, 1);
                } else {
                        opsize(b);
                        b8(b, 0xff);
                        modrm_rm(b, rnd_below(2), 1, 0);
                }
                break;
        case 2: /* LEA */
                opsize(b);
                b8(b, 0x8d);
                modrm_mem(b, dst_reg());
                break;
        case 3: /* TEST */
                seg_prefix(b);
                if (chance(50)) {
                        b8(b, 0x84);
                        modrm_rm(b, rnd_below(8), 0, 1);
                } else {
                        opsize(b);
                        b8(b, 0x85);
                        modrm_rm(b, rnd_below(8), 0, 0);
                }
                break;
        case 4: /* TEST eAX/AL, imm */
                if (chance(50)) {
                        b8(b, 0xa8);
                        imm(b, 1);
                } else {
                        size = opsize(b);
                        b8(b, 0xa9);
                        imm(b, size);
                }
                break;
        case 5: /* XCHG */
                seg_prefix(b);
                if (chance(30)) {
                        b8(b, 0x86);
                        modrm_rm(b, rnd_below(8), 1, 1);
                } else if (chance(50)) {
                        opsize(b);
                        b8(b, 0x87);
                        modrm_rm(b, dst_reg(), 1, 0);
                } else {
                        opsize(b);
                        b8(b, 0x90 + dst_reg());
                }
                break;
        case 6: /* MOVZX/MOVSX */
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                b8(b, (chance(50) ? 0xb6 : 0xbe) + rnd_below(2));
                modrm_rm(b, dst_reg(), 0, 0);
                break;
        case 7: /* shifts and rotates */
        {
                static const uint8_t ops[6] = {0xc0, 0xc1, 0xd0, 0xd1, 0xd2, 0xd3};
                int o = ops[rnd_below(6)], sub = rnd_below(8);
                if (sub == 6)
                        sub = 4;
                seg_prefix(b);
                if (o & 1)
                        opsize(b);
                b8(b, o);
                modrm_rm(b, sub, 1, !(o & 1));
                if (o < 0xd0)
                        b8(b, chance(70) ? rnd_below(32) : rnd_below(256));
                break;
        }
        case 8: /* F6/F7: TEST NOT NEG MUL IMUL DIV IDIV */
        {
                int sub = rnd_below(8);
                if (sub == 1)
                        sub = 0;
                seg_prefix(b);
                if (chance(40)) {
                        b8(b, 0xf6);
                        modrm_rm(b, sub, sub == 2 || sub == 3, 1);
                        if (sub == 0)
                                imm(b, 1);
                } else {
                        size = opsize(b);
                        b8(b, 0xf7);
                        modrm_rm(b, sub, sub == 2 || sub == 3, 0);
                        if (sub == 0)
                                imm(b, size);
                }
                break;
        }
        case 9: /* IMUL r, r/m (, imm) */
                seg_prefix(b);
                size = opsize(b);
                switch (rnd_below(3)) {
                case 0:
                        b8(b, 0x0f);
                        b8(b, 0xaf);
                        modrm_rm(b, dst_reg(), 0, 0);
                        break;
                case 1:
                        b8(b, 0x69);
                        modrm_rm(b, dst_reg(), 0, 0);
                        imm(b, size);
                        break;
                default:
                        b8(b, 0x6b);
                        modrm_rm(b, dst_reg(), 0, 0);
                        imm(b, 1);
                        break;
                }
                break;
        case 10: /* CBW/CWDE, CWD/CDQ */
                opsize(b);
                b8(b, 0x98 + rnd_below(2));
                break;
        case 11: /* SETcc */
                seg_prefix(b);
                b8(b, 0x0f);
                b8(b, 0x90 + rnd_below(16));
                modrm_rm(b, 0, 1, 1);
                break;
        case 12: /* BT BTS BTR BTC */
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                if (chance(50)) {
                        b8(b, 0xa3 + 8 * rnd_below(4));
                        modrm_rm(b, rnd_below(8), 1, 0);
                } else {
                        b8(b, 0xba);
                        modrm_rm(b, 4 + rnd_below(4), 1, 0);
                        b8(b, rnd_below(256));
                }
                break;
        case 13: /* BSF BSR */
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                b8(b, 0xbc + rnd_below(2));
                modrm_rm(b, dst_reg(), 0, 0);
                break;
        case 14: /* SHLD SHRD */
        {
                int o = (chance(50) ? 0xa4 : 0xac) + rnd_below(2);
                seg_prefix(b);
                opsize(b);
                b8(b, 0x0f);
                b8(b, o);
                modrm_rm(b, rnd_below(8), 1, 0);
                if (!(o & 1))
                        b8(b, rnd_below(32));
                break;
        }
        case 15: /* flag instructions */
        {
                static const uint8_t ops[7] = {0xf8, 0xf9, 0xf5, 0xfc, 0xfd, 0x9e, 0x9f};
                b8(b, ops[rnd_below(7)]);
                break;
        }
        case 16: /* PUSH, POP */
                switch (rnd_below(5)) {
                case 0:
                        opsize(b);
                        b8(b, 0x50 + rnd_below(8));
                        break;
                case 1:
                        opsize(b);
                        b8(b, 0x58 + dst_reg());
                        break;
                case 2:
                        b8(b, 0x6a);
                        b8(b, rnd_below(256));
                        break;
                case 3:
                        size = opsize(b);
                        b8(b, 0x68);
                        imm(b, size);
                        break;
                default:
                        seg_prefix(b);
                        opsize(b);
                        b8(b, 0xff);
                        modrm_mem(b, 6);
                        break;
                }
                break;
        case 17: /* PUSHF; POPF of a value with TF and IF clear */
                if (chance(50)) {
                        b8(b, 0x9c);
                        b8(b, 0x9d);
                } else {
                        b8(b, 0x68);
                        b32(b, rnd() & 0x0cd5);
                        b8(b, 0x9d);
                }
                break;
        case 18: /* string instructions, with ECX small first when repeated */
        {
                int o = 0xa4 + rnd_below(12), rep = chance(60);
                if (o == 0xa8 || o == 0xa9) /* TEST imm */
                        o = 0xaa;
                if (rep) {
                        /* a short count, and source and destination in the data,
                           so a REP never writes over the code it runs from */
                        b8(b, 0xb9);
                        b32(b, rnd_below(24));
                        b8(b, 0xbe);
                        b32(b, DATA_ADDR + 0x1000 + rnd_below(DATA_SIZE - 0x2000));
                        b8(b, 0xbf);
                        b32(b, DATA_ADDR + 0x1000 + rnd_below(DATA_SIZE - 0x2000));
                }
                if (chance(20))
                        seg_prefix(b);
                if (rep)
                        b8(b, chance(50) ? 0xf3 : 0xf2);
                if (o & 1)
                        opsize(b);
                b8(b, o);
                break;
        }
        case 19: /* IN, OUT */
        {
                static const uint8_t ops[8] = {0xe4, 0xe5, 0xe6, 0xe7, 0xec, 0xed, 0xee, 0xef};
                int o = ops[rnd_below(8)];
                if (o & 1)
                        opsize(b);
                b8(b, o);
                if (o < 0xe8)
                        b8(b, rnd_below(256));
                break;
        }
        case 20: /* things that fault or are rare: UD2, CPUID, NOP, LOCK */
                switch (rnd_below(4)) {
                case 0:
                        b8(b, 0x0f);
                        b8(b, 0x0b);
                        break;
                case 1:
                        b8(b, 0x0f);
                        b8(b, 0xa2);
                        break;
                case 2:
                        b8(b, 0x90);
                        break;
                default:
                        b8(b, 0xf0);
                        gen_alu(b);
                        break;
                }
                break;
        default: /* control flow over the next instruction */
        {
                uint8_t tmp[64];
                buf_t next = {tmp, 0, 0};
                int kind = rnd_below(5);

                if (depth_guard_reached())
                        break;
                if (kind == 4) {
                        /* the function must leave the stack alone, or RET goes
                           somewhere random: ALU and moves only */
                        gen_depth++;
                        if (chance(50))
                                gen_alu(&next);
                        else
                                gen_mov(&next);
                        gen_depth--;
                } else
                        gen_insn(&next, 1);
                if (kind == 0) { /* Jcc rel8 */
                        b8(b, 0x70 + rnd_below(16));
                        b8(b, next.len);
                } else if (kind == 1) { /* Jcc rel32 */
                        b8(b, 0x0f);
                        b8(b, 0x80 + rnd_below(16));
                        b32(b, next.len);
                } else if (kind == 2) { /* JMP rel8 */
                        b8(b, 0xeb);
                        b8(b, next.len);
                } else if (kind == 3) { /* LOOP/LOOPE/LOOPNE/JECXZ */
                        b8(b, 0xe0 + rnd_below(4));
                        b8(b, next.len);
                } else { /* CALL over a JMP to a function that is the next instruction, then RET */
                        b8(b, 0xe8);
                        b32(b, 2);
                        b8(b, 0xeb);
                        b8(b, next.len + 1);
                        memcpy(&b->p[b->len], tmp, next.len);
                        b->len += next.len;
                        b8(b, 0xc3);
                        break;
                }
                memcpy(&b->p[b->len], tmp, next.len);
                b->len += next.len;
                break;
        }
        }
}


static int depth_guard_reached(void) { return gen_depth > 0; }

static void gen_insn(buf_t *b, int depth) {
        gen_depth += depth;
        switch (rnd_below(10)) {
        case 0:
        case 1:
        case 2:
                gen_alu(b);
                break;
        case 3:
                gen_group1(b);
                break;
        case 4:
        case 5:
                gen_mov(b);
                break;
        default:
                gen_misc(b);
                break;
        }
        gen_depth -= depth;
}

/* ---- The program ---- */

static void gen_chunk_start(buf_t *b, uint32_t next_chunk) {
        static const int ptrs[4] = {3, 5, 6, 7};
        int c;

        b8(b, 0xc7); /* mov dword [RESUME], next_chunk */
        b8(b, 0x05);
        b32(b, RESUME_ADDR);
        b32(b, next_chunk);
        b8(b, 0xbc); /* mov esp, STACK_TOP */
        b32(b, STACK_TOP);
        for (c = 0; c < 4; c++) {
                b8(b, 0xb8 + ptrs[c]);
                b32(b, DATA_ADDR + 0x1000 + rnd_below(DATA_SIZE - 0x2000));
        }
}

/* Write the IDT, the handlers and a program generated from seed into ram.
   Returns the program's entry point. */
uint32_t test_gen_program(uint8_t *ram, uint32_t seed, int chunks) {
        uint32_t chunk_addr[1024];
        buf_t b;
        int c, v, insns;

        rng = seed * 2654435761u + 1;
        if (!rng)
                rng = 1;
        if (chunks > 1024)
                chunks = 1024;

        /* IDT: 32-bit interrupt gates to the stubs */
        for (v = 0; v < 256; v++) {
                uint32_t h = STUBS_ADDR + v * 16;
                uint8_t *g = &ram[IDT_ADDR + v * 8];
                g[0] = h;
                g[1] = h >> 8;
                g[2] = 0x08;
                g[3] = 0;
                g[4] = 0;
                g[5] = 0x8e;
                g[6] = h >> 16;
                g[7] = h >> 24;

                /* stub: mov dword [LASTVEC], v; jmp common */
                b.p = &ram[h];
                b.addr = h;
                b.len = 0;
                b8(&b, 0xc7);
                b8(&b, 0x05);
                b32(&b, LASTVEC_ADDR);
                b32(&b, v);
                b8(&b, 0xe9);
                b32(&b, COMMON_ADDR - (h + b.len + 4));
        }
        ram[IDTR_ADDR] = 0xff;
        ram[IDTR_ADDR + 1] = 0x07;
        ram[IDTR_ADDR + 2] = IDT_ADDR & 0xff;
        ram[IDTR_ADDR + 3] = IDT_ADDR >> 8;
        ram[IDTR_ADDR + 4] = 0;
        ram[IDTR_ADDR + 5] = 0;

        /* common handler: mov esp, STACK_TOP; jmp [RESUME] */
        b.p = &ram[COMMON_ADDR];
        b.addr = COMMON_ADDR;
        b.len = 0;
        b8(&b, 0xbc);
        b32(&b, STACK_TOP);
        b8(&b, 0xff);
        b8(&b, 0x25);
        b32(&b, RESUME_ADDR);

        /* entry: lidt, random registers and flags, then the first chunk */
        b.p = &ram[PROGRAM_ADDR];
        b.addr = PROGRAM_ADDR;
        b.len = 0;
        b8(&b, 0x0f); /* lidt [IDTR] */
        b8(&b, 0x01);
        b8(&b, 0x1d);
        b32(&b, IDTR_ADDR);
        for (c = 0; c < 8; c++) {
                if (c == 4)
                        continue;
                b8(&b, 0xb8 + c);
                b32(&b, rnd());
        }
        b8(&b, 0x68); /* push flags; popf */
        b32(&b, rnd() & 0x0cd5);
        b8(&b, 0x9d);

        /* The chunks, in two passes so each one knows where the next is. */
        for (c = 0; c < chunks; c++) {
                uint32_t start = b.addr + b.len;
                chunk_addr[c] = start;
                gen_chunk_start(&b, 0); /* placeholder, patched below */
                insns = 20 + rnd_below(21);
                while (insns-- > 0 && b.addr + b.len < PROGRAM_END - 0x200)
                        gen_insn(&b, 0);
                b8(&b, 0xe9); /* jmp next chunk, patched below */
                b32(&b, 0);
        }
        for (c = 0; c < chunks; c++) {
                uint32_t next = chunk_addr[(c + 1) % chunks];
                uint32_t jmp_end = (c + 1 < chunks) ? chunk_addr[c + 1] : b.addr + b.len;
                uint8_t *p = &ram[chunk_addr[c] + 6];
                uint8_t *j = &ram[jmp_end - 4];
                p[0] = next;
                p[1] = next >> 8;
                p[2] = next >> 16;
                p[3] = next >> 24;
                next -= jmp_end;
                j[0] = next;
                j[1] = next >> 8;
                j[2] = next >> 16;
                j[3] = next >> 24;
        }
        return PROGRAM_ADDR;
}
