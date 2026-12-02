/*Stand-in for 86Box's io.h: MetaPC's port tables (src/io.c) take the same
  handlers.*/
#ifndef TEST_86BOX_IO_H
#define TEST_86BOX_IO_H
#include <stdint.h>
void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv);
#endif
