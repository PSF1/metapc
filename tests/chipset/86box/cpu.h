/*Stand-in for 86Box's cpu.h: what opti895.c uses (see README.md).*/
#ifndef TEST_86BOX_CPU_H
#define TEST_86BOX_CPU_H
extern int cpu_cache_ext_enabled;
extern int cpu_busspeed;
extern int in_smm;
void cpu_update_waitstates(void);
void cpu_set_isa_speed(int speed);
void smi_raise(void);
#endif
