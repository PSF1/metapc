#include "ibm.h"
#include "apic.h"
#include "cpu_irq.h"
#include "c-plugins.h"

/*Left in, these would answer in place of the C code.*/
static int no_cpu(uint8_t dest, int logical) { return 0; }
static int none(void) { return 0; }
static const apic_plugin_t functions = {.match = no_cpu};

int metapc_chipset_start(const char *name) {
        apic_plugin = &functions;
        cpu_apic_irq_pending = none;
        return 1;
}
