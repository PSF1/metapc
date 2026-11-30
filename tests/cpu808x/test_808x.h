#ifndef _TEST_808X_H_
#define _TEST_808X_H_

#include <stdint.h>
#include <stddef.h>

/* logging.h maps printf to pclog for the emulator; the tests want the real one. */
#ifdef printf
#undef printf
#endif

/* 1 MB of RAM plus slack, so a word read at the very top of the address
   space through the direct lookup path stays inside the buffer. */
#define RAM_ALLOC (0x100000 + 0x20000)
/* Pages below this address are reached through readlookup2/writelookup2,
   pages above it through readmembl()/writemembl() (and get traced). */
#define DIRECT_LIMIT 0xa0000

typedef struct test_env_t {
        uint32_t rng;      /* random source for the simulated timer */
        uint32_t io_count; /* number of port reads so far */
        int allow_nmi;
        int verbose;
        int io_ff; /* port reads return FFh (the 80186 tests), not random values */
} test_env_t;

extern test_env_t test_env;

void test_mem_init();
void test_hash_bytes(const void *p, size_t n);
void test_hash_event(int kind, uint32_t a, uint32_t b);

#endif /* _TEST_808X_H_ */
