#include "ibm.h"
#include "amstrad.h"
#include "ide.h"
#include "io.h"
#include "video.h"
#include "cpu.h"
#include "post_card.h"
#include "timer.h"
#include "smp.h"

uint8_t (*port_inb[0x10000][2])(uint16_t addr, void *priv);
uint16_t (*port_inw[0x10000][2])(uint16_t addr, void *priv);
uint32_t (*port_inl[0x10000][2])(uint16_t addr, void *priv);

void (*port_outb[0x10000][2])(uint16_t addr, uint8_t val, void *priv);
void (*port_outw[0x10000][2])(uint16_t addr, uint16_t val, void *priv);
void (*port_outl[0x10000][2])(uint16_t addr, uint32_t val, void *priv);

void *port_priv[0x10000][2];

void io_init() {
        int c;
        pclog("io_init\n");
        for (c = 0; c < 0x10000; c++) {
                port_inb[c][0] = NULL;
                port_inw[c][0] = NULL;
                port_inl[c][0] = NULL;
                port_outb[c][0] = NULL;
                port_outw[c][0] = NULL;
                port_outl[c][0] = NULL;
                port_inb[c][1] = NULL;
                port_inw[c][1] = NULL;
                port_inl[c][1] = NULL;
                port_outb[c][1] = NULL;
                port_outw[c][1] = NULL;
                port_outl[c][1] = NULL;
                port_priv[c][0] = NULL;
                port_priv[c][1] = NULL;
        }
}

void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv) {
        int c;
        for (c = 0; c < size; c++) {
                if (!port_inb[base + c][0] && !port_inw[base + c][0] && !port_inl[base + c][0] && !port_outb[base + c][0] &&
                    !port_outw[base + c][0] && !port_outl[base + c][0]) {
                        port_inb[base + c][0] = inb;
                        port_inw[base + c][0] = inw;
                        port_inl[base + c][0] = inl;
                        port_outb[base + c][0] = outb;
                        port_outw[base + c][0] = outw;
                        port_outl[base + c][0] = outl;
                        port_priv[base + c][0] = priv;
                } else if (!port_inb[base + c][1] && !port_inw[base + c][1] && !port_inl[base + c][1] &&
                           !port_outb[base + c][1] && !port_outw[base + c][1] && !port_outl[base + c][1]) {
                        port_inb[base + c][1] = inb;
                        port_inw[base + c][1] = inw;
                        port_inl[base + c][1] = inl;
                        port_outb[base + c][1] = outb;
                        port_outw[base + c][1] = outw;
                        port_outl[base + c][1] = outl;
                        port_priv[base + c][1] = priv;
                }
        }
}

void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv), void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv) {
        int c;
        for (c = 0; c < size; c++) {
                if (port_priv[base + c][0] == priv && port_inb[base + c][0] == inb && port_inw[base + c][0] == inw &&
                    port_inl[base + c][0] == inl && port_outb[base + c][0] == outb && port_outw[base + c][0] == outw &&
                    port_outl[base + c][0] == outl) {
                        port_inb[base + c][0] = NULL;
                        port_inw[base + c][0] = NULL;
                        port_inl[base + c][0] = NULL;
                        port_outb[base + c][0] = NULL;
                        port_outw[base + c][0] = NULL;
                        port_outl[base + c][0] = NULL;
                        port_priv[base + c][0] = NULL;
                }
                if (port_priv[base + c][1] == priv && port_inb[base + c][1] == inb && port_inw[base + c][1] == inw &&
                    port_inl[base + c][1] == inl && port_outb[base + c][1] == outb && port_outw[base + c][1] == outw &&
                    port_outl[base + c][1] == outl) {
                        port_inb[base + c][1] = NULL;
                        port_inw[base + c][1] = NULL;
                        port_inl[base + c][1] = NULL;
                        port_outb[base + c][1] = NULL;
                        port_outw[base + c][1] = NULL;
                        port_outl[base + c][1] = NULL;
                        port_priv[base + c][1] = NULL;
                }
        }
}

uint8_t cgamode, cgastat = 0, cgacol;
int hsync;
uint8_t lpt2dat;
int sw9;
int t237 = 0;
/* The accesses as the CPU makes them. A 16 or 32-bit access to a port that has no handler that wide is
   made of narrower ones (io_inw() of two io_inb()): only the outer one is the CPU's. io_watch_hook (the
   MCP server's watch_ports) sees the CPU's accesses, once each; while it is NULL it costs one test. */
void (*io_watch_hook)(uint16_t port, int width, int out, uint32_t val) = NULL;

static uint8_t io_inb(uint16_t port) {
        uint8_t temp = 0xff;

        timer_sync_tsc();
        if (port_inb[port][0])
                temp &= port_inb[port][0](port, port_priv[port][0]);
        if (port_inb[port][1])
                temp &= port_inb[port][1](port, port_priv[port][1]);

        if (port & 0x80)
                amstrad_latch = AMSTRAD_NOLATCH;
        else if (port & 0x4000)
                amstrad_latch = AMSTRAD_SW10;
        else
                amstrad_latch = AMSTRAD_SW9;

        /*           if (!port_inb[port][0] && !port_inb[port][1])
                        pclog("Bad INB %04X %04X:%04X\n", port, CS, pc);*/

        return temp;
}

static void io_outb(uint16_t port, uint8_t val) {
        timer_sync_tsc();
        /* A POST card sees every write to port 80h, whoever else decodes it (the DMA page registers). */
        if (port == POST_CARD_PORT)
                post_card_write(val);
        if (port_outb[port][0])
                port_outb[port][0](port, val, port_priv[port][0]);
        if (port_outb[port][1])
                port_outb[port][1](port, val, port_priv[port][1]);

        /*        if (!port_outb[port][0] && !port_outb[port][1])
                        pclog("Bad OUTB %04X %02X %04X:%08X\n", port, val, CS, pc);*/
}

static uint16_t io_inw(uint16_t port) {
        //        pclog("INW %04X\n", port);
        timer_sync_tsc();
        if (port_inw[port][0])
                return port_inw[port][0](port, port_priv[port][0]);
        if (port_inw[port][1])
                return port_inw[port][1](port, port_priv[port][1]);

        return io_inb(port) | (io_inb(port + 1) << 8);
}

static void io_outw(uint16_t port, uint16_t val) {
        //        printf("OUTW %04X %04X %04X:%08X\n",port,val, CS, pc);
        /*        if ((port & ~0xf) == 0xf000)
                   pclog("OUTW %04X %04X\n", port, val);*/

        timer_sync_tsc();
        if (port_outw[port][0])
                port_outw[port][0](port, val, port_priv[port][0]);
        if (port_outw[port][1])
                port_outw[port][1](port, val, port_priv[port][1]);

        if (port_outw[port][0] || port_outw[port][1])
                return;

        io_outb(port, val);
        io_outb(port + 1, val >> 8);
}

static uint32_t io_inl(uint16_t port) {
        //        pclog("INL %04X\n", port);
        timer_sync_tsc();
        if (port_inl[port][0])
                return port_inl[port][0](port, port_priv[port][0]);
        if (port_inl[port][1])
                return port_inl[port][1](port, port_priv[port][1]);

        return io_inw(port) | (io_inw(port + 2) << 16);
}

static void io_outl(uint16_t port, uint32_t val) {
        /*        if ((port & ~0xf) == 0xf000)
                   pclog("OUTL %04X %08X\n", port, val);*/

        timer_sync_tsc();
        if (port_outl[port][0])
                port_outl[port][0](port, val, port_priv[port][0]);
        if (port_outl[port][1])
                port_outl[port][1](port, val, port_priv[port][1]);

        if (port_outl[port][0] || port_outl[port][1])
                return;

        io_outw(port, val);
        io_outw(port + 2, val >> 16);
}

/*While the CPUs run at the same time on their own threads, one at a time in the devices (smp.h)*/
#define IO_LOCK()                                                                                                                \
        int locked = smp_concurrent;                                                                                             \
        if (locked)                                                                                                              \
        smp_io_lock()
#define IO_UNLOCK()                                                                                                              \
        if (locked)                                                                                                              \
        smp_io_unlock()

uint8_t inb(uint16_t port) {
        uint8_t val;
        IO_LOCK();

        val = io_inb(port);
        if (io_watch_hook)
                io_watch_hook(port, 8, 0, val);
        IO_UNLOCK();
        return val;
}

uint8_t cpu_readport(uint32_t port) { return inb(port); }

void outb(uint16_t port, uint8_t val) {
        IO_LOCK();

        if (io_watch_hook)
                io_watch_hook(port, 8, 1, val);
        io_outb(port, val);
        IO_UNLOCK();
}

uint16_t inw(uint16_t port) {
        uint16_t val;
        IO_LOCK();

        val = io_inw(port);
        if (io_watch_hook)
                io_watch_hook(port, 16, 0, val);
        IO_UNLOCK();
        return val;
}

void outw(uint16_t port, uint16_t val) {
        IO_LOCK();

        if (io_watch_hook)
                io_watch_hook(port, 16, 1, val);
        io_outw(port, val);
        IO_UNLOCK();
}

uint32_t inl(uint16_t port) {
        uint32_t val;
        IO_LOCK();

        val = io_inl(port);
        if (io_watch_hook)
                io_watch_hook(port, 32, 0, val);
        IO_UNLOCK();
        return val;
}

void outl(uint16_t port, uint32_t val) {
        IO_LOCK();

        if (io_watch_hook)
                io_watch_hook(port, 32, 1, val);
        io_outl(port, val);
        IO_UNLOCK();
}
