/*
  Minimal stand-ins for the parts of MetaPC that the 386-and-later CPU core
  (interpreter and dynarec) talks to, so it runs on its own inside the test
  program. Memory is MetaPC's own (src/memory/mem.c), so the dynarec sees
  the same page and dirty-mask bookkeeping as in the emulator.

  Port reads return a deterministic value and every port access is fed to
  the trace hash (see test_386.c). There are no devices, so no interrupts
  unless a test raises them.
*/
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "ibm.h"
#include "io.h"
#include "pci.h"
#include "pic.h"
#include "timer.h"
#include "x86.h"
#include "model.h"
#include "fdc.h"
#include "ide.h"
#include "ide_sff8038i.h"
#include "lpt.h"
#include "serial.h"
#include "apic.h"
#include "ioapic.h"
#include "smp.h"

#include "test_386.h"

int AT = 1;
/*insc: per CPU (cpu_ctx.h)*/
int nmi_mask;
int pci_burst_time, pci_nonburst_time;
int agp_burst_time, agp_nonburst_time;
double agp_bus_timing;
char logs_path[512] = ".";
int model;
int romset = -1;

/*Called by cpu.c and mem.c for machines the tests never set up. GNU ld drops
  the references with the code that holds them; lld (Windows on ARM) does not.*/
void setpitclock(float clock) {}
int xi8088_bios_128kb() { return 0; }
int model_get_config_int(char *s) { return 0; }
MODEL *models[ROM_MAX];
PIC pic, pic2;
int pic_intpending;
uint32_t timer_target;

static uint32_t io_count;
static uint64_t io_hash; /* of the port accesses since test_io_reset() */

static void io_event(int kind, uint32_t port, uint32_t val) {
        uint32_t words[3] = {(uint32_t)kind, port, val};
        const uint8_t *b = (const uint8_t *)words;
        int c;

        for (c = 0; c < (int)sizeof(words); c++)
                io_hash = (io_hash ^ b[c]) * 0x100000001b3ull;
        test_hash_event(kind, port, val);
}

/* tsc at the last two port writes (check io-time) */
uint64_t test_out_tsc[2];
int test_out_count;

void test_io_reset(void) {
        io_count = 0;
        test_out_count = 0;
        io_hash = 0xcbf29ce484222325ull;
}

uint64_t test_io_hash(void) { return io_hash; }

/* Set: nothing on the bus, every read gives FFh (singlestep) */
int test_io_ff;

/* As src/io.c: a device sees the time of the instruction that accesses it. */
uint8_t inb(uint16_t port) {
        uint8_t v;

        timer_sync_tsc();
        if (test_io_ff)
                return 0xff;
        v = (uint8_t)((port * 0x9e3779b1u + io_count++ * 0x85ebca6bu) >> 13);
        io_event('i', port, v);
        return v;
}
uint16_t inw(uint16_t port) { return inb(port) | (inb(port + 1) << 8); }
uint32_t inl(uint16_t port) { return inw(port) | ((uint32_t)inw(port + 2) << 16); }
void outb(uint16_t port, uint8_t val) {
        timer_sync_tsc();
        test_out_tsc[0] = test_out_tsc[1];
        test_out_tsc[1] = tsc;
        test_out_count++;
        io_event('o', port, val);
}
void outw(uint16_t port, uint16_t val) {
        outb(port, val & 0xff);
        outb(port + 1, val >> 8);
}
void outl(uint16_t port, uint32_t val) {
        outw(port, val & 0xffff);
        outw(port + 2, val >> 16);
}

void io_sethandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv), uint16_t (*inw)(uint16_t addr, void *priv),
                   uint32_t (*inl)(uint16_t addr, void *priv), void (*outb)(uint16_t addr, uint8_t val, void *priv),
                   void (*outw)(uint16_t addr, uint16_t val, void *priv), void (*outl)(uint16_t addr, uint32_t val, void *priv),
                   void *priv) {}
void io_removehandler(uint16_t base, int size, uint8_t (*inb)(uint16_t addr, void *priv),
                      uint16_t (*inw)(uint16_t addr, void *priv), uint32_t (*inl)(uint16_t addr, void *priv),
                      void (*outb)(uint16_t addr, uint8_t val, void *priv), void (*outw)(uint16_t addr, uint16_t val, void *priv),
                      void (*outl)(uint16_t addr, uint32_t val, void *priv), void *priv) {}

/* The board's devices a chipset plugin turns on and off (c-exports.c gives
   them to plugins); a CPU test has none. */
void fdc_add() {}
void fdc_remove() {}
void fdc_update_enh_mode(int enh_mode) {}
void fdc_update_densel_force(int densel_force) {}
void fdc_update_rwc(int drive, int rwc) {}
void fdc_3f1_enable(int enable) {}
void fdc_update_is_nsc(int is_nsc) {}
void fdc_update_densel_polarity(int densel_polarity) {}
int fdd_swap;
void ide_sec_disable() {}
void ide_reset_devices() {}
void keyboard_at_reset() {}
void serial1_set_has_fifo(int has_fifo) {}
int device_get_config_int(char *s) { return 0; }
void timer_add(pc_timer_t *timer, void (*callback)(void *p), void *p, int start_timer) {}
void timer_enable(pc_timer_t *timer) {}
uint64_t TIMER_USEC;
uint8_t mouse_queue[16];
int mouse_queue_start, mouse_queue_end, mouse_scan;
void upc_mouse_send(uint8_t val) {}
void ide_pri_enable() {}
void ide_pri_disable() {}
void lpt1_init(uint16_t port) {}
void lpt1_remove() {}
void lpt2_remove() {}
void serial1_set(uint16_t addr, int irq) {}
void serial2_set(uint16_t addr, int irq) {}
void serial1_remove() {}
void serial2_remove() {}
void pci_add_specific(int card, uint8_t (*read)(int func, int addr, void *priv),
                      void (*write)(int func, int addr, uint8_t val, void *priv), void *priv) {}
void pci_set_agp_bus(int secondary) {}
void agp_gart_init(uint32_t valid_mask) {}
void agp_gart_set_aperture(uint32_t base, uint32_t size, int open) {}
void agp_gart_set_table(uint32_t base) {}
void acer386sx_video_enable(int enable) {}
void pci_set_irq_routing(int pci_int, int irq) {}
void pci_set_card_routing(int card, int pci_int) {}
void pic_init_elcrx() {}
uint64_t PITCONST;
void ide_sec_enable() {}
void sff_bus_master_init(sff_busmaster_t *busmaster) {}
uint8_t sff_bus_master_read(uint16_t port, void *p) { return 0xff; }
void sff_bus_master_write(uint16_t port, uint8_t val, void *p) {}
void stop_emulation_now(void) {}
void sound_add_handler(void (*get_buffer)(int32_t *buffer, int len, void *p), void *p) {}
int sound_pos_global;

/* The APICs of a multiprocessor board, which c-exports.c gives to plugins too. */
const apic_plugin_t *apic_plugin;
const ioapic_plugin_t *ioapic_plugin;
int apic_extint_cpus;
int apic_match(uint8_t dest, int logical) { return 0; }
void apic_bus_message(uint8_t dest, int logical, int mode, uint8_t vector, int level_triggered, int src_cpu) {}
void ioapic_eoi(uint8_t vector) {}
void smp_send_init(int cpu) {}
void smp_send_startup(int cpu, uint8_t vector) {}
void smp_send_smi(int cpu) {}
void timer_disable(pc_timer_t *timer) {}

/* The interrupt a test raised (test_irq_vector, with pic_intpending set),
   which the core takes by calling picinterrupt(): unless test_irq_refuse()
   says not now. test_irq_taken notes the vector taken, for the test. */
int test_irq_vector = -1;
int test_irq_taken = -1;
int (*test_irq_refuse)(void);

uint8_t picinterrupt() {
        uint8_t v;

        if (test_irq_vector < 0 || (test_irq_refuse && test_irq_refuse()))
                return 0xff;
        v = test_irq_vector;
        test_irq_vector = -1;
        pic_intpending = 0;
        test_irq_taken = v;
        return v;
}
void picint(uint16_t num) {}

/* Timers run when tsc passes timer_target; the tests have none. */
void timer_process() { timer_target = (uint32_t)tsc + 0x40000000; }

/* tsc during a block, as in src/timer.c (tsc_sync_on, tsc_sync_cycles: the CPU's, cpu_ctx.h). */
void timer_sync_tsc(void) {
        if (tsc_sync_on) {
                tsc += tsc_sync_cycles - cycles;
                tsc_sync_cycles = cycles;
        }
}

void pclog(const char *format, ...) {
        if (test_verbose) {
                va_list ap;
                va_start(ap, format);
                vprintf(format, ap);
                va_end(ap);
        }
}
void pclog_end() {}

void error(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vfprintf(stderr, format, ap);
        va_end(ap);
}

void (*test_fatal_hook)(void);

void fatal(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vfprintf(stderr, format, ap);
        va_end(ap);
        if (test_fatal_hook)
                test_fatal_hook();
        exit(2);
}
