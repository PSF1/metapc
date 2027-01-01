/*
  MetaPC boards with two processors (Copyright 2026, 2027 Pedro A. Pelaez, GPL
  v2): their own logic for them, the second CPU and an 82093AA I/O APIC.

    Tyan S1564D Tomcat IV  Intel 430HX, PIIX3, SMSC FDC37C669; two Socket 7
                           Pentiums
    NexCom PEAK 6020       Intel 440FX, PIIX3, SMSC FDC37C665GT; two Socket 8
                           Pentium Pros

  Both wire the I/O APIC alike, as the MP tables of their BIOSes say. Its
  inputs: INTIN0 the 8259's INTR, INTIN1 and INTIN3-15 the ISA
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

static void dual_isa_irq(int irq, int state) {
        if (pci_irq_to_pic)
                return; /*a PCI interrupt the PIIX3 routes to the 8259: INTIN16-19 have it*/
        if (irq == 0)
                ioapic_set_pin(2, state);
        else if (irq != 2)
                ioapic_set_pin(irq, state);
}

static void dual_pirq(int pirq, int state) { ioapic_set_pin(16 + pirq, state); }

static void *dual_init(device_t *board) {
        int cpus = model_get_config_int("cpus");
        int threads = model_get_config_int("threads");

        ioapic_init(IOAPIC_BASE, 2);
        pic_irq_hook = dual_isa_irq;
        pci_pirq_hook = dual_pirq;

        /*Only Intel's CPUs have the local APIC the second processor needs; any other runs alone,
          without one.*/
        if (smp_cpu_has_apic())
                smp_init(cpus == 1 ? 1 : 2, threads);
        else
                pclog("%s: the CPU has no local APIC, one processor only\n", board->name);
        return board;
}

static void *s1564d_init() { return dual_init(&s1564d_device); }
static void *peak6020_init() { return dual_init(&peak6020_device); }

static void dual_close(void *p) {
        pic_irq_hook = NULL;
        pci_pirq_hook = NULL;
        smp_close();
        ioapic_close();
}

static device_config_t dual_config[] = {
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

device_t s1564d_device = {"Tyan S1564D", 0, s1564d_init, dual_close, NULL, NULL, NULL, NULL, dual_config};
device_t peak6020_device = {"NexCom PEAK 6020", 0, peak6020_init, dual_close, NULL, NULL, NULL, NULL, dual_config};
