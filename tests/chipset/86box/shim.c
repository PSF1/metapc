/*
  The rest of 86Box, as far as its opti895.c needs it in the test (see
  README.md). Memory state changes go to MetaPC's mem_set_mem_state, which
  the test records; the rest does nothing.
*/
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include "cpu.h"
#include <86box/86box.h>
#include <86box/device.h>
#include <86box/mem.h>
#include <86box/smram.h>
#include <86box/port_92.h>
#include <86box/chipset.h>

void mem_set_mem_state(uint32_t base, uint32_t size, int state);

int shadowbios, shadowbios_write;
int cpu_busspeed = 33333333;
int in_smm;

void pclog_ex(const char *fmt, va_list ap) {}
void mem_set_mem_state_both(uint32_t base, uint32_t size, int state) { mem_set_mem_state(base, size, state); }
void mem_set_mem_state_cpu_both(uint32_t base, uint32_t size, int state) { mem_set_mem_state(base, size, state); }
void cpu_set_isa_speed(int speed) {}
void smi_raise(void) {}
smram_t *smram_add(void) { return NULL; }
void smram_del(smram_t *smram) {}
void smram_enable(smram_t *smram, uint32_t host_base, uint32_t ram_base, uint32_t size, int flags_normal, int flags_smm) {}
void smram_state_change(smram_t *smram, int smm, int flags) {}

/*The port 92h device is checked on its own (test-chipset port92).*/
const device_t port_92_device = {"Port 92 Register", "port_92", 0, 0, NULL, NULL, NULL, NULL, NULL, NULL, NULL};

void *device_add(const device_t *d) { return d->init ? d->init(d) : NULL; }

/*The 82C802G, set up as 86Box does when the machine starts; the device of
  the machine before is closed first.*/
static void *opti802g;

void ref86box_opti802g_start(void) {
        if (opti802g)
                opti802g_device.close(opti802g);
        opti802g = device_add(&opti802g_device);
}
