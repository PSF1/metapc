/*
  What the chipset tests give C plugins (src/cplugin): the part of MetaPC's
  list (c-exports.h) that the chipset plugins use, linked to the test's
  stand-ins (test_chipset.c) and to the real port tables (src/io.c), rather
  than the whole list (most of it belongs to parts of MetaPC this test does
  not build).

  Every name here must be in c-exports.h, with the same kind: the enum below
  is built from that list, and an entry it does not have does not compile.
  A plugin that uses a name of MetaPC's missing here fails to link in the
  test (TinyCC names it with -v): add it here, and to c-exports.h if it is
  not there either.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "io.h"
#include "mem.h"
#include "mem_window.h"
#include "nmi.h"
#include "fdc.h"
#include "fdd.h"
#include "ide.h"
#include "ide_sff8038i.h"
#include "c-plugins.h"
#include "lpt.h"
#include "pci.h"
#include "agp.h"
#include "serial.h"
#include "device.h"
#include "f82c710_upc.h"
#include "keyboard_at.h"
#include "pic.h"
#include "timer.h"
#include "acer386sx.h"
#include "pit.h"
#include "apic.h"
#include "ioapic.h"
#include "cpu_irq.h"
#include "smp.h"

#include "c-exports-table.h"

/*One enumerator per entry of MetaPC's list, by kind.*/
enum {
#define C_PLUGIN_FUNC(n) listed_func_##n,
#define C_PLUGIN_FUNC_AS(n, host) listed_func_##n,
#define C_PLUGIN_DATA(n) listed_data_##n,
#define C_PLUGIN_DATA_AS(n, host) listed_data_##n,
#define C_PLUGIN_TABLE(n) listed_table_##n,
#define C_PLUGIN_TABLE_PTR(n) listed_data_##n,
#include "c-exports.h"
#undef C_PLUGIN_FUNC
#undef C_PLUGIN_FUNC_AS
#undef C_PLUGIN_DATA
#undef C_PLUGIN_DATA_AS
#undef C_PLUGIN_TABLE
#undef C_PLUGIN_TABLE_PTR
        listed_end
};

/*The names given to the plugins: F a function, D a variable, FA a function
  under another name.*/
#define TEST_EXPORTS                                                                                                             \
        /*The C library*/                                                                                                        \
        F(malloc) F(calloc) F(realloc) F(free) F(memset) F(memcpy) F(memmove) F(memcmp) F(strlen) F(strcmp) F(strncmp)           \
        F(strcpy) F(strncpy) F(snprintf) F(vsnprintf) F(atoi)                                                                    \
        /*Logging*/                                                                                                              \
        F(pclog) F(fatal)                                                                                                        \
        /*The chipset's part of MetaPC*/                                                                                         \
        FA(io_sethandler, c_export_io_sethandler) F(io_removehandler) F(inb) F(outb) F(mem_set_mem_state) F(mem_window)          \
        F(flushmmucache) F(flushmmucache_nopc) F(mem_a20_recalc) D(mem_a20_alt) D(mem_size) D(cpu_cache_ext_enabled)             \
        D(cpu_cache_int_enabled) F(cpu_update_waitstates) F(softresetx86) F(cpu_set_edx) F(mem_mapping_disable)              \
        D(ram_remapped_mapping) F(mem_remap_top_256k) F(mem_remap_top_384k) D(cpu_iscyrix)                                       \
        F(mem_mapping_set_addr) F(mem_mapping_set_exec) D(ram_mid_mapping) D(ram)                                               \
        /*The board's devices*/                                                                                                  \
        F(fdc_add) F(fdc_remove) F(serial1_set) F(serial2_set) F(serial1_remove) F(serial2_remove) F(lpt1_init) F(lpt1_remove)   \
        F(lpt2_remove) F(ide_pri_enable) F(ide_pri_disable) F(fdc_update_enh_mode) F(fdc_update_densel_force)                    \
        F(fdc_update_rwc) F(fdc_3f1_enable) F(fdc_update_is_nsc) F(fdc_update_densel_polarity) D(fdd_swap)                       \
        F(ide_sec_disable) F(serial1_set_has_fifo) F(picint) F(device_get_config_int) F(timer_add) F(timer_enable)               \
        D(TIMER_USEC) D(mouse_queue) D(mouse_queue_start) D(mouse_queue_end) D(mouse_scan) F(upc_mouse_send)                     \
        /*PCI*/                                                                                                                  \
        F(pci_add_specific) D(smram_enable) D(smram_disable) F(resetx86) F(keyboard_at_reset) F(ide_reset_devices)               \
        F(pci_set_agp_bus) F(agp_gart_init) F(agp_gart_set_aperture) F(agp_gart_set_table) D(cpu_cur_status)                     \
        /*South bridges*/                                                                                                        \
        D(chipset_pci_card) D(chipset_pci_reset) F(ide_sec_enable) F(sff_bus_master_init) F(sff_bus_master_read)                 \
        F(sff_bus_master_write) F(x86_smi_trigger) F(stop_emulation_now) F(cpu_get_speed)                                        \
        /*Memory of the board's own*/                                                                                            \
        F(mem_mapping_add) F(addreadlookup) F(addwritelookup) D(mem_logical_addr) F(mem_write_ramb_page)                         \
        F(mem_write_ramw_page) F(mem_write_raml_page) D(pages)                                                                   \
        /*RAM and BIOS mapped by the chipset*/                                                                                   \
        F(mem_mapping_enable) D(ram_low_mapping) D(ram_high_mapping) D(bios_mapping) F(mem_read_bios) F(mem_read_biosw)          \
        F(mem_read_biosl) F(mem_write_null) F(mem_write_nullw) F(mem_write_nulll) D(rom) D(biosmask) D(romset) D(mem_a20_key)    \
        D(cpu_waitstates) F(cpu_get_turbo) F(cpu_set_nonturbo_divider) D(nmi_mask) D(is486) D(cpu_state) F(flushmmucache_cr3)  \
        F(mem_mapping_set_handler) F(mem_mapping_set_p) F(mem_read_ram) F(mem_read_ramw) F(mem_read_raml) F(mem_write_ram)       \
        F(mem_write_ramw) F(mem_write_raml)                                                                                      \
        /*The Acer 386SX's video*/                                                                                               \
        F(acer386sx_video_enable)                                                                                                \
        /*PCI interrupts*/                                                                                                       \
        F(pci_set_irq_routing) F(pci_set_card_routing) F(pic_init_elcrx)                                                         \
        /*The Intel boards: the CPU model, and time*/                                                                            \
        D(cpu_s) D(PITCONST) D(tsc)                                                                                              \
        /*The APICs*/                                                                                                            \
        D(chipset_apic_cpus) D(chipset_ioapic_base) D(chipset_ioapic_id) D(apic_plugin) D(ioapic_plugin) D(apic_extint_cpus)     \
        F(apic_match) F(apic_bus_message) F(ioapic_eoi) D(smp_cpu) D(smp_concurrent) F(smp_io_lock) F(smp_io_unlock)             \
        F(smp_send_smi) F(smp_send_init) F(smp_send_startup) F(timer_disable) D(cpu_busspeed) F(picinterrupt)                    \
        D(pic_intpending) D(nmi) D(nmi_auto_clear) D(cpu_apic_active) D(cpu_apic_irq_pending) D(cpu_apic_irq_ack)                \
        D(cpu_apic_nmi_pending) D(cpu_apic_nmi_ack) D(cpu_apic_waiting) D(cpu_apic_off) D(cpu_apic_version)

/*Each name is in MetaPC's list, with the same kind.*/
#define F(n) enum { checked_func_##n = listed_func_##n };
#define D(n) enum { checked_data_##n = listed_data_##n };
#define FA(n, host) enum { checked_func_##n = listed_func_##n };
TEST_EXPORTS
#undef F
#undef D
#undef FA

/*A variable's address, as in c-exports.c: one of the CPU's (cpu_ctx.h) is that CPU's.*/
#define F(n)
#define D(n)                                                                                                                     \
        static void *test_addr_##n(cpu_ctx_t *ctx) {                                                                             \
                cpu_ctx_t *cur = cpu_cur;                                                                                        \
                void *addr;                                                                                                      \
                                                                                                                                 \
                cpu_cur_set(ctx);                                                                                                \
                addr = (void *)&n;                                                                                      \
                cpu_cur_set(cur);                                                                                                \
                return addr;                                                                                                     \
        }
#define FA(n, host)
TEST_EXPORTS
#undef F
#undef D
#undef FA

const c_export_t c_exports[] = {
#define F(n) {#n, (void *)&n, C_EXPORT_FUNC, NULL},
#define D(n) {#n, NULL, C_EXPORT_DATA, test_addr_##n},
#define FA(n, host) {#n, (void *)&host, C_EXPORT_FUNC, NULL},
        TEST_EXPORTS
#undef F
#undef D
#undef FA
        {NULL, NULL, 0}};
