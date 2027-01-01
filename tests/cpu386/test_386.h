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
void test_machine_init(const char *cpu_spec, const char *fpu);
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

/* Interrupts a test raises (test_stubs.c) */
extern int test_irq_vector, test_irq_taken;
extern int (*test_irq_refuse)(void);
/* Called by fatal() before it exits, when set (test_cdiff.c: a fatal() is a
   crash of the core, as a signal is) */
extern void (*test_fatal_hook)(void);

/* Protected mode, against Intel's manuals (test_pmode.c) */
int test_pmode(void (*exec)(int cycs));
/* What software sees of every CPU model (test_models.c) */
int test_models(void (*exec)(int cycs));

/* Every recompiled instruction, against the interpreter (test_ops.c); only: one case, or 0 for all */
int test_ops(void (*exec)(int cycs), int dynarec, int only);

/* The way from a recompiled block to the next, and the flags they work out
   (test_blocks.c) */
int test_blocks(void (*exec)(int cycs));
int test_flag_use(void (*exec)(int cycs));

/* The tests of singlestep/data/SUITE under data (test_singlestep.c); only: how
   the labels to run start, or NULL; all: print every failure */
int test_singlestep(void (*exec)(int cycs), int dynarec, const char *data, const char *suite, const char *only, int all);
/* The tests of data/x87.txt.gz (test_x87.c), and making that file on the host's CPU */
int test_x87(void (*exec)(int cycs), int dynarec, const char *file, int all);
int test_x87_capture(void (*exec)(int cycs), const char *file);
/* What the floppy of tests/chip brought from a real PC (test_chip.c), and its x87 tests as a file for test_x87() */
int test_chip(void (*exec)(int cycs), int dynarec, const char *image, int manufacturer, int all);
int test_chip_x87(const char *image, const char *file);
/* Port reads give FFh (test_stubs.c) */
extern int test_io_ff;

/* The port accesses since test_io_reset(), as a hash (test_stubs.c) */
uint64_t test_io_hash(void);
/* tsc at the last two port writes, and how many there were (test_stubs.c) */
extern uint64_t test_out_tsc[2];
extern int test_out_count;

/* A C plugin's core against the C dynarec (test_cdiff.c). */
int test_cdiff_run(uint32_t seed, int slices, int on_plugin, int interp, const char *out);
int test_cdiff_compare(const char *name_a, const char *name_b);


#endif /* _TEST_386_H_ */
