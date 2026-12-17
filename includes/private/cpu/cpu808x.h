#ifndef _CPU808X_H_
#define _CPU808X_H_

#include <stdint.h>

/*Internal state of the 8088/8086 core: the prefetch queue, the bus timing
  bookkeeping and the interrupt latches. It lives in one structure, rather than
  in statics inside 808x.c, so that the C core and a C plugin core (plugins/cpu/808x)
  run on exactly the same state and either one can take over from the other.*/
typedef struct cpu808x_t {
        int nextcyc;
        int memcycs;
        int cycdiff;
        int fetchcycles;
        int fetchclocks;
        int prefetchw;
        uint16_t prefetchpc;
        uint8_t prefetchqueue[6];
        int noint;
        int takeint;
        int inhlt;
        int skipnextprint;
        int firstrepcycle;
        int current_diff;
        uint32_t oldds;
        uint64_t tsc_frac;
} cpu808x_t;

extern cpu808x_t x808x;

/*Put the internal state back to what it is when the emulator starts.*/
void cpu808x_reset_internal(void);

/*Run the 8087 instruction opcode whose ModR/M byte modrm has just been
  fetched (cpu_mod, cpu_rm, easeg and cpu_state.eaaddr already set). Used by
  the C plugins for 808x-class CPUs.*/
void cpu808x_fpu_op(uint8_t opcode, uint8_t modrm);

#endif /* _CPU808X_H_ */
