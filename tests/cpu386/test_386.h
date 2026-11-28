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

#endif /* _TEST_386_H_ */
