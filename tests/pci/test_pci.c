/* PCI configuration mechanism 2 (src/bus/pci.c, on the port tables of src/io.c): port CF8h
   opens the registers of the devices at C000h-CFFFh while its bits 7-4 (the key) are not 0, and
   has the function in bits 3-1; port CFAh has the bus. */

#include <stdio.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "pci.h"
#include "pic.h"
#include "x86.h"

static int failures;

/* ------------------------------------------------------------ stand-ins */

void pclog(const char *format, ...) {}
void fatal(const char *format, ...) {}
void warning(const char *format, ...) {}
char *current_device_name;
void timer_sync_tsc(void) {}
int amstrad_latch;
int PCI;
void picint(uint16_t num) {}
void picintc(uint16_t num) {}

/* Device 2: a register of each function, and how many writes reached it. */
static uint8_t regs[8];
static int writes;
static uint8_t card_read(int func, int addr, void *priv) { return addr == 0x40 ? regs[func] : 0xee; }
static void card_write(int func, int addr, uint8_t val, void *priv) {
        writes++;
        if (addr == 0x40)
                regs[func] = val;
}

/* The machine starts: every port handler is taken out first. */
static void start(void) {
        io_init();
        pci_init(PCI_CONFIG_TYPE_2);
        pci_add_specific(2, card_read, card_write, NULL);
        for (int c = 0; c < 8; c++)
                regs[c] = 0x50 + c;
}

static void expect(const char *what, int got, int want) {
        if (got != want) {
                failures++;
                fprintf(stdout, "FAIL: %s: %02X, expected %02X\n", what, got, want);
        }
}

#define REG 0xc240

int main(void) {
        start();
        expect("closed at the start", inb(REG), 0xff);
        outb(0xcf8, 0x10);
        expect("opened, function 0", inb(REG), 0x50);
        expect("CF8h reads back", inb(0xcf8), 0x10);

        outb(0xcf8, 0x12);
        expect("function 1 chosen while open", inb(REG), 0x51);
        outb(0xcf8, 0x12);
        expect("the same value written again", inb(REG), 0x51);
        outb(0xcf8, 0xf4);
        expect("another key, function 2", inb(REG), 0x52);
        writes = 0;
        outb(REG, 0xa5);
        expect("a write reaches the device once", writes, 1);
        expect("and its register", regs[2], 0xa5);

        outb(0xcfa, 1);
        expect("bus 1 has no devices", inb(REG), 0xff);
        outb(0xcfa, 0);

        outb(0xcf8, 0x00);
        expect("closed", inb(REG), 0xff);
        outb(0xcf8, 0x02);
        expect("a function with no key", inb(REG), 0xff);
        writes = 0;
        outb(REG, 0x11);
        expect("a write while closed", writes, 0);

        /* The machine starts again with the registers open, on bus 1. */
        outb(0xcf8, 0x12);
        outb(0xcfa, 1);
        start();
        expect("CF8h after a new start", inb(0xcf8), 0x00);
        expect("CFAh after a new start", inb(0xcfa), 0x00);
        expect("closed after a new start", inb(REG), 0xff);
        outb(0xcf8, 0x10);
        outb(0xcfa, 0);
        expect("opened after a new start", inb(REG), 0x50);

        if (failures) {
                fprintf(stdout, "%d failures\n", failures);
                return 1;
        }
        fprintf(stdout, "PCI mechanism 2: all tests passed\n");
        return 0;
}

/* The CPU's own variables (cpu_ctx.h). */
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX];
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
