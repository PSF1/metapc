/* The 8254 timer (src/models/pit.c) with the emulator's own timers
   (src/timer.c), in mode 4, the software triggered strobe Linux uses for its
   one-shot clock events: a count written while another runs replaces it at
   once, sooner or later than the old one, and OUT stays high until the
   strobe, so an interrupt already asked for is not taken back. */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "device.h"
#include "io.h"
#include "pic.h"
#include "pit.h"
#include "sound_speaker.h"
#include "timer.h"
#include "video.h"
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

/* ---------------------------------------------------------------- what pit.c and timer.c take from the emulator */

cpu_ctx_t cpu_ctxs[CPU_CTX_MAX]; /* the CPU's variables (cpu_ctx.h): tsc */
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"

int cpu_busspeed = 66666666;
uint64_t xt_cpu_multi;
PPI ppi;
int nmi;
int nmi_auto_clear;
int speakon;
int ppispeakon;

void pclog(const char *format, ...) {}
void fatal(const char *format, ...) {
        fprintf(stdout, "FAIL: fatal: %s", format);
        exit(1);
}
int cpu_get_speed(void) { return 100000000; }
void video_updatetiming(void) {}
void device_speed_changed(void) {}
void speaker_update(void) {}
int dma_channel_read(int channel) { return 0; }
void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv) {}

/* IRQ 0 as an edge triggered 8259 keeps it: asked for until taken, or until the line falls. */
static int irq_pending, irqs;
void picint(uint16_t num) {
        irq_pending = 1;
        irqs++;
}
void picintc(uint16_t num) { irq_pending = 0; }

/* ---------------------------------------------------------------- the tests */

extern void pit_write(uint16_t addr, uint8_t val, void *p);
extern uint8_t pit_read(uint16_t addr, void *p);

static void start(void) {
        timer_reset();
        tsc = 0;
        pit_init();
        pit_write(0x43, 0x38, &pit); /* counter 0, low and high byte, mode 4 */
        irqs = irq_pending = 0;      /* OUT goes high here after power up */
}

static void count_write(int count) {
        pit_write(0x40, count & 0xff, &pit);
        pit_write(0x40, count >> 8, &pit);
}

/* Lets this many clocks of the 8254 pass, one at a time. */
static void clocks(int n) {
        static double frac;

        while (n--) {
                frac += (double)PITCONST / 4294967296.0;
                tsc += (uint64_t)frac;
                frac -= (uint64_t)frac;
                timer_process();
        }
}

static int count_read(void) {
        int low;

        pit_write(0x43, 0x00, &pit); /* latch counter 0 */
        low = pit_read(0x40, &pit);
        return low | (pit_read(0x40, &pit) << 8);
}

static int out_high(void) {
        pit_write(0x43, 0xe2, &pit); /* read back the status of counter 0 */
        return pit_read(0x40, &pit) >> 7;
}

static void test_one_shot(void) {
        start();
        count_write(1000);
        clocks(990);
        CHECK(irqs == 0, "no interrupt before the count ends, got %d", irqs);
        clocks(20);
        CHECK(irqs == 1, "one when it ends, got %d", irqs);
        clocks(3000);
        CHECK(irqs == 1, "and only one, got %d", irqs);
}

static void test_sooner(void) {
        int count;

        start();
        count_write(30000);
        clocks(100);
        count_write(500);
        count = count_read();
        CHECK(count >= 495 && count <= 500, "counts from the new count, got %d", count);
        clocks(490);
        CHECK(irqs == 0, "not before the new count ends, got %d", irqs);
        clocks(20);
        CHECK(irqs == 1, "a shorter count written while counting ends at its own time, got %d", irqs);
        clocks(40000);
        CHECK(irqs == 1, "the replaced count gives no interrupt, got %d", irqs);
}

static void test_later(void) {
        start();
        count_write(500);
        clocks(100);
        count_write(30000);
        clocks(29900);
        CHECK(irqs == 0, "a longer count written while counting puts the interrupt off, got %d", irqs);
        clocks(200);
        CHECK(irqs == 1, "until it ends, got %d", irqs);
}

static void test_out(void) {
        start();
        CHECK(out_high(), "OUT is high after the control word");
        count_write(1000);
        CHECK(out_high(), "OUT stays high while counting");
        clocks(1010);
        CHECK(out_high(), "OUT is high again after the strobe");
        CHECK(irq_pending, "the strobe asks for the interrupt");
        count_write(1000);
        CHECK(irq_pending, "a new count does not take back the interrupt asked for");
}

int main(void) {
        setpitclock(100000000.0f);

        test_one_shot();
        test_sooner();
        test_later();
        test_out();

        if (failures) {
                fprintf(stdout, "%d failure(s)\n", failures);
                return 1;
        }
        fprintf(stdout, "pit: all passed\n");
        return 0;
}
