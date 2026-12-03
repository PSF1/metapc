#include "ibm.h"
#include "cpu.h"
#include "card_bus.h"

#include <pcem/config.h>

#include <stdio.h>
#include <string.h>

int card_bus(const char *kind) {
        static const struct {
                const char *name;
                int bus;
        } names[] = {{"isa8", CARD_BUS_ISA8}, {"isa16", CARD_BUS_ISA16}, {"eisa", CARD_BUS_EISA}, {"vlb", CARD_BUS_VLB},
                     {"pci", CARD_BUS_PCI},   {"agp", CARD_BUS_AGP},     {"mca", CARD_BUS_MCA}};
        char key[64];
        snprintf(key, sizeof(key), "%s_bus", kind);
        char *value = config_get_string(CFG_MACHINE, "Slots", key, NULL);
        if (value)
                for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++)
                        if (!strcmp(value, names[i].name))
                                return names[i].bus;
        if (PCI)
                return CARD_BUS_PCI;
        if (MCA)
                return CARD_BUS_MCA;
        return has_vlb ? CARD_BUS_VLB : CARD_BUS_ISA16;
}
