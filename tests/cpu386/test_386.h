#ifndef _TEST_386_H_
#define _TEST_386_H_

#include <stdint.h>
#include <stddef.h>

/* logging.h maps printf to pclog for the emulator; the tests want the real one. */
#ifdef printf
#undef printf
#endif

extern int test_verbose;

void test_hash_bytes(const void *p, size_t n);
void test_hash_event(int kind, uint32_t a, uint32_t b);

/* The machine: a CPU model set up as in the emulator, 16 MB of RAM. */
void test_machine_init(const char *cpu_name);
/* Fresh RAM, a CPU reset, the boot code and the data; the boot code goes to
   entry in 32-bit flat protected mode. */
void test_boot(uint32_t entry);
void test_io_reset(void);

/* Random programs (test_gen.c): writes one into RAM, returns its entry
   (always TEST_PROGRAM_ENTRY). */
#define TEST_PROGRAM_ENTRY 0x10000
/* Real mode programs: their code segment, and which seeds make them */
#define TEST_RM_CS 0x1000
int test_gen_real_mode(uint32_t seed);
/* Boot straight into real mode at TEST_RM_CS:0100, with fresh RAM and data */
void test_boot_real(void);
/* V86 mode programs: which seeds make them, and the protected mode entry
   that test_boot() goes to, with the real mode data as for test_boot_real() */
#define TEST_V86_ENTRY 0x60000
int test_gen_v86(uint32_t seed);
/* 16-bit protected mode programs: booted as V86 mode ones */
int test_gen_pm16(uint32_t seed);
void test_boot_v86(void);
uint32_t test_gen_program(uint8_t *ram, uint32_t seed, int chunks);
/* Set: leave out what the C dynarec gets wrong (see test_gen.c), for
   test_cdiff.c */
extern int test_gen_cdiff;

/* Interrupts a test raises (test_stubs.c) */
extern int test_irq_vector, test_irq_taken;
extern int (*test_irq_refuse)(void);
/* Called by fatal() before it exits, when set (test_cdiff.c: a fatal() is a
   crash of the core, as a signal is) */
extern void (*test_fatal_hook)(void);

/* The port accesses since test_io_reset(), as a hash (test_stubs.c) */
uint64_t test_io_hash(void);

/* A C plugin's core against the C dynarec (test_cdiff.c). */
int test_cdiff_run(uint32_t seed, int slices, int on_plugin, const char *out);
int test_cdiff_compare(const char *name_a, const char *name_b);

/* Lua core against the C interpreter (test_diff.c). */
int test_diff(int first, int count, int budget);
int test_trace(int seed, int budget);

#endif /* _TEST_386_H_ */
