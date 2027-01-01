#ifndef _TEST_HARDWARE_H_
#define _TEST_HARDWARE_H_

#include <stdint.h>

/* The host's CPU as a core (test_hardware.c): only on x86-64 Windows */
#if defined(_WIN32) && defined(__x86_64__) && defined(__has_include)
#if __has_include(<winhvplatform.h>)
#define TEST_WITH_HARDWARE
#endif
#endif

/* An x87 register, as FSTP m80 writes it */
typedef struct x87_reg_t {
        uint64_t man;
        uint16_t se;
} x87_reg_t;
/* The x87's state; st in the order of the stack, full a bit for each register that is not empty */
typedef struct hw_fpu_t {
        x87_reg_t st[8];
        uint16_t cw, sw;
        uint8_t full;
} hw_fpu_t;

int hw_init(void); /* not 0: no hypervisor */
void hw_exec(int cycs);

extern uint32_t hw_stop_at; /* a linear address that ends a run, or 0 */
extern uint32_t hw_halts;   /* 256 handlers of 16 bytes, each a JMP to itself that may be a HLT, or 0 */
extern uint32_t hw_copy;    /* how much memory the program uses, from 0 */
extern hw_fpu_t hw_fpu;     /* the x87 after a run, and with hw_fpu_set before it */
extern int hw_fpu_set;
extern int hw_mmx; /* the registers are MM0 to MM7, not ST(0) to ST(7) */
extern int hw_shutdown;    /* the run ended in a shutdown: a triple fault */
extern int hw_unsupported; /* a run ended in something the hypervisor does not do (a task switch) */

#endif
