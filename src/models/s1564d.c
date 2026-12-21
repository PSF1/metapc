/*
  MetaPC Tyan S1564D Tomcat IV (Copyright 2026 Pedro A. Pelaez, GPL v2): the
  board's own logic for two Pentiums. An Intel 430HX with a PIIX3, an SMSC
  FDC37C669 Super I/O and an 82093AA I/O APIC; two Socket 7 CPUs, each with
  its local APIC enabled.

  The I/O APIC's inputs: INTIN0 the 8259's INTR, INTIN1 and INTIN3-15 the ISA
  IRQs, INTIN2 IRQ0 (the PIT), INTIN16-19 PIRQA#-PIRQD#.
*/

#include "ibm.h"
#include "cpu.h"
#include "device.h"
#include "model.h"
#include "pic.h"
#include "apic.h"
#include "ioapic.h"
#include "smp.h"
#include "s1564d.h"

extern void (*pic_irq_hook)(int irq, int state);
extern void (*pci_pirq_hook)(int pirq, int state);
extern int pci_irq_to_pic;

static int s1564d_cpu_has_apic(void) {
        int type = models[model]->cpu[cpu_manufacturer].cpus[cpu].cpu_type;

        return type == CPU_PENTIUM || type == CPU_PENTIUMMMX;
}

static void s1564d_isa_irq(int irq, int state) {
        if (pci_irq_to_pic)
                return; /*a PCI interrupt the PIIX3 routes to the 8259: INTIN16-19 have it*/
        if (irq == 0)
                ioapic_set_pin(2, state);
        else if (irq != 2)
                ioapic_set_pin(irq, state);
}

static void s1564d_pirq(int pirq, int state) { ioapic_set_pin(16 + pirq, state); }

static void *s1564d_init() {
        int cpus = model_get_config_int("cpus");
        int threads = model_get_config_int("threads");

        ioapic_init(IOAPIC_BASE, 2);
        pic_irq_hook = s1564d_isa_irq;
        pci_pirq_hook = s1564d_pirq;

        /*Only a Pentium has the local APIC the second processor needs; any other CPU runs alone,
          without one.*/
        if (s1564d_cpu_has_apic())
                smp_init(cpus == 1 ? 1 : 2, threads);
        else
                pclog("S1564D: the CPU has no local APIC, one processor only\n");
        return &s1564d_device;
}

static void s1564d_close(void *p) {
        pic_irq_hook = NULL;
        pci_pirq_hook = NULL;
        smp_close();
        ioapic_close();
}

static device_config_t s1564d_config[] = {
        {.name = "cpus",
         .description = "Processors",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "One (socket 1)", .value = 1}, {.description = "Two", .value = 2}},
         .default_int = 2},
        {.name = "threads",
         .description = "Run the processors",
         .type = CONFIG_SELECTION,
         .selection = {{.description = "Each on a host thread (faster; with a CPU plugin)", .value = 1},
                       {.description = "Taking turns on one thread (repeatable)", .value = 0}},
         .default_int = 1},
        {.type = -1}};

device_t s1564d_device = {"Tyan S1564D", 0, s1564d_init, s1564d_close, NULL, NULL, NULL, NULL, s1564d_config};
