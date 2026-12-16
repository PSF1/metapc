#ifndef _IO_H_
#define _IO_H_

#include <stdint.h>

void io_init();

void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv);

void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv), void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv);

/* Called on every access the CPU makes through inb() to outl(), when set: width 8, 16 or 32, out 1 for
   OUT. An OUT is seen before the devices, an IN after them, with the value read. The MCP server's
   watch_ports sets it (src/mcp/mcp-emu.c). */
extern void (*io_watch_hook)(uint16_t port, int width, int out, uint32_t val);

#endif /* _IO_H_ */
