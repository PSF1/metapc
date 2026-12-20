#ifndef _X87_H_
#define _X87_H_
#include <math.h>
#define C0 (1 << 8)
#define C1 (1 << 9)
#define C2 (1 << 10)
#define C3 (1 << 14)

#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern uint32_t x87_pc_off, x87_op_off;
#endif
#ifdef METAPC_C_PLUGIN /*else per CPU: cpu_ctx.h*/
extern uint16_t x87_pc_seg, x87_op_seg;
#endif

static inline void x87_set_mmx() {
        cpu_state.TOP = 0;
        *(uint64_t *)cpu_state.tag = 0x0101010101010101ull;
        cpu_state.ismmx = 1;
}

static inline void x87_emms() {
        *(uint64_t *)cpu_state.tag = 0;
        cpu_state.ismmx = 0;
}

uint16_t x87_gettag();
void x87_settag(uint16_t new_tag);
void x87_dumpregs();
void x87_reset();

#define TAG_EMPTY 0
#define TAG_VALID (1 << 0)
/*Hack for FPU copy. If set then MM[].q contains the 64-bit integer loaded by FILD*/
#define TAG_UINT64 (1 << 7)

#define X87_ROUNDING_NEAREST 0
#define X87_ROUNDING_DOWN 1
#define X87_ROUNDING_UP 2
#define X87_ROUNDING_CHOP 3

void codegen_set_rounding_mode(int mode);

/*FIST and FISTP of b to a signed integer of that many bits (16, 32 or 64),
  rounded as mode says (X87_ROUNDING_*, the control word's RC field). A NaN,
  or a number that does not fit, gives the integer indefinite, the lowest
  integer of that width, as an x87 stores with the invalid operation
  exception masked (an Intel 387 and later; on an x86-64 host CVTSD2SI does
  the same). The interpreter and every backend of the recompiler give this.*/
static inline int64_t x87_fist_round(double b, int mode, int bits) {
        double limit = bits == 16 ? 32768.0 : bits == 32 ? 2147483648.0 : 9223372036854775808.0;
        double r = floor(b);

        switch (mode & 3) {
        case X87_ROUNDING_NEAREST: /*ties to even*/
                if (b - r > 0.5 || (b - r == 0.5 && fmod(r, 2.0) != 0.0))
                        r += 1.0;
                break;
        case X87_ROUNDING_DOWN:
                break;
        case X87_ROUNDING_UP:
                r = ceil(b);
                break;
        case X87_ROUNDING_CHOP:
                if (b < 0.0)
                        r = ceil(b);
                break;
        }
        if (!(r >= -limit && r < limit))
                return (int64_t)-limit;
        return (int64_t)r;
}

#endif /* _X87_H_ */
