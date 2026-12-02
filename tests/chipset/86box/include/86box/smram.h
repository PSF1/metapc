/*Stand-in for 86Box's smram.h: SMRAM does nothing in the test (see
  ../../README.md).*/
#ifndef TEST_86BOX_SMRAM_H
#define TEST_86BOX_SMRAM_H
#include <stdint.h>
typedef struct smram_t smram_t;
smram_t *smram_add(void);
void smram_del(smram_t *smram);
void smram_enable(smram_t *smram, uint32_t host_base, uint32_t ram_base, uint32_t size, int flags_normal, int flags_smm);
void smram_state_change(smram_t *smram, int smm, int flags);
#endif
