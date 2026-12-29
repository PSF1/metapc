/* The PIIX4's power management registers (src/models/piix_pm.c), through the
   I/O ports it registers: the enables of the general purpose events (GPEN,
   0Eh) and those of the power management events (PMEN, 02h) are two
   registers, and a write to one leaves the other alone. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "io.h"
#include "piix.h"
#include "piix_pm.h"
#include "x86.h"

static int failures;

#define CHECK(cond, ...)                                                                                                         \
        do {                                                                                                                     \
                if (!(cond)) {                                                                                                   \
                        failures++;                                                                                              \
                        fprintf(stdout, "FAIL %s:%d: ", __FILE__, __LINE__);                                                     \
                        fprintf(stdout, __VA_ARGS__);                                                                            \
                        fprintf(stdout, "\n");                                                                                   \
                }                                                                                                                \
        } while (0)

/* ---------------------------------------------------------------- what piix_pm.c takes from the emulator */

cpu_ctx_t cpu_ctxs[CPU_CTX_MAX]; /* the CPU's variables (cpu_ctx.h): tsc */
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"

void pclog(const char *format, ...) {}
void x86_smi_trigger(void) {}
void stop_emulation_now(void) {}
int cpu_get_speed(void) { return 233333333; }

#define PM_BASE 0x4000

static uint8_t (*pm_inb)(uint16_t addr, void *priv);
static void (*pm_outb)(uint16_t addr, uint8_t val, void *priv);
static void *pm_priv;

void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv) {
        if (base == PM_BASE) {
                pm_inb = inb;
                pm_outb = outb;
                pm_priv = priv;
        }
}
void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv), void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv) {}

/* ---------------------------------------------------------------- the tests */

static uint16_t reg_read(int reg) {
        return pm_inb(PM_BASE + reg, pm_priv) | (pm_inb(PM_BASE + reg + 1, pm_priv) << 8);
}
static void reg_write(int reg, uint16_t val) {
        pm_outb(PM_BASE + reg, val & 0xff, pm_priv);
        pm_outb(PM_BASE + reg + 1, val >> 8, pm_priv);
}

#define PMEN 0x02
#define GPEN 0x0e

int main(void) {
        static piix_t piix;

        piix_pm_init(&piix);
        piix_pm_pci_write(0x40, PM_BASE & 0xff, &piix);
        piix_pm_pci_write(0x41, PM_BASE >> 8, &piix);
        piix_pm_pci_write(0x04, 0x01, &piix);
        if (!pm_inb || !pm_outb) {
                fprintf(stdout, "FAIL: no power management ports at %04x\n", PM_BASE);
                return 1;
        }

        CHECK(reg_read(PMEN) == 0 && reg_read(GPEN) == 0, "nothing enabled at first");

        reg_write(PMEN, 0x0120);
        CHECK(reg_read(PMEN) == 0x0120, "PMEN keeps what is written, got %04x", reg_read(PMEN));
        CHECK(reg_read(GPEN) == 0, "a write to PMEN leaves GPEN alone, got %04x", reg_read(GPEN));

        reg_write(GPEN, 0x0a01);
        CHECK(reg_read(GPEN) == 0x0a01, "GPEN keeps what is written, got %04x", reg_read(GPEN));
        CHECK(reg_read(PMEN) == 0x0120, "a write to GPEN leaves PMEN alone, got %04x", reg_read(PMEN));

        reg_write(PMEN, 0);
        CHECK(reg_read(GPEN) == 0x0a01, "clearing PMEN leaves GPEN alone, got %04x", reg_read(GPEN));

        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "piix_pm: all passed\n");
        return 0;
}
