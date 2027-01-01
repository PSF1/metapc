/*
  Tests for chipsets written as C plugins (kind "chipset", src/cplugin).

    test-chipset diff CHIPSET COUNT [--plugin DIR] [-v]
        Runs COUNT random programs of port accesses on a chipset, once on
        its built-in C code and once on its C plugin, and compares
        everything the chipset does: the values read, the memory states it
        sets, the cache changes, the A20 gate and CPU resets, the memory
        remapping and the board's devices it turns on and off (floppy, IDE,
        serial and parallel ports). Each program also resets the machine
        now and then, as the emulator does, which starts the chipset again.
        CHIPSET is
          opti495   plugins/chipset/opti495 against src/models/opti495.c
          opti802g  plugins/chipset/opti802g against 86Box's code for it
                    (86box/opti895.c; see 86box/README.md)
          acc2036   plugins/chipset/acc against src/models/acc2036.c
          acc2168   plugins/chipset/acc against src/models/acc2168.c
          acc3221   plugins/chipset/acc against src/models/acc3221.c
          pb410a    the ACC 2168 and 3221 together, as on the Packard Bell
                    PB410A (they share their ports)
          ali1429   plugins/chipset/ali1429 against src/models/ali1429.c; its
                    programs also reset the PC without starting the machine
                    again (ali1429_reset(), the Reset of the menu), and half
                    of them run with a Cyrix CPU
          cs8230    plugins/chipset/cs8230 against src/models/cs8230.c; the
                    programs run with several amounts of RAM (where the RAM
                    from A0000h goes depends on it)
          neat      plugins/chipset/neat against src/models/neat.c
          sl82c460  plugins/chipset/sl82c460 against src/models/sl82c460.c
          vl82c480  plugins/chipset/vl82c480 against src/models/vl82c480.c; reads
                    and writes through the cache SRAM (Direct Access mode)
          wd76c10   plugins/chipset/wd76c10 against src/models/wd76c10.c (16-bit
                    registers, each at its own port: byte and word accesses)
          um8669f   plugins/chipset/um866x against src/models/um8669f.c
          fdc37c669, fdc37c669_370
                    plugins/chipset/fdc37c669 against
                    src/models/fdc37c669.c, configured at 3F0h and 370h
          fdc37c665 plugins/chipset/fdc37c665 against src/floppy/fdc37c665.c
          fdc37c932fr
                    plugins/chipset/fdc37c932fr against
                    src/floppy/fdc37c93x.c
          pc87306   plugins/chipset/pc87306 against src/models/pc87306.c
          pc87307   plugins/chipset/pc87307 against src/models/pc87307.c
          w83877f, w83877tf
                    plugins/chipset/w83877 against src/models/w83877tf.c:
                    the W83877F configured at 3F0h, the W83877TF at 250h
          w83977tf  plugins/chipset/w83977tf against src/models/w83977tf.c
          i82091aa  plugins/chipset/i82091aa against src/models/82091aa.c
          f82c710   plugins/chipset/f82c710 against
                    src/devices/f82c710_upc.c: ports, and its PS/2 mouse port
                    with a mouse that sends bytes and the timer that polls it
          um8881f   plugins/chipset/um866x against src/models/um8881f.c: PCI
                    configuration space accesses in place of ports
          compaq    plugins/chipset/compaq against src/models/compaq.c: reads and
                    writes through the memory mapping it adds, in place of
                    ports
          i430fx    plugins/chipset/i430fx against src/models/i430fx.c: PCI
                    configuration space, PCI bus resets (i430fx_reset()),
                    and System Management Mode entries and exits
          i430lx    plugins/chipset/i430lx against src/models/i430lx.c: the
                    same, with its reset port (CF9h) in place of
                    i430fx_reset()
          i430hx    plugins/chipset/i430hx against src/models/i430hx.c: as the
                    i430fx
          i430vx    plugins/chipset/i430vx against src/models/i430vx.c: the
                    same
          i440fx    plugins/chipset/i440fx against src/models/i440fx.c: the
                    same
          i440bx    plugins/chipset/i440bx against src/models/i440bx.c: the
                    same, with its PCI-to-AGP bridge (card 1): the AGP bus's
                    number, the graphics aperture and its table
          mvp3      plugins/chipset/mvp3 against src/models/mvp3.c: the VIA
                    Apollo MVP3, the same way; it has no reset of the PCI bus
          scamp     plugins/chipset/scamp against src/models/scamp.c: the VLSI
                    SCAMP, on each amount of RAM its DRAMs make; the programs
                    also read and write through the RAM mappings, the low
                    RAM's among them, whose handlers it changes
          acer386sx plugins/chipset/acer386sx against
                    src/models/acer386sx.c, the chipset of the Acer 386SX25/N,
                    with the board's ports that turn the video, serial and
                    parallel parts on and off; half with a Cyrix CPU
          sis496    plugins/chipset/sis496 against src/devices/sis496.c: PCI
                    configuration space, the shadow RAM and the PCI interrupts
          dells200  plugins/chipset/dells200 against src/models/dells200.c: the
                    A20 gate, and the RAM above 256 KB turned off
          intel_batman, intel_endeavor, intel_zappa
                    plugins/chipset/intel_board against src/models/intel.c,
                    the board registers of the Intel Premiere/PCI, Advanced/EV
                    and Advanced/ZP: port 92h and the timer at 78h of the
                    first, with time going by between accesses, and the
                    switches the others read at 79h, which depend on the CPU
          piix      plugins/chipset/piix against src/models/piix.c and
          piix4     piix_pm.c: PCI interrupt routing, the reset port, the
                    IDE bus master (transfers through it, by the real
                    src/ide/ide_sff8038i.c, and the RAM they leave) and
                    its ports, system management interrupts; the PIIX4
                    with its power management ports, timer and SMBus. Both
                    are started by the C code (piix_init(), piix4_init()),
                    which tells the plugin how the board wires the chip
          vt82c586b plugins/chipset/vt82c586b against src/models/vt82c586b.c:
                    the same for the VIA south bridge, with its USB ports
          sio       plugins/chipset/sio against src/models/sio.c: PCI
                    interrupt routing and the APM ports' interrupts
          cmd640    plugins/chipset/cmd640 against src/models/cmd640.c: an IDE
                    controller, whose channels it turns on and off
          scat      plugins/chipset/scat against src/models/scat.c (the SCAT),
          scatsx    and the SCATsx; besides the ports, the programs read
                    and write through the RAM mappings the chipset has on
                    (it maps all of the RAM itself), on two boards, and the
                    RAM at the end is compared
          headland  plugins/chipset/headland against src/models/headland.c, the
                    same way, on three boards
          apic      plugins/chipset/apic against src/cpu/apic.c, the local
                    APICs of two CPUs: both CPUs reach their registers, each
                    with a time of its own, and take interrupts and NMIs (the
                    hooks of cpu_irq.h), also while the CPUs run at the same
                    time, when the I/O lock must be held; the I/O APIC, whose
                    inputs change, is on its C code
          ioapic    plugins/chipset/ioapic against src/models/ioapic.c, in the
                    same programs, with the local APICs on their C code
          apics     both plugins together

    test-chipset port92 [--plugin DIR] [-v]
        The port 92h of the OPTi 82C802G plugin: the A20 gate and the CPU
        reset (86Box's code for it is not part of the test).

    test-chipset pc87307-devices
    test-chipset w83977tf-devices
        The PC87307 (src/models/pc87307.c) has logical devices 0 to 8 and the
        W83977TF (src/models/w83977tf.c) 0 to 10; the registers of the others
        up to 15, which a program can also choose, read FFh.

    test-chipset 82091aa-serial2
        Register 41h of the 82091AA (src/models/82091aa.c), the second of
        serial port 2, keeps what is written to it and leaves register 31h,
        that of serial port 1, alone.

    test-chipset 82091aa-lpt2
        The 82091AA has one parallel port: setting it takes out the second
        one a machine starts with, at 278h.

    test-chipset f82c710-mouse
        The PS/2 mouse port of the F82C710 (src/devices/f82c710_upc.c): a
        program that writes its address again, the same or another, sends
        each command to the mouse once.

    test-chipset scamp-banks
        The DRAM settings of the SCAMP (RAMMAP, src/models/scamp.c) on each
        amount of RAM: no access lands past the RAM, and 256 Kbit DRAMs set
        as 4 Mbit ones, as a BIOS does to find them, are reached whole.
    test-chipset i430lx-reset-port
        The reset port of the i430LX (CF9h, src/models/i430lx.c) reads 00h when
        the machine starts, whatever was written to it before, so that the
        first 06h written resets the PC.

    test-chipset acer386sx-start
        The registers of the Acer 386SX's chipset (src/models/acer386sx.c)
        when the machine starts are open and clear, whatever they were before.

    test-chipset sis496-shadow
        The shadow RAM of the SiS 496/497 (src/devices/sis496.c): whatever its
        registers 44h and 45h had before, a write to either leaves each 32 KB of
        C0000h-FFFFFh read and written as they say.

    test-chipset pam-start
        The PAM registers of the i430LX, i430FX, i430HX, i430VX, i440FX and
        i440BX when the machine starts: the first 22h written to each (reads from the ROM, writes to the
        RAM, as a BIOS copies itself) sets both of its areas.

    test-chipset piix4-pm [--plugin DIR]
        The PIIX4's power management registers, on the C code and on the
        plugin, as tests/piix does with the C code alone: GPEN and PMEN are
        two registers, and the timer runs at 3.579545 MHz.

    test-chipset apic-fallback
        A plugin for the local APICs whose start fails after it has put itself
        in: they run on the C code.

    test-chipset apic-p6 [--plugin DIR]
        The local APIC of the Pentium Pro, on the C code and on the plugin:
        its version and fifth local vector, and each CPU's turned off with
        its APIC base register (cpu_apic_off[]).

    test-chipset fdc37c665-id [--plugin DIR]
        The FDC37C665GT's ID and revision, which are read only, on the C code
        and on the plugin.

    test-chipset apic-reset-race [--plugin DIR]

  A reset of the machine clears the local APIC of a CPU while that CPU, on its
  own thread, asks it for an interrupt, which takes no lock: the question has
  to end.

    test-chipset apic-wake-race [--plugin DIR]
        A CPU on its own thread takes the interrupts and NMIs another sends
        it, one after another: none is lost, though it asks its APIC only
        when cpu_apic_waiting[] says there may be something.

    test-chipset apic-cost [--plugin DIR]
        Not a test: how long the CPU's question after each block of code takes
        (is there an interrupt or an NMI?), on the C code and on the plugin,
        with nothing waiting. For a PC that does nothing else.

    test-chipset banks [--plugin DIR] [-v]
        The DRAM banks of the OPTi 82C802G plugin (register 24h): for
        several amounts of RAM, sizes the memory as the IBM PS/ValuePoint
        BIOS does, through the RAM windows the plugin sets, and checks that
        it finds the banks the plugin gives the machine, and that the RAM is
        the usual one once register 24h is set for them.

    test-chipset load DIR --expect refused|c [-v]
        Loads one plugin and checks what MetaPC does with it: refused (the
        plugin is not taken), or c (it is taken, but the chipset ends up on
        its C code: it does not compile, has no start or its start fails;
        the port handlers a failed start set are gone). The plugins
        implement opti495.

  The rest of the emulator is small stand-ins below; the I/O port tables are
  the real ones (src/io.c), and the plugins are compiled by TinyCC as in
  MetaPC.
*/
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "ibm.h"
#include "cpu.h"
#include "io.h"
#include "mem.h"
#include "nmi.h"
#include "pic.h"
#include "timer.h"
#include "opti495.h"
#include "acc2036.h"
#include "acc2168.h"
#include "acc3221.h"
#include "ali1429.h"
#include "cs8230.h"
#include "neat.h"
#include "sl82c460.h"
#include "vl82c480.h"
#include "wd76c10.h"
#include "um8669f.h"
#include "fdc37c665.h"
#include "fdc37c669.h"
#include "fdc37c93x.h"
#include "pc87306.h"
#include "pc87307.h"
#include "w83877tf.h"
#include "w83977tf.h"
#include "82091aa.h"
#include "f82c710_upc.h"
#include "keyboard_at.h"
#include "um8881f.h"
#include "pci.h"
#include "compaq.h"
#include "i430fx.h"
#include "i430hx.h"
#include "i430lx.h"
#include "i430vx.h"
#include "i440fx.h"
#include "i440bx.h"
#include "mvp3.h"
#include "agp.h"
#include "piix.h"
#include "vt82c586b.h"
#include "sio.h"
#include "cmd640.h"
#include "scamp.h"
#include "acer386sx.h"
#include "sis496.h"
#include "dells200.h"
#include "intel.h"
#include "model.h"
#include "pit.h"
#include "scat.h"
#include "headland.h"
#include "apic.h"
#include "ioapic.h"
#include "cpu_irq.h"
#include "smp.h"
#include "x86.h"
#include "fdc.h"
#include "fdd.h"
#include "ide.h"
#include "lpt.h"
#include "serial.h"
#include "c-plugins.h"
#include "mem_window.h"
#include "codegen.h"
#include "cpu_plugins.h"

/* ---- Stand-ins for the rest of the emulator ---- */

static int verbose;

int mem_size = 4096;
int amstrad_latch;
int cpu_cache_ext_enabled;
int mem_a20_alt;
int cpu_iscyrix; /*the ALi M1429 hides registers 20h and C0h-FFh from a Cyrix CPU*/

static int a20_recalcs, cpu_resets, edx_sets;
static int port92_events; /*port 92h is part of what the diff compares*/

void timer_sync_tsc(void) {} /*io.c: no CPU runs here*/
void pclog(const char *format, ...) {
        if (verbose) {
                va_list ap;
                va_start(ap, format);
                vprintf(format, ap);
                va_end(ap);
        }
}

void fatal(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        vprintf(format, ap);
        va_end(ap);
        exit(1);
}

/*What the plugin loader (c-plugins.c) needs for CPU plugins, which this
  test does not load.*/
CPU *cpu_s;
void (*codegen_reset_hook)(void);
int cpu_type_from_name(const char *name) { return -1; }
const char *cpu_type_name(int type) { return "?"; }
int cpu_type_base(int type) { return type; }
int cpu_type_add(const char *name, int like, const char **error) { return -1; }
CPU *cpu_table_get(const char *table) { return NULL; }
int cpu_table_add(const char *table, const CPU *model, const char **error) { return -1; }

/* ---- What the chipset does, as a list of events ---- */

enum {
        EV_READ,
        EV_MEM_STATE,
        EV_WAITSTATES,
        EV_FLUSH,
        EV_FLUSH_NOPC,
        EV_A20,
        EV_CPU_RESET,
        EV_SET_EDX,
        EV_MAPPING_DISABLE,
        EV_REMAP_TOP,
        EV_MAPPING_SET_ADDR,
        EV_MAPPING_SET_EXEC,
        EV_FDC,
        EV_SERIAL_SET,
        EV_SERIAL_REMOVE,
        EV_LPT_INIT,
        EV_LPT_REMOVE,
        EV_IDE_PRI,
        EV_MAPPING_ADD,
        EV_READ_LOOKUP,
        EV_WRITE_LOOKUP,
        EV_RAM_WRITE,
        EV_MAPPING_ENABLE,
        EV_NONTURBO,
        EV_FDC_ENH_MODE,
        EV_FDC_DENSEL,
        EV_FDC_RWC,
        EV_FDC_3F1,
        EV_FDC_NSC,
        EV_FDC_POLARITY,
        EV_FDD_SWAP,
        EV_IDE_SEC,
        EV_SERIAL_FIFO,
        EV_PICINT,
        EV_TIMER,
        EV_MOUSE_WRITE,
        EV_HARD_RESET,
        EV_GART_INIT,
        EV_GART_APERTURE,
        EV_GART_TABLE,
        EV_AGP_BUS,
        EV_MAPPING_SET_HANDLER,
        EV_MAPPING_SET_P,
        EV_VIDEO,
        EV_PCI_IRQ,
        EV_PCI_CARD_IRQ,
        EV_ELCR,
        EV_CYCLES,
        EV_SMI,
        EV_POWER_OFF,
        EV_INVALIDATE,
        EV_IO_LOCK,
        EV_PIC_ACK,
        EV_SMP_SEND,
        EV_TIMER_DISABLE,
        EV_APIC
};
static const char *const event_names[] = {"read",
                                          "mem_set_mem_state",
                                          "cpu_update_waitstates",
                                          "flushmmucache",
                                          "flushmmucache_nopc",
                                          "mem_a20_recalc",
                                          "softresetx86",
                                          "cpu_set_edx",
                                          "mem_mapping_disable",
                                          "mem_remap_top",
                                          "mem_mapping_set_addr",
                                          "mem_mapping_set_exec",
                                          "fdc_add/remove",
                                          "serialN_set",
                                          "serialN_remove",
                                          "lptN_init",
                                          "lptN_remove",
                                          "ide_pri_enable/disable",
                                          "mem_mapping_add",
                                          "addreadlookup",
                                          "addwritelookup",
                                          "mem_write_ram*_page",
                                          "mem_mapping_enable",
                                          "cpu_set_nonturbo_divider",
                                          "fdc_update_enh_mode",
                                          "fdc_update_densel_force",
                                          "fdc_update_rwc",
                                          "fdc_3f1_enable",
                                          "fdc_update_is_nsc",
                                          "fdc_update_densel_polarity",
                                          "fdd_swap",
                                          "ide_sec_enable/disable",
                                          "serial1_set_has_fifo",
                                          "picint",
                                          "timer_enable",
                                          "write to the mouse",
                                          "hard reset (1 CPU, 2 keyboard controller, 3 IDE drives, 4 PCI bus)",
                                          "agp_gart_init",
                                          "agp_gart_set_aperture",
                                          "agp_gart_set_table",
                                          "pci_set_agp_bus",
                                          "mem_mapping_set_handler",
                                          "mem_mapping_set_p",
                                          "the board's video on/off",
                                          "pci_set_irq_routing",
                                          "pci_set_card_routing",
                                          "pic_init_elcrx",
                                          "the CPU's cycles",
                                          "x86_smi_trigger",
                                          "stop_emulation_now",
                                          "mem_invalidate_range",
                                          "the I/O lock",
                                          "picinterrupt",
                                          "INIT, STARTUP or SMI sent",
                                          "timer_disable",
                                          "the APICs' state"};

typedef struct event_t {
        int kind;
        uint32_t a, b, c;
} event_t;

#define MAX_EVENTS 65536
static event_t events[2][MAX_EVENTS];
static int event_count[2];
static int recording; /*which list the events go to*/

static void event(int kind, uint32_t a, uint32_t b, uint32_t c) {
        event_t *e;

        if (event_count[recording] >= MAX_EVENTS) {
                fprintf(stdout, "more than %d events in a program\n", MAX_EVENTS);
                exit(1);
        }
        e = &events[recording][event_count[recording]++];
        e->kind = kind;
        e->a = a;
        e->b = b;
        e->c = c;
}

void mem_set_mem_state(uint32_t base, uint32_t size, int state) { event(EV_MEM_STATE, base, size, state); }

/*RAM windows (src/memory/mem_window.c): kept as set, for the banks test;
  they are not events, as neither C chipset has them.*/
typedef struct window_t {
        uint32_t base, size, ram_offset, ram_size;
} window_t;
static window_t windows[MEM_WINDOWS];

int mem_window(int index, uint32_t base, uint32_t size, uint32_t ram_offset, uint32_t ram_size) {
        if (index < 0 || index >= MEM_WINDOWS)
                return -1;
        windows[index].base = base;
        windows[index].size = size;
        windows[index].ram_offset = ram_offset;
        windows[index].ram_size = ram_size;
        return 0;
}
void mem_windows_clear(void) { memset(windows, 0, sizeof(windows)); }
void cpu_update_waitstates() { event(EV_WAITSTATES, cpu_cache_ext_enabled, cpu_cache_int_enabled, 0); }
void flushmmucache() { event(EV_FLUSH, 0, 0, 0); }
void flushmmucache_nopc() { event(EV_FLUSH_NOPC, 0, 0, 0); }

/*Port 92h: the A20 gate and the CPU reset.*/
void mem_a20_recalc() {
        a20_recalcs++;
        if (port92_events)
                event(EV_A20, mem_a20_alt, 0, 0);
}
void softresetx86() {
        cpu_resets++;
        if (port92_events)
                event(EV_CPU_RESET, 0, 0, 0);
}
void cpu_set_edx() {
        edx_sets++;
        if (port92_events)
                event(EV_SET_EDX, 0, 0, 0);
}

/*What a chipset with the reset port of the PCI bus resets (i430LX).*/
void resetx86() { event(EV_HARD_RESET, 1, 0, 0); }
void keyboard_at_reset() { event(EV_HARD_RESET, 2, 0, 0); }
void ide_reset_devices() { event(EV_HARD_RESET, 3, 0, 0); }

/*The RAM's mappings a chipset changes: the memory above 640 KB moved to the
  top of the RAM (ACC 2036 register 23h), the RAM from A0000h made
  available (CS8230), MetaPC's own mappings of the RAM and the BIOS turned
  off by a chipset that maps them itself (SCAT, Headland), and the
  chipset's own mappings. A mapping is given by its number: 1
  ram_remapped_mapping, 2 ram_mid_mapping, 3 ram_low_mapping, 4
  ram_high_mapping, 10h + n bios_mapping[n], 100h + n the n-th mapping the
  chipset added since it started, 0 any other; a place in the RAM by its
  offset from ram. The RAM is 16 MB (and a few bytes, for a long read at
  its end), which only the memory handlers of a chipset read and write.*/
mem_mapping_t ram_remapped_mapping, ram_mid_mapping, ram_low_mapping, ram_high_mapping;
mem_mapping_t bios_mapping[8];
#define RAM_STANDIN (16 * 1024 * 1024)
static uint8_t ram_standin[RAM_STANDIN + 16];
uint8_t *ram = ram_standin;
#define MAX_ADDED 256
static mem_mapping_t *added[MAX_ADDED];
static int added_count;
static uint32_t mapping_number(mem_mapping_t *mapping) {
        int c;

        if (mapping == &ram_remapped_mapping)
                return 1;
        if (mapping == &ram_mid_mapping)
                return 2;
        if (mapping == &ram_low_mapping)
                return 3;
        if (mapping == &ram_high_mapping)
                return 4;
        if (mapping >= bios_mapping && mapping < bios_mapping + 8)
                return 0x10 + (uint32_t)(mapping - bios_mapping);
        for (c = 0; c < added_count; c++)
                if (added[c] == mapping)
                        return 0x100 + c;
        return 0;
}
void mem_mapping_enable(mem_mapping_t *mapping) {
        mapping->enable = 1;
        event(EV_MAPPING_ENABLE, mapping_number(mapping), 0, 0);
}
void mem_mapping_disable(mem_mapping_t *mapping) {
        mapping->enable = 0;
        event(EV_MAPPING_DISABLE, mapping_number(mapping), 0, 0);
}
void mem_mapping_set_addr(mem_mapping_t *mapping, uint32_t base, uint32_t size) {
        mapping->enable = 1; /*as mem.c does*/
        mapping->base = base;
        mapping->size = size;
        event(EV_MAPPING_SET_ADDR, mapping_number(mapping), base, size);
}
void mem_mapping_set_exec(mem_mapping_t *mapping, uint8_t *exec) {
        mapping->exec = exec;
        event(EV_MAPPING_SET_EXEC, mapping_number(mapping), (uint32_t)(exec - ram), 0);
}
/*The BIOS: what the mappings of a chipset that maps it itself read it with
  (SCAT).*/
static uint8_t rom_standin[0x20000];
uint8_t *rom = rom_standin;
uint32_t biosmask = 0x1ffff;
uint8_t mem_read_bios(uint32_t addr, void *priv) { return rom[addr & biosmask]; }
uint16_t mem_read_biosw(uint32_t addr, void *priv) { return rom[addr & biosmask] | (rom[(addr + 1) & biosmask] << 8); }
uint32_t mem_read_biosl(uint32_t addr, void *priv) { return mem_read_biosw(addr, priv) | (mem_read_biosw(addr + 2, priv) << 16); }
void mem_write_null(uint32_t addr, uint8_t val, void *p) {}
void mem_write_nullw(uint32_t addr, uint16_t val, void *p) {}
void mem_write_nulll(uint32_t addr, uint32_t val, void *p) {}
/*Which board it is (SCAT, Headland), the A20 gate of the keyboard
  controller, the wait states and the turbo (SCAT).*/
int romset;
int mem_a20_key;
int cpu_waitstates;
int is486;
int nmi_mask;
void flushmmucache_cr3() { event(EV_FLUSH, 1, 0, 0); }
int cpu_get_turbo() { return 1; }
void cpu_set_nonturbo_divider(int divider) { event(EV_NONTURBO, divider, 0, 0); }
/*Memory of the board's own, with handlers of the chipset's (Compaq): the
  last mapping added is the one a program reads and writes through. The
  accesses note pages as RAM accesses do, and write the RAM through
  mem_write_ram*_page().*/
static mem_mapping_t *added_mapping;
static page_t page_standin[RAM_STANDIN >> 12];
void mem_mapping_add(mem_mapping_t *mapping, uint32_t base, uint32_t size, uint8_t (*read_b)(uint32_t addr, void *p),
                     uint16_t (*read_w)(uint32_t addr, void *p), uint32_t (*read_l)(uint32_t addr, void *p),
                     void (*write_b)(uint32_t addr, uint8_t val, void *p), void (*write_w)(uint32_t addr, uint16_t val, void *p),
                     void (*write_l)(uint32_t addr, uint32_t val, void *p), uint8_t *exec, uint32_t flags, void *p) {
        mapping->enable = size ? 1 : 0;
        mapping->base = base;
        mapping->size = size;
        mapping->read_b = read_b;
        mapping->read_w = read_w;
        mapping->read_l = read_l;
        mapping->write_b = write_b;
        mapping->write_w = write_w;
        mapping->write_l = write_l;
        mapping->exec = exec;
        mapping->flags = flags;
        mapping->p = p;
        mapping->next = NULL;
        added_mapping = mapping;
        if (added_count < MAX_ADDED)
                added[added_count++] = mapping;
        event(EV_MAPPING_ADD, base, size, flags | ((uint32_t)(exec - ram) << 8));
}
void addreadlookup(uint32_t virt, uint32_t phys) { event(EV_READ_LOOKUP, virt, phys, 0); }
void addwritelookup(uint32_t virt, uint32_t phys) { event(EV_WRITE_LOOKUP, virt, phys, 0); }
static void ram_write(uint32_t addr, uint32_t val, int bytes, page_t *p) {
        event(EV_RAM_WRITE, addr, val, (bytes << 24) | (uint32_t)(p - pages));
        if (addr + bytes <= RAM_STANDIN)
                memcpy(&ram[addr], &val, bytes);
}
void mem_write_ramb_page(uint32_t addr, uint8_t val, page_t *p) { ram_write(addr, val, 1, p); }
void mem_write_ramw_page(uint32_t addr, uint16_t val, page_t *p) { ram_write(addr, val, 2, p); }
void mem_write_raml_page(uint32_t addr, uint32_t val, page_t *p) { ram_write(addr, val, 4, p); }

/*The RAM read and written through the usual handlers, which a chipset gives
  back to a mapping it had its own on (SCAMP).*/
uint8_t mem_read_ram(uint32_t addr, void *priv) {
        addreadlookup(mem_logical_addr, addr);
        return ram[addr];
}
uint16_t mem_read_ramw(uint32_t addr, void *priv) {
        uint16_t val;

        addreadlookup(mem_logical_addr, addr);
        memcpy(&val, &ram[addr], 2);
        return val;
}
uint32_t mem_read_raml(uint32_t addr, void *priv) {
        uint32_t val;

        addreadlookup(mem_logical_addr, addr);
        memcpy(&val, &ram[addr], 4);
        return val;
}
void mem_write_ram(uint32_t addr, uint8_t val, void *priv) {
        addwritelookup(mem_logical_addr, addr);
        mem_write_ramb_page(addr, val, &pages[addr >> 12]);
}
void mem_write_ramw(uint32_t addr, uint16_t val, void *priv) {
        addwritelookup(mem_logical_addr, addr);
        mem_write_ramw_page(addr, val, &pages[addr >> 12]);
}
void mem_write_raml(uint32_t addr, uint32_t val, void *priv) {
        addwritelookup(mem_logical_addr, addr);
        mem_write_raml_page(addr, val, &pages[addr >> 12]);
}

/*A chipset that changes the handlers of the low RAM (SCAMP): its programs
  read and write through that mapping too. The event has the handlers that
  are there, a bit each; which they are shows in the reads and the RAM.*/
static int ram_low_handled;
void mem_mapping_set_handler(mem_mapping_t *mapping, uint8_t (*read_b)(uint32_t addr, void *p),
                             uint16_t (*read_w)(uint32_t addr, void *p), uint32_t (*read_l)(uint32_t addr, void *p),
                             void (*write_b)(uint32_t addr, uint8_t val, void *p),
                             void (*write_w)(uint32_t addr, uint16_t val, void *p),
                             void (*write_l)(uint32_t addr, uint32_t val, void *p)) {
        mapping->read_b = read_b;
        mapping->read_w = read_w;
        mapping->read_l = read_l;
        mapping->write_b = write_b;
        mapping->write_w = write_w;
        mapping->write_l = write_l;
        if (mapping == &ram_low_mapping)
                ram_low_handled = 1;
        event(EV_MAPPING_SET_HANDLER, mapping_number(mapping),
              (read_b != NULL) | (read_w != NULL) << 1 | (read_l != NULL) << 2 | (write_b != NULL) << 3 |
                      (write_w != NULL) << 4 | (write_l != NULL) << 5,
              0);
}
void mem_mapping_set_p(mem_mapping_t *mapping, void *p) {
        mapping->p = p;
        event(EV_MAPPING_SET_P, mapping_number(mapping), (uint32_t)(uintptr_t)p, 0);
}

void mem_remap_top_256k() { event(EV_REMAP_TOP, 256, 0, 0); }
void mem_remap_top_384k() { event(EV_REMAP_TOP, 384, 0, 0); }

/*The board's devices a chipset with a Super I/O part (ACC 3221) turns on
  and off.*/
void fdc_add() { event(EV_FDC, 1, 0, 0); }
void fdc_remove() { event(EV_FDC, 0, 0, 0); }
void fdc_update_enh_mode(int enh_mode) { event(EV_FDC_ENH_MODE, enh_mode, 0, 0); }
void fdc_update_densel_force(int densel_force) { event(EV_FDC_DENSEL, densel_force, 0, 0); }
void fdc_update_rwc(int drive, int rwc) { event(EV_FDC_RWC, drive, rwc, 0); }
void fdc_3f1_enable(int enable) { event(EV_FDC_3F1, enable, 0, 0); }
void fdc_update_is_nsc(int is_nsc) { event(EV_FDC_NSC, is_nsc, 0, 0); }
void fdc_update_densel_polarity(int densel_polarity) { event(EV_FDC_POLARITY, densel_polarity, 0, 0); }
int fdd_swap; /*drives A: and B: the other way round; compared after every access*/
void oti067_enable_disable(void *p, int enable) { event(EV_VIDEO, enable, 0, 0); }
void serial1_set(uint16_t addr, int irq) { event(EV_SERIAL_SET, 1, addr, irq); }
void serial2_set(uint16_t addr, int irq) { event(EV_SERIAL_SET, 2, addr, irq); }
void serial1_remove() { event(EV_SERIAL_REMOVE, 1, 0, 0); }
void serial2_remove() { event(EV_SERIAL_REMOVE, 2, 0, 0); }
void lpt1_init(uint16_t port) { event(EV_LPT_INIT, 1, port, 0); }
void lpt1_remove() { event(EV_LPT_REMOVE, 1, 0, 0); }
void lpt2_remove() { event(EV_LPT_REMOVE, 2, 0, 0); }
void ide_pri_enable() { event(EV_IDE_PRI, 1, 0, 0); }
void ide_pri_disable() { event(EV_IDE_PRI, 0, 0, 0); }
void ide_sec_disable() { event(EV_IDE_SEC, 0, 0, 0); }
void ide_sec_enable() { event(EV_IDE_SEC, 1, 0, 0); }
void serial1_set_has_fifo(int has_fifo) { event(EV_SERIAL_FIFO, has_fifo, 0, 0); }
void picint(uint16_t num) { event(EV_PICINT, num, 0, 0); }

/*The machine's settings of the chip's device (F82C710: its IRQs).*/
static int serial_irq = 4;
/*The DIP switches of the Suntac 286 board.*/
static int suntac_ems, suntac_ems_port;
int device_get_config_int(char *s) {
        if (!strcmp(s, "ems"))
                return suntac_ems;
        if (!strcmp(s, "ems_port"))
                return suntac_ems_port;
        return !strcmp(s, "serial_irq") ? serial_irq : 7;
}

/*The last timer added; a program that uses it runs its callback itself.*/
uint64_t TIMER_USEC = 1ull << 32;
static pc_timer_t *added_timer;
/*All of them, for the APICs: one for each CPU.*/
#define MAX_TIMERS 16
static pc_timer_t *timers[MAX_TIMERS];
static int timer_count;
static uint32_t timer_number(pc_timer_t *timer) {
        int c;

        for (c = 0; c < timer_count; c++)
                if (timers[c] == timer)
                        return c;
        return MAX_TIMERS;
}
void timer_add(pc_timer_t *timer, void (*callback)(void *p), void *p, int start_timer) {
        memset(timer, 0, sizeof(pc_timer_t));
        timer->callback = callback;
        timer->p = p;
        timer->enabled = start_timer;
        added_timer = timer;
        if (timer_count < MAX_TIMERS)
                timers[timer_count++] = timer;
}
void timer_enable(pc_timer_t *timer) {
        timer->enabled = 1;
        event(EV_TIMER, timer->ts_integer, timer->ts_frac, timer_number(timer));
}
void timer_disable(pc_timer_t *timer) {
        if (timer->enabled)
                event(EV_TIMER_DISABLE, timer_number(timer), 0, 0);
        timer->enabled = 0;
}

/*What an access to the timer of the Intel Premiere/PCI takes from the CPU's
  cycles (pit.c), and the CPUs whose speed the switches of the Intel boards say
  (the C code finds the machine's in its model): the speeds they tell apart,
  each with the other's bus too, and one of an OverDrive.*/
uint64_t PITCONST = 50ull << 32;
static CPU intel_cpus[] = {{.rspeed = 75000000, .pci_speed = 25000000},   {.rspeed = 75000000, .pci_speed = 30000000},
                           {.rspeed = 90000000, .pci_speed = 30000000},   {.rspeed = 90000000, .pci_speed = 25000000},
                           {.rspeed = 100000000, .pci_speed = 25000000},  {.rspeed = 100000000, .pci_speed = 33333333},
                           {.rspeed = 120000000, .pci_speed = 30000000},  {.rspeed = 120000000, .pci_speed = 33333333},
                           {.rspeed = 133333333, .pci_speed = 33333333},  {.rspeed = 133333333, .pci_speed = 30000000},
                           {.rspeed = 150000000, .pci_speed = 30000000}};
static MODEL intel_model = {.cpu = {{"Intel", intel_cpus}}};
MODEL *models[ROM_MAX] = {&intel_model};
int model, cpu, cpu_manufacturer;

/*What the PS/2 mouse sends (keyboard_at.c, mouse_ps2.c), and what it is
  sent.*/
uint8_t mouse_queue[16];
int mouse_queue_start, mouse_queue_end;
int mouse_scan;
static void mouse_standin(uint8_t val, void *p) { event(EV_MOUSE_WRITE, val, p == &mouse_queue, 0); }

/*PCI configuration space (pci.c): the functions a chipset gives for its
  cards, which the programs of a PCI chipset call.*/
#define PCI_CARDS 32
static uint8_t (*pci_read_fn[PCI_CARDS])(int func, int addr, void *priv);
static void (*pci_write_fn[PCI_CARDS])(int func, int addr, uint8_t val, void *priv);
static void *pci_priv_fn[PCI_CARDS];
void pci_add_specific(int card, uint8_t (*read)(int func, int addr, void *priv),
                      void (*write)(int func, int addr, uint8_t val, void *priv), void *priv) {
        if (card >= 0 && card < PCI_CARDS) {
                pci_read_fn[card] = read;
                pci_write_fn[card] = write;
                pci_priv_fn[card] = priv;
        }
}

/*Which interrupt each PCI slot's lines go to, and the 8259s' edge/level
  registers (SiS 496/497, south bridges).*/
void pci_set_irq_routing(int pci_int, int irq) { event(EV_PCI_IRQ, pci_int, irq, 0); }
void pci_set_card_routing(int card, int pci_int) { event(EV_PCI_CARD_IRQ, card, pci_int, 0); }
void pic_init_elcrx() { event(EV_ELCR, 0, 0, 0); }

/*The AGP side of a chipset (agp.c, pci.c): the bus behind its bridge, the
  aperture and its table.*/
void pci_set_agp_bus(int secondary) { event(EV_AGP_BUS, secondary, 0, 0); }
void agp_gart_init(uint32_t valid_mask) { event(EV_GART_INIT, valid_mask, 0, 0); }
void agp_gart_set_aperture(uint32_t base, uint32_t size, int open) { event(EV_GART_APERTURE, base, size, open != 0); }
void agp_gart_set_table(uint32_t base) { event(EV_GART_TABLE, base, 0, 0); }

/*What a south bridge does besides (piix.c): system management interrupts,
  the power switch, and the IDE controller's transfers through its bus master (ide.c calls these).*/
void x86_smi_trigger(void) { event(EV_SMI, 0, 0, 0); }
void stop_emulation_now(void) { event(EV_POWER_OFF, 0, 0, 0); }
int cpu_get_speed() { return 233333333; }
void mem_invalidate_range(uint32_t start_addr, uint32_t end_addr) { event(EV_INVALIDATE, start_addr, end_addr, 0); }
static int (*bus_master_read_data)(int channel, uint8_t *data, int size, void *p);
static int (*bus_master_write_data)(int channel, uint8_t *data, int size, void *p);
static void (*bus_master_set_irq)(int channel, void *p);
static void *bus_master_p;
void ide_set_bus_master(int (*read_data)(int channel, uint8_t *data, int size, void *p),
                        int (*write_data)(int channel, uint8_t *data, int size, void *p),
                        void (*set_irq)(int channel, void *p), void *p) {
        bus_master_read_data = read_data;
        bus_master_write_data = write_data;
        bus_master_set_irq = set_irq;
        bus_master_p = p;
}
/*The north bridge's part of a reset of the PCI bus.*/
static void pci_reset_standin(void) { event(EV_HARD_RESET, 4, 0, 0); }

/*What the APICs have to do with: the CPUs' interrupts and NMIs (pic.c, nmi.c, the hooks of
  386_common.c), the multiprocessor scheduler (smp.c), and the I/O lock (smp_lock.c), which one
  thread takes here: it is an event, with the state of the running CPU's local APIC, so that a
  change made outside of the lock shows.*/
int pic_intpending;
int nmi, nmi_auto_clear;
extern int cpu_busspeed; /*86box/shim.c*/
int cpu_apic_active;
int (*cpu_apic_irq_pending)(void);
uint8_t (*cpu_apic_irq_ack)(void);
int (*cpu_apic_nmi_pending)(void);
void (*cpu_apic_nmi_ack)(void);
int cpu_apic_waiting[2];
int cpu_apic_off[2];
uint32_t cpu_apic_version = 0x00030011;
volatile int smp_concurrent;
static int io_lock_depth;
static uint32_t apic_state(void) {
        uint32_t reg, sum = 0;

        for (reg = 0x100; reg < 0x280; reg += 0x10)
                sum = sum * 31 + apic_read_reg(smp_cpu, reg);
        return sum * 8 + (nmi ? 4 : 0) + (nmi_auto_clear ? 2 : 0) + (apic_cpu_wakeup(smp_cpu, 0) ? 1 : 0);
}
/*Two threads take it, for real, in the tests where the CPUs run at the same time*/
static int io_lock_real, io_lock_held;
void smp_io_lock(void) {
        if (io_lock_real) {
                while (__atomic_exchange_n(&io_lock_held, 1, __ATOMIC_ACQUIRE))
                        ;
                return;
        }
        io_lock_depth++;
        event(EV_IO_LOCK, 1, io_lock_depth, apic_state());
}
void smp_io_unlock(void) {
        if (io_lock_real) {
                __atomic_store_n(&io_lock_held, 0, __ATOMIC_RELEASE);
                return;
        }
        event(EV_IO_LOCK, 0, io_lock_depth, apic_state());
        io_lock_depth--;
}
uint8_t picinterrupt() {
        event(EV_PIC_ACK, io_lock_depth, 0, 0);
        pic_intpending = 0;
        return 0x71;
}
void smp_send_init(int cpu) { event(EV_SMP_SEND, 1, cpu, 0); }
void smp_send_startup(int cpu, uint8_t vector) { event(EV_SMP_SEND, 2, cpu, vector); }
void smp_send_smi(int cpu) { event(EV_SMP_SEND, 3, cpu, 0); }

/*What the chipset does when the CPU enters and leaves System Management
  Mode (i430FX); the programs of a PCI chipset call them now and then.*/
void (*smram_enable)(void);
void (*smram_disable)(void);

/* ---- The chipsets ---- */

extern void *port_priv[0x10000][2];

void ref86box_opti802g_start(void); /*86box/shim.c*/

/*The C code of each chipset, with the plugins out of the way.*/
static void opti495_c_start(void) {
        c_chipset_enabled = 0;
        opti495_init();
}
static void acc2036_c_start(void) {
        c_chipset_enabled = 0;
        acc2036_init();
}
static void acc2168_c_start(void) {
        c_chipset_enabled = 0;
        acc2168_init();
}
static void acc3221_c_start(void) {
        c_chipset_enabled = 0;
        acc3221_init();
}
static void pb410a_c_start(void) {
        c_chipset_enabled = 0;
        acc2168_init();
        acc3221_init();
}
static void ali1429_c_start(void) {
        c_chipset_enabled = 0;
        ali1429_init();
}
static void cs8230_c_start(void) {
        c_chipset_enabled = 0;
        cs8230_init();
}
static void neat_c_start(void) {
        c_chipset_enabled = 0;
        neat_init();
}
static void sl82c460_c_start(void) {
        c_chipset_enabled = 0;
        sl82c460_init();
}
static void vl82c480_c_start(void) {
        c_chipset_enabled = 0;
        vl82c480_init();
}
static void wd76c10_c_start(void) {
        c_chipset_enabled = 0;
        wd76c10_init();
}
static void um8669f_c_start(void) {
        c_chipset_enabled = 0;
        um8669f_init();
}
static void fdc37c669_c_start(void) {
        c_chipset_enabled = 0;
        fdc37c669_init();
}
static void fdc37c669_370_c_start(void) {
        c_chipset_enabled = 0;
        fdc37c669_init_at(0x370);
}
static void fdc37c665_c_start(void) {
        c_chipset_enabled = 0;
        fdc37c665_init();
}
static void fdc37c932fr_c_start(void) {
        c_chipset_enabled = 0;
        fdc37c932fr_init();
}
static void pc87306_c_start(void) {
        c_chipset_enabled = 0;
        pc87306_init(0x2e);
}
static void pc87307_c_start(void) {
        c_chipset_enabled = 0;
        pc87307_init(0x2e);
}
static void w83877f_c_start(void) {
        c_chipset_enabled = 0;
        w83877f_init(0x3f0, 0x87);
}
static void w83877tf_c_start(void) {
        c_chipset_enabled = 0;
        w83877tf_init(0x250, 0x89);
}
static void w83977tf_c_start(void) {
        c_chipset_enabled = 0;
        w83977tf_init(0x3f0, 0x87);
}
static void i82091aa_c_start(void) {
        c_chipset_enabled = 0;
        aip_82091aa_init(0x22);
}
static void f82c710_c_start(void) {
        c_chipset_enabled = 0;
        f82c710_upc_device.init();
}
static void i430fx_c_start(void) {
        c_chipset_enabled = 0;
        i430fx_init();
}
static void i430lx_c_start(void) {
        c_chipset_enabled = 0;
        i430lx_init();
}
static void i430hx_c_start(void) {
        c_chipset_enabled = 0;
        i430hx_init();
}
static void i430vx_c_start(void) {
        c_chipset_enabled = 0;
        i430vx_init();
}
static void i440fx_c_start(void) {
        c_chipset_enabled = 0;
        i440fx_init();
}
static void i440bx_c_start(void) {
        c_chipset_enabled = 0;
        i440bx_init();
}
static void mvp3_c_start(void) {
        c_chipset_enabled = 0;
        mvp3_init();
}
static void scamp_c_start(void) {
        c_chipset_enabled = 0;
        scamp_init();
}
static void acer386sx_c_start(void) {
        c_chipset_enabled = 0;
        acer386sx_init();
}
static void sis496_c_start(void) {
        c_chipset_enabled = 0;
        sis496_device.init();
}
static void dells200_c_start(void) {
        c_chipset_enabled = 0;
        dells200_chipset_init();
}
static void intel_batman_c_start(void) {
        c_chipset_enabled = 0;
        intel_batman_init();
}
static void intel_endeavor_c_start(void) {
        c_chipset_enabled = 0;
        intel_endeavor_init();
}
static void intel_zappa_c_start(void) {
        c_chipset_enabled = 0;
        intel_zappa_init();
}
/*The south bridges: their C code is given how the board wires them, and
  passes it to the plugin.*/
static void piix_board_start(void) { piix_init(7, 0x0c, 0x0b, 0x0a, 0x09, pci_reset_standin); }
static void piix4_board_start(void) { piix4_init(7, 0x08, 0x09, 0x0a, 0x0b, pci_reset_standin); }
static void vt82c586b_board_start(void) { vt82c586b_init(7, 8, 9, 10, 0); }
static void sio_board_start(void) { sio_init(2, 0x0c, 0x0e, 0x06, 0); }
static void cmd640_board_start(void) { cmd640b_init(1); }
/*The APICs of the Tyan S1564D, as s1564d_init() and smp_init() start them after the machine
  before let them go*/
static int apic_cpu_count = 2;
static void apics_board_start(void) {
        cpu_cur_set(&cpu_ctxs[0]);
        apic_close();
        ioapic_close();
        ioapic_init(IOAPIC_BASE, 2);
        apic_init(apic_cpu_count);
}
static void scat_c_start(void) {
        c_chipset_enabled = 0;
        scat_init();
}
static void scatsx_c_start(void) {
        c_chipset_enabled = 0;
        scatsx_init();
}
static void headland_c_start(void) {
        c_chipset_enabled = 0;
        headland_init();
}
static void compaq_c_start(void) {
        c_chipset_enabled = 0;
        compaq_init();
}
static void um8881f_c_start(void) {
        c_chipset_enabled = 0;
        um8881f_init();
}

/*Registers a program mostly writes to: the chipset's, and a few around them.*/
static const uint8_t opti495_indexes[] = {0x1e, 0x1f, 0x20, 0x21, 0x22, 0x23, 0x24, 0x25, 0x26, 0x27,
                                          0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2e};
static const uint8_t opti802g_indexes[] = {0x00, 0x01, 0x02, 0x1f, 0x20, 0x21, 0x22, 0x22, 0x23, 0x23, 0x24, 0x25, 0x26,
                                           0x26, 0x27, 0x28, 0x29, 0x2a, 0x2b, 0x2c, 0x2d, 0x2d, 0x2e, 0x2f, 0x30, 0xdf,
                                           0xe0, 0xe0, 0xe1, 0xe1, 0xe2, 0xe3, 0xe8, 0xeb, 0xef, 0xf0};
static const uint8_t acc2036_indexes[] = {0x20, 0x21, 0x22, 0x22, 0x22, 0x23, 0x23, 0x23, 0x2b, 0x2c, 0x2c, 0x2c, 0x2d, 0xbb, 0xbc};
static const uint8_t acc2168_indexes[] = {0x00, 0x01, 0x02, 0x02, 0x02, 0x02, 0x03, 0x04};
static const uint8_t acc3221_indexes[] = {0xbb, 0xbc, 0xbe, 0xbe, 0xbf, 0xbf, 0xdb, 0xdb, 0xdc,
                                          0xdd, 0xde, 0xde, 0xfb, 0xfb, 0xfe, 0xfe, 0xff};
static const uint8_t pb410a_indexes[] = {0x01, 0x02, 0x02, 0x02, 0x03, 0xbb, 0xbc, 0xbe, 0xbf, 0xdb,
                                         0xdc, 0xdd, 0xde, 0xde, 0xfb, 0xfb, 0xfe, 0xfe, 0xff};
static const uint8_t ali1429_indexes[] = {0x12, 0x13, 0x13, 0x13, 0x14, 0x14, 0x14, 0x15, 0x1f, 0x20, 0x21, 0xbf, 0xc0, 0xff};
static const uint8_t cs8230_indexes[] = {0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x09, 0x09, 0x0a, 0x0b, 0x0c,
                                         0x0d, 0x0e, 0x0e, 0x0f, 0x0f, 0x10, 0x13, 0x14, 0x28, 0x2a, 0x2b};
/*Its data ports; the first is the one used most. Port 92h and 78h of the
  ACC 2168 are not indexed, they come in as data ports.*/
static const uint16_t opti495_data[] = {0x24};
static const uint16_t opti802g_data[] = {0x24, 0x23, 0xe1, 0xe2};
static const uint16_t acc_data[] = {0xf3};
static const uint16_t acc2168_data[] = {0xf3, 0x92, 0x78};
static const uint16_t ali1429_data[] = {0x23};
static const uint8_t neat_indexes[] = {0x00, 0x5f, 0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68,
                                       0x69, 0x6a, 0x6b, 0x6c, 0x6d, 0x6e, 0x6e, 0x6e, 0x6f, 0x70, 0xff};
static const uint16_t cs8230_data[] = {0x23};
/*The NEAT's EMS page registers of the four windows; they read FFh.*/
static const uint16_t neat_data[] = {0x23, 0x208, 0x4209, 0x8208, 0xc209};

static const uint8_t sl82c460_indexes[] = {0x00, 0x17, 0x18, 0x18, 0x18, 0x19, 0x19, 0x19, 0x1a, 0x1b, 0x1b, 0x1b, 0x1c, 0xff};
static const uint16_t sl82c460_data[] = {0xa9};
static const uint8_t vl82c480_indexes[] = {0x00, 0x01, 0x0c, 0x0d, 0x0e, 0x0f, 0x0f, 0x10, 0x11, 0x12, 0x12, 0x13, 0x19, 0x19, 0x24, 0x25, 0xff};
/*Port 92h and the A20 and reset ports EEh and EFh come in as data ports.*/
static const uint16_t vl82c480_data[] = {0xed, 0x92, 0xee, 0xef};
/*The WD76C10 has no index port: its "index port" is the serial ports'
  register (2072h), the others come in as data ports.*/
static const uint8_t wd76c10_indexes[] = {0x00, 0x01, 0x10, 0x11, 0x20, 0x23, 0x40, 0x45, 0x60, 0x67, 0x80, 0x89, 0xff};
static const uint16_t wd76c10_data[] = {0x2873, 0x92, 0x93, 0x2073, 0x2872, 0x5872, 0x5873, 0x6072, 0x6073, 0x5874};
/*The UM8669F: AAh unlocks it, 55h locks it, bit 7 of C1h puts the Plug and
  Play ports (279h, A79h, 3E3h) there; the values its data ports are
  written are often its Plug and Play registers and devices.*/
static const uint8_t um8669f_indexes[] = {0xaa, 0xaa, 0xaa, 0xaa, 0x55, 0xc1, 0xc1, 0xc1, 0xc1, 0xc0, 0xc2, 0x00, 0xff};
static const uint16_t um8669f_data[] = {0xa79, 0x109, 0x279, 0x279, 0x3e3, 0x109};
static const uint8_t um8669f_values[] = {0x80, 0xff, 0x07, 0x30, 0x60, 0x61, 0x70, 0x74, 0x00, 0x01,
                                         0x02, 0x03, 0x05, 0x03, 0xf8, 0x78, 0x04, 0x06};
/*The FDC37C669: 55h twice enters configuration mode, AAh leaves it (register
  AAh of the readback too); 01h makes registers 00h-0Fh read-only when a
  value without bit 7 is written, so it comes up less than the others. The
  values are often addresses, IRQs and the bits that power the devices.*/
static const uint8_t fdc37c669_indexes[] = {0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0xaa, 0x00, 0x00, 0x01, 0x02, 0x02,
                                            0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0b, 0x0c, 0x0d,
                                            0x0e, 0x0f, 0x10, 0x11, 0x12, 0x1e, 0x1f, 0x20, 0x20, 0x21, 0x22, 0x23,
                                            0x23, 0x24, 0x24, 0x25, 0x25, 0x26, 0x27, 0x28, 0x28, 0x29, 0x2a, 0xff};
static const uint16_t fdc37c669_data[] = {0x3f1};
static const uint16_t fdc37c669_370_data[] = {0x371};
static const uint8_t fdc37c669_values[] = {0xfc, 0xfe, 0xbe, 0xfa, 0xba, 0xde, 0x9e, 0xef, 0x3c, 0x3f,
                                           0x43, 0x34, 0x88, 0x9c, 0x8c, 0x80, 0x08, 0x28, 0x01, 0x00};
/*In configuration mode.*/
static const uint16_t fdc37c669_prologue[] = {0x3f0, 0x55, 0x3f0, 0x55};
static const uint16_t fdc37c669_370_prologue[] = {0x370, 0x55, 0x370, 0x55};
/*The FDC37C665: 55h twice opens the registers, AAh closes them. 01h has the
  parallel port and the addresses of COM3 and COM4, 02h the serial ports, 03h
  and 05h what the floppy controller does.*/
static const uint8_t fdc37c665_indexes[] = {0x55, 0x55, 0x55, 0x55, 0xaa, 0x01, 0x01, 0x01, 0x02, 0x02, 0x02, 0x03, 0x05, 0x05,
                                            0x00, 0x04, 0x0d, 0x0e, 0x0f, 0x12};
static const uint16_t fdc37c665_prologue[] = {0x3f0, 0x55, 0x3f0, 0x55};
/*The FDC37C932FR: the same key; the registers are those of the logical
  device chosen in 07h, among them the floppy controller (0), the parallel port
  (3), the serial ports (4 and 5) and the ones that are not there (10 to 15).
  22h turns the devices on as well as each one's 30h.*/
static const uint8_t fdc37c932fr_indexes[] = {0x55, 0x55, 0x55, 0x55, 0xaa, 0x07, 0x07, 0x07, 0x07, 0x07, 0x22, 0x22, 0x30, 0x30,
                                              0x30, 0x60, 0x60, 0x61, 0x61, 0x70, 0x70, 0xf0, 0xf0, 0xf1, 0xf1, 0x20, 0x21,
                                              0x2f, 0x31, 0xff};
static const uint8_t fdc37c932fr_values[] = {0x00, 0x03, 0x04, 0x05, 0x00, 0x03, 0x04, 0x05, 0x01, 0x02, 0x06, 0x07, 0x08, 0x09,
                                             0x0a, 0x0f, 0x39, 0x39, 0x31, 0x28, 0xf8, 0x78, 0xe8, 0x10, 0x0c, 0xff};
static const uint16_t fdc37c932fr_prologue[] = {0x3f0, 0x55, 0x3f0, 0x55, 0x3f0, 0x22, 0x3f1, 0x39};
/*The PC87306: the function enable, address and Plug and Play registers move
  the devices, 0Fh the general purpose ports: the programs read the places
  the values below put them at (78h, 74h, 3E8h).*/
static const uint8_t pc87306_indexes[] = {0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x01, 0x1b, 0x1b,
                                          0x0f, 0x0f, 0x08, 0x12, 0x02, 0x20, 0x2f};
static const uint16_t pc87306_data[] = {0x2f, 0x78, 0x79, 0x74, 0x75, 0x3e8, 0x3e9};
static const uint8_t pc87306_values[] = {0x0f, 0x07, 0x0b, 0x0d, 0x0e, 0x1e, 0x1d, 0xfa, 0x10, 0x98,
                                         0x30, 0x20, 0x01, 0x02, 0x4f, 0xcf, 0x6a, 0xee, 0x3c, 0x00};
/*The PC87307: Plug and Play registers of the logical device chosen in 07h,
  among them the floppy controller (3), the ports (4 to 6) and the ones that
  are not there (9 to 15).*/
static const uint8_t pc87307_indexes[] = {0x07, 0x07, 0x07, 0x07, 0x30, 0x30, 0x60, 0x61, 0x70, 0x74, 0x20, 0x21, 0x22, 0x31, 0xff};
static const uint16_t pc87307_data[] = {0x2f};
static const uint8_t pc87307_values[] = {0x03, 0x04, 0x05, 0x06, 0x03, 0x04, 0x05, 0x06, 0x01, 0x01, 0x00, 0x02,
                                         0x07, 0x08, 0x09, 0x0f, 0xf8, 0x78, 0xe8, 0x16};
/*The W83877F and W83877TF: 87h written twice to 3F0h, or 89h to 250h, opens
  the registers (86h and 88h with bit 5 of register 0Ch clear); register 16h
  moves the configuration ports between the two places. The programs use the
  ports of both.*/
static const uint8_t w83877_indexes[] = {0x87, 0x87, 0x87, 0x87, 0x87, 0x87, 0x86, 0x86, 0x86, 0xaa, 0x09, 0x0c, 0x0c, 0x16,
                                         0x16, 0x20, 0x20, 0x23, 0x23, 0x24, 0x24, 0x25, 0x25, 0x26, 0x27, 0x28, 0x28, 0x29,
                                         0x03, 0x0b, 0x0d};
static const uint16_t w83877f_data[] = {0x3f1, 0x250, 0x251, 0x252};
static const uint16_t w83877tf_data[] = {0x252, 0x250, 0x250, 0x250, 0x250, 0x3f0, 0x3f1};
static const uint8_t w83877_values[] = {0x89, 0x89, 0x89, 0x88, 0x88, 0x87, 0x87, 0x86, 0x00, 0x01, 0x04, 0x05,
                                        0x02, 0x28, 0x08, 0xfc, 0xde, 0xfe, 0xbe, 0x43, 0x3f, 0x40};
static const uint16_t w83877f_prologue[] = {0x3f0, 0x87, 0x3f0, 0x87};
static const uint16_t w83877tf_prologue[] = {0x250, 0x89};
/*The W83977TF: 87h written twice to 3F0h opens the registers, AAh closes
  them; they are those of the logical device chosen in 07h, among them the
  floppy controller (0), the ports (1 to 3) and the ones that are not there
  (11 to 15).*/
static const uint8_t w83977tf_indexes[] = {0x87, 0x87, 0x87, 0x87, 0x87, 0x87, 0x87, 0xaa, 0x07, 0x07, 0x07, 0x07, 0x07, 0x07, 0x30,
                                           0x30, 0x30, 0x60, 0x60, 0x61, 0x61, 0x70, 0x70, 0x74, 0x74, 0x20, 0x21, 0x31, 0xff};
static const uint16_t w83977tf_data[] = {0x3f1};
static const uint8_t w83977tf_values[] = {0x00, 0x01, 0x02, 0x03, 0x00, 0x01, 0x02, 0x03, 0x01, 0x05, 0x09, 0x0a,
                                          0x0b, 0x0f, 0xf8, 0x78, 0xe8, 0x16};
static const uint16_t w83977tf_prologue[] = {0x3f0, 0x87, 0x3f0, 0x87};
/*The 82091AA: each device has its own registers, with its address, IRQ and
  whether it is on in the first.*/
static const uint8_t i82091aa_indexes[] = {0x02, 0x03, 0x10, 0x10, 0x11, 0x20, 0x20, 0x20, 0x21, 0x30, 0x30, 0x30,
                                           0x31, 0x40, 0x40, 0x40, 0x41, 0x50, 0x00, 0x01, 0x04, 0x42, 0xff};
static const uint16_t i82091aa_data[] = {0x23};
/*The F82C710: which devices are on (00h, 0Ch), their addresses (04h, 06h, and
  0Dh for the mouse port, which the values put at 240h and 250h), and 0Fh,
  which closes the registers.*/
static const uint8_t f82c710_indexes[] = {0x00, 0x00, 0x00, 0x04, 0x04, 0x06, 0x06, 0x0c, 0x0c, 0x0d, 0x0d, 0x0d,
                                          0x01, 0x02, 0x03, 0x05, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0e, 0x0f};
static const uint16_t f82c710_data[] = {0x391, 0x240, 0x241, 0x241, 0x250, 0x251, 0x2fa, 0x3fa};
static const uint8_t f82c710_values[] = {0x90, 0x90, 0x94, 0x80, 0xd0, 0x88, 0x0c, 0x04, 0x08, 0xa0,
                                         0x20, 0xe0, 0xfe, 0xde, 0x9e, 0x00};
static const int f82c710_romsets[] = {ROM_PC5086, ROM_HYUNDAI_SUPER286TR};
/*The registers of a PCI chipset's cards a program mostly writes to.*/
static const uint8_t um8881f_indexes[] = {0x00, 0x03, 0x04, 0x05, 0x40, 0x53, 0x54, 0x54, 0x55, 0x55, 0x55, 0x56, 0xff};
static const int um8881f_cards[] = {16, 18};
static const uint8_t i430fx_indexes[] = {0x00, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0c, 0x0d, 0x0e, 0x10, 0x4e, 0x4f,
                                         0x50, 0x52, 0x57, 0x59, 0x59, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
                                         0x5f, 0x60, 0x72, 0x72, 0x72, 0x72, 0x72, 0x73, 0xff};
static const int i430fx_cards[] = {0};
static const uint8_t i430vx_indexes[] = {0x00, 0x04, 0x05, 0x06, 0x07, 0x07, 0x08, 0x0c, 0x0d, 0x0e, 0x10, 0x4e, 0x4f,
                                         0x50, 0x52, 0x53, 0x56, 0x57, 0x59, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
                                         0x5f, 0x60, 0x67, 0x72, 0x72, 0x72, 0x72, 0x72, 0x74, 0x78, 0xff};
static const uint8_t i440fx_indexes[] = {0x00, 0x04, 0x05, 0x06, 0x07, 0x07, 0x08, 0x0c, 0x0d, 0x0e, 0x10, 0x4e, 0x4f,
                                         0x50, 0x51, 0x53, 0x57, 0x58, 0x59, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
                                         0x5f, 0x60, 0x71, 0x72, 0x72, 0x72, 0x72, 0x72, 0x73, 0x93, 0xff};
/*The i440BX: the registers of the host bridge (card 0), its AGP ones among
  them, and of the PCI-to-AGP bridge (card 1); a program takes a card and a
  register apart, so the list has both.*/
static const uint8_t i440bx_indexes[] = {0x00, 0x02, 0x04, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0c, 0x0d, 0x0e, 0x10, 0x11, 0x12,
                                         0x12, 0x13, 0x13, 0x18, 0x19, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x20, 0x21, 0x22,
                                         0x23, 0x24, 0x25, 0x26, 0x27, 0x34, 0x3e, 0x4e, 0x4f, 0x50, 0x51, 0x59, 0x59, 0x5a,
                                         0x5b, 0x5c, 0x5d, 0x5e, 0x5f, 0x5f, 0x60, 0x67, 0x72, 0x72, 0x72, 0x72, 0x72, 0x73,
                                         0x7a, 0xa0, 0xa3, 0xa4, 0xa7, 0xa8, 0xa9, 0xaa, 0xab, 0xb0, 0xb4, 0xb4, 0xb8, 0xb9,
                                         0xba, 0xbb, 0xff};
static const int i440bx_cards[] = {0, 1};
/*The MVP3: those of its host bridge (card 0; 61h-63h the shadow RAM and the
  SMRAM, 84h and 88h-8Bh the aperture) and of its bridge (card 1), and the
  ends of the ranges that are read-only.*/
static const uint8_t mvp3_indexes[] = {0x00, 0x03, 0x04, 0x04, 0x05, 0x06, 0x07, 0x07, 0x08, 0x0c, 0x0d, 0x0e, 0x11, 0x12, 0x12,
                                       0x13, 0x13, 0x14, 0x17, 0x18, 0x19, 0x19, 0x1a, 0x1b, 0x1c, 0x1d, 0x1e, 0x1f, 0x20, 0x21,
                                       0x22, 0x23, 0x24, 0x25, 0x26, 0x27, 0x28, 0x3d, 0x3e, 0x42, 0x43, 0x4f, 0x50, 0x61, 0x61,
                                       0x62, 0x62, 0x63, 0x63, 0x63, 0x63, 0x63, 0x64, 0x78, 0x79, 0x7d, 0x7e, 0x84, 0x84, 0x85,
                                       0x87, 0x88, 0x89, 0x8a, 0x8b, 0x8c, 0xa4, 0xa7, 0xa8, 0xac, 0xad, 0xfc, 0xfd, 0xff};
static const uint8_t i430hx_indexes[] = {0x00, 0x04, 0x05, 0x06, 0x07, 0x07, 0x08, 0x0c, 0x0d, 0x0e, 0x10, 0x4e, 0x4f,
                                         0x50, 0x51, 0x52, 0x56, 0x59, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
                                         0x5f, 0x60, 0x68, 0x72, 0x72, 0x72, 0x72, 0x72, 0x73, 0xff};
/*The PIIX and PIIX4 (card 7): the interrupt routing and the system
  management interrupt registers of function 0, the command, bus master
  address and timing registers of function 1 (IDE), and the addresses of the
  power management, trap and SMBus ports of function 3. The ports: the reset
  port, 92h and the APM ones; piix_step() goes through the others.*/
static const uint8_t piix_indexes[] = {0x00, 0x03, 0x04, 0x04, 0x04, 0x05, 0x06, 0x07, 0x08, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f, 0x20, 0x21,
                                       0x22, 0x40, 0x40, 0x41, 0x41, 0x42, 0x43, 0x43, 0x4b, 0x4c, 0x4e, 0x58, 0x59, 0x5a, 0x5b, 0x5c,
                                       0x60, 0x60, 0x61, 0x61, 0x62, 0x62, 0x63, 0x63, 0x70, 0x71, 0x72, 0x90, 0x91, 0xa0, 0xa0, 0xa2,
                                       0xa2, 0xaa, 0xaa, 0xab, 0xff};
static const uint16_t piix_data[] = {0xcf9, 0xb2, 0xb3, 0x92, 0xb2};
static const uint8_t piix_values[] = {0x00, 0x01, 0x02, 0x04, 0x06, 0x07};
static const int south_cards[] = {7};
static void piix_step(uint32_t v, uint32_t w);
/*The VT82C586B (card 7): the same of its four functions, and the ends of the
  ranges that are read-only; vt82c586b_step() goes through its ports.*/
static const uint8_t vt82c586b_indexes[] = {0x00, 0x03, 0x04, 0x04, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0c, 0x0d, 0x0e, 0x1f,
                                            0x20, 0x20, 0x21, 0x21, 0x22, 0x3b, 0x3c, 0x3d, 0x3e, 0x3f, 0x40, 0x40, 0x41, 0x41, 0x42,
                                            0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x49, 0x4a, 0x4b, 0x4c, 0x4f, 0x50, 0x51, 0x52,
                                            0x53, 0x54, 0x55, 0x55, 0x56, 0x56, 0x57, 0x57, 0x5c, 0x5d, 0x5f, 0x60, 0x61, 0x62, 0x67,
                                            0x68, 0x69, 0x6a, 0x70, 0x71, 0xbf, 0xc0, 0xc1, 0xc2, 0xff};
static const uint16_t vt82c586b_data[] = {0x92};
static void vt82c586b_step(uint32_t v, uint32_t w);
/*The SIO (card 2): what is read-only or fixed, the ends of the range that is
  not writable, the interrupt routing and the system management
  interrupt registers.*/
static const uint8_t sio_indexes[] = {0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f,
                                      0x40, 0x4b, 0x4c, 0x4d, 0x60, 0x60, 0x61, 0x61, 0x62, 0x62, 0x63, 0x63, 0x80, 0xa0, 0xa2, 0xa2,
                                      0xa2, 0xa3, 0xaa, 0xaa, 0xaa, 0xab, 0xab, 0xff};
static const uint16_t sio_data[] = {0xb2, 0xb3};
static const int sio_cards[] = {2};
/*The CMD640 (card 1): the three registers it takes, and some it does not.*/
static const uint8_t cmd640_indexes[] = {0x00, 0x03, 0x04, 0x04, 0x05, 0x06, 0x07, 0x08, 0x3c, 0x3d, 0x50, 0x51, 0x57, 0x59, 0xff};
static const int cmd640_cards[] = {1};
/*The i430LX has the same registers at the same places, and the reset port:
  a reset takes a 0 and then a 1 in bit 2.*/
static const uint16_t i430lx_data[] = {0xcf9};
static const uint8_t i430lx_values[] = {0x00, 0x02, 0x04, 0x06};
/*The SCAMP: SLTPTR, RAMMAP, EMSEN1, EMSEN2 and the shadow RAM registers, and
  the ends of the registers it has. The other ports: 92h, the EMS map
  registers (E8h, EAh, EBh), the fast A20 gate (EEh) and the fast CPU
  reset (EFh).*/
static const uint8_t scamp_indexes[] = {0x00, 0x01, 0x02, 0x02, 0x03, 0x03, 0x03, 0x03, 0x04, 0x0b, 0x0b,
                                        0x0c, 0x0c, 0x0e, 0x0f, 0x10, 0x11, 0x16, 0x17};
static const uint16_t scamp_data[] = {0xed, 0xe8, 0xea, 0xeb, 0xe8, 0xea, 0xeb, 0x92, 0xee, 0xef};
static const int scamp_mem_sizes[] = {512, 640, 1024, 1536, 2048, 3072, 4096, 5120, 6144, 8192, 12288, 16384};
/*The Acer 386SX: the shadow RAM registers, FFh, which FFh written to closes
  the registers, and those a Cyrix CPU has as its own. 14h and then 09h open
  them again.*/
static const uint8_t acer386sx_indexes[] = {0x00, 0x0a, 0x0a, 0x0a, 0x0b, 0x0b, 0x0b, 0x1f, 0x20, 0x21, 0xbf, 0xc0, 0xff};
static const uint16_t acer386sx_data[] = {0x23, 0x37f, 0x3f3, 0x3f3};
static const uint8_t acer386sx_values[] = {0x14, 0x09, 0x14, 0x09, 0x14, 0x09, 0xff, 0xff, 0x00, 0x10, 0x20, 0x30};
/*The SiS 496/497 (card 5): the shadow RAM (44h, 45h), the PCI interrupts
  (C0h-C3h), and the ends of the registers that can be written.*/
static const uint8_t sis496_indexes[] = {0x00, 0x03, 0x04, 0x05, 0x07, 0x08, 0x3f, 0x40, 0x44, 0x44, 0x44, 0x44, 0x45, 0x45,
                                         0x45, 0x45, 0x46, 0xbf, 0xc0, 0xc1, 0xc2, 0xc3, 0xc4, 0xff};
static const int sis496_cards[] = {5};
/*The Dell System 200 has no index port: A4h, with the A20 gate in bit 6, is
  taken as one, and the others are its data ports.*/
static const uint8_t dells200_indexes[] = {0x00, 0x40, 0xbf, 0xff};
static const uint16_t dells200_data[] = {0xa5, 0xab, 0xaa, 0xac};
/*The Intel boards: the timer's low byte or the switches taken as an index
  port.*/
static const uint8_t intel_batman_indexes[] = {0x00, 0x10, 0x80, 0xff};
static const uint16_t intel_batman_data[] = {0x92, 0x79, 0x73, 0x75};
static const uint8_t intel_batman_values[] = {0x00, 0x01, 0x02, 0x03, 0x04};
static const uint16_t intel_switches_data[] = {0x79, 0x78};
static const uint8_t scat_indexes[] = {0x01, 0x40, 0x41, 0x44, 0x45, 0x46, 0x48, 0x48, 0x49, 0x49, 0x4a, 0x4b, 0x4c, 0x4d,
                                       0x4d, 0x4d, 0x4e, 0x4e, 0x4e, 0x4f, 0x4f, 0x4f, 0x60, 0x61, 0x62, 0x63, 0x64, 0xff};
static const uint16_t scat_data[] = {0x23, 0x92, 0x209, 0x208, 0x20a, 0x219, 0x218, 0x21a};
static const int scat_romsets[] = {ROM_AWARD286, ROM_GW286CT};
/*The control registers through 1EDh/1EFh, the EMS map registers through
  1EEh/1ECh, and 22h/23h (AMI 386SX only).*/
static const uint8_t headland_indexes[] = {0x00, 0x00, 0x01, 0x02, 0x03, 0x04, 0x04, 0x05, 0x06, 0x06, 0x07};
static const uint16_t headland_data[] = {0x1ef, 0x1ec, 0x1ee, 0x92, 0x22, 0x23};
static const int headland_romsets[] = {ROM_TG286M, ROM_AMA932J, ROM_AMI386SX};
/*The RAM configuration the Headland reports (CR0, CR1) depends on it.*/
static const int headland_mem_sizes[] = {512, 640, 1024, 2048, 3072, 4096, 6144, 8192, 10240, 16384};
/*Unlocked, with the Plug and Play ports there and register 07h (the
  logical device) chosen.*/
static const uint16_t um8669f_prologue[] = {0x108, 0xaa, 0x108, 0xc1, 0x109, 0x80, 0x279, 0x07};

/*The amounts of RAM (KB) the programs of a chipset that looks at it run
  with, one after another.*/
static const int ram_sizes[] = {512, 640, 768, 896, 1024, 2048, 16384};

struct chipset_t;
static void run_apic_program(const struct chipset_t *chip, int seed, int on_plugin);

typedef struct chipset_t {
        const char *name;
        const char *plugin;      /*its directory in plugins/chipset*/
        const char *starts[3];   /*the chipsets the machine starts (c_chipset_start)*/
        void (*c_start)(void);   /*the same on the C code*/
        uint16_t index_port;     /*the port that takes a register's number*/
        const uint8_t *indexes;
        int index_count;
        const uint16_t *data;
        int data_count;
        int port92; /*port 92h is compared (86Box's port 92h is not part of the test), as any soft reset*/
        /*What the PC calls on each reset, after the machine starts and on a
          reset that does not start it again (pc_reset()); the C code calls
          the plugin's metapc_chipset_reset() from it. NULL: nothing.*/
        void (*reset)(void);
        int cyrix; /*the chipset tells a Cyrix CPU apart: half the programs run with one*/
        int ram_sizes; /*the chipset looks at mem_size: the programs run with each of ram_sizes[]*/
        /*Values a program writes to the data ports half the time (NULL: any).*/
        const uint8_t *values;
        int value_count;
        /*A PCI chipset: its cards (pci_add_specific()). Its programs access
          their configuration space, with indexes as the registers mostly
          written, and its data ports, if it has any.*/
        const int *pci_cards;
        int pci_card_count;
        /*Port writes each program starts with, after the machine starts:
          port, value, port, value... (NULL: none).*/
        const uint16_t *prologue;
        int prologue_count;
        /*The chipset adds a memory mapping of its own: its programs read and
          write through it.*/
        int mapping;
        /*The boards (romset) the chipset tells apart: the programs run on
          each in turn (NULL: none).*/
        const int *romsets;
        int romset_count;
        /*The chipset maps the RAM itself: its programs also read and write
          through the mappings it has on, and the RAM at the end is
          compared.*/
        int ram_mappings;
        /*The amounts of RAM (KB) to use in place of ram_sizes[] (NULL:
          ram_sizes[]).*/
        const int *mem_sizes;
        int mem_size_count;
        /*The F82C710: its programs also open its registers now and then,
          have the mouse send bytes and run the timer that polls it.*/
        int upc;
        /*The SCAMP: its programs also map EMS pages around the end of the RAM,
          where the 384 KB from A0000h may be.*/
        int scamp_ems;
        /*A Super I/O whose registers above 2Fh are those of the logical device
          in 07h, opened by the prologue: its programs also set a device up as a
          BIOS does, and all the devices' registers are read at the end.*/
        int logical_devices;
        /*The Intel boards: their programs run with each of intel_cpus[], and
          time goes by between their accesses.*/
        int intel_board;
        /*A chipset whose C code is told how the board wires it: that start of
          the C code, which also starts the plugin (in place of c_start).*/
        void (*board_start)(void);
        /*What only a PCI program of this chipset does, one access in four.*/
        void (*step)(uint32_t v, uint32_t w);
        int pci_funcs; /*how many functions are read at the end (0: 2)*/
        /*A chipset with programs of its own (the APICs).*/
        void (*program)(const struct chipset_t *chip, int seed, int on_plugin);
        const char *plugin2; /*another plugin that runs with it (NULL: none)*/
} chipset_t;

#define LEN(a) (sizeof(a) / sizeof(a[0]))
#define LIST(a) a, (int)LEN(a)

static const chipset_t chipsets[] = {
        {"opti495", "opti495", {"opti495"}, opti495_c_start, 0x22, LIST(opti495_indexes), LIST(opti495_data), 0},
        {"opti802g", "opti802g", {"opti802g"}, ref86box_opti802g_start, 0x22, LIST(opti802g_indexes), LIST(opti802g_data), 0},
        {"acc2036", "acc", {"acc2036"}, acc2036_c_start, 0xf2, LIST(acc2036_indexes), LIST(acc_data), 1},
        {"acc2168", "acc", {"acc2168"}, acc2168_c_start, 0xf2, LIST(acc2168_indexes), LIST(acc2168_data), 1},
        {"acc3221", "acc", {"acc3221"}, acc3221_c_start, 0xf2, LIST(acc3221_indexes), LIST(acc_data), 1},
        {"pb410a", "acc", {"acc2168", "acc3221"}, pb410a_c_start, 0xf2, LIST(pb410a_indexes), LIST(acc2168_data), 1},
        {"ali1429", "ali1429", {"ali1429"}, ali1429_c_start, 0x22, LIST(ali1429_indexes), LIST(ali1429_data), 0,
         ali1429_reset, 1},
        {"cs8230", "cs8230", {"cs8230"}, cs8230_c_start, 0x22, LIST(cs8230_indexes), LIST(cs8230_data), 0, NULL, 0, 1},
        {"neat", "neat", {"neat"}, neat_c_start, 0x22, LIST(neat_indexes), LIST(neat_data), 0},
        {"sl82c460", "sl82c460", {"sl82c460"}, sl82c460_c_start, 0xa8, LIST(sl82c460_indexes), LIST(sl82c460_data), 0},
        {"vl82c480", "vl82c480", {"vl82c480"}, vl82c480_c_start, 0xec, LIST(vl82c480_indexes), LIST(vl82c480_data), 1,
         .ram_mappings = 1},
        {"wd76c10", "wd76c10", {"wd76c10"}, wd76c10_c_start, 0x2072, LIST(wd76c10_indexes), LIST(wd76c10_data), 1},
        {"um8669f", "um866x", {"um8669f"}, um8669f_c_start, 0x108, LIST(um8669f_indexes), LIST(um8669f_data), 0, NULL, 0, 0,
         LIST(um8669f_values), NULL, 0, LIST(um8669f_prologue)},
        {"fdc37c669", "fdc37c669", {"fdc37c669"}, fdc37c669_c_start, 0x3f0, LIST(fdc37c669_indexes), LIST(fdc37c669_data), 0,
         NULL, 0, 0, LIST(fdc37c669_values), NULL, 0, LIST(fdc37c669_prologue)},
        {"fdc37c669_370", "fdc37c669", {"fdc37c669_370"}, fdc37c669_370_c_start, 0x370, LIST(fdc37c669_indexes),
         LIST(fdc37c669_370_data), 0, NULL, 0, 0, LIST(fdc37c669_values), NULL, 0, LIST(fdc37c669_370_prologue)},
        {"fdc37c665", "fdc37c665", {"fdc37c665"}, fdc37c665_c_start, 0x3f0, LIST(fdc37c665_indexes), LIST(fdc37c669_data), 0,
         .prologue = fdc37c665_prologue, .prologue_count = LEN(fdc37c665_prologue)},
        {"fdc37c932fr", "fdc37c932fr", {"fdc37c932fr"}, fdc37c932fr_c_start, 0x3f0, LIST(fdc37c932fr_indexes),
         LIST(fdc37c669_data), 0, .values = fdc37c932fr_values, .value_count = LEN(fdc37c932fr_values),
         .prologue = fdc37c932fr_prologue, .prologue_count = LEN(fdc37c932fr_prologue),
         .logical_devices = 1},
        {"pc87306", "pc87306", {"pc87306"}, pc87306_c_start, 0x2e, LIST(pc87306_indexes), LIST(pc87306_data), 0, NULL, 0, 0,
         LIST(pc87306_values)},
        {"pc87307", "pc87307", {"pc87307"}, pc87307_c_start, 0x2e, LIST(pc87307_indexes), LIST(pc87307_data), 0, NULL, 0, 0,
         LIST(pc87307_values)},
        {"w83877f", "w83877", {"w83877f"}, w83877f_c_start, 0x3f0, LIST(w83877_indexes), LIST(w83877f_data), 0, NULL, 0, 0,
         LIST(w83877_values), NULL, 0, LIST(w83877f_prologue)},
        {"w83877tf", "w83877", {"w83877tf"}, w83877tf_c_start, 0x251, LIST(w83877_indexes), LIST(w83877tf_data), 0, NULL, 0,
         0, LIST(w83877_values), NULL, 0, LIST(w83877tf_prologue)},
        {"w83977tf", "w83977tf", {"w83977tf"}, w83977tf_c_start, 0x3f0, LIST(w83977tf_indexes), LIST(w83977tf_data), 0, NULL,
         0, 0, LIST(w83977tf_values), NULL, 0, LIST(w83977tf_prologue)},
        {"i82091aa", "i82091aa", {"i82091aa"}, i82091aa_c_start, 0x22, LIST(i82091aa_indexes), LIST(i82091aa_data), 0},
        {"f82c710", "f82c710", {"f82c710"}, f82c710_c_start, 0x390, LIST(f82c710_indexes), LIST(f82c710_data), 0,
         .values = f82c710_values, .value_count = LEN(f82c710_values), .romsets = f82c710_romsets, .romset_count = 2, .upc = 1},
        {"um8881f", "um866x", {"um8881f"}, um8881f_c_start, 0, LIST(um8881f_indexes), NULL, 0, 0, NULL, 0, 0, NULL, 0,
         LIST(um8881f_cards)},
        {"i430fx", "i430fx", {"i430fx"}, i430fx_c_start, 0, LIST(i430fx_indexes), NULL, 0, 0, i430fx_reset, 0, 0, NULL, 0,
         LIST(i430fx_cards)},
        {"i430hx", "i430hx", {"i430hx"}, i430hx_c_start, 0, LIST(i430hx_indexes), NULL, 0, 0, i430hx_reset, 0, 0, NULL, 0,
         LIST(i430fx_cards)},
        {"i430vx", "i430vx", {"i430vx"}, i430vx_c_start, 0, LIST(i430vx_indexes), NULL, 0, 0, i430vx_reset, 0, 0, NULL, 0,
         LIST(i430fx_cards)},
        {"i440fx", "i440fx", {"i440fx"}, i440fx_c_start, 0, LIST(i440fx_indexes), NULL, 0, 0, i440fx_reset, 0, 0, NULL, 0,
         LIST(i430fx_cards)},
        {"i440bx", "i440bx", {"i440bx"}, i440bx_c_start, 0, LIST(i440bx_indexes), NULL, 0, 0, i440bx_reset, 0, 0, NULL, 0,
         LIST(i440bx_cards)},
        {"mvp3", "mvp3", {"mvp3"}, mvp3_c_start, 0, LIST(mvp3_indexes), NULL, 0, 0, NULL, 0, 0, NULL, 0, LIST(i440bx_cards)},
        {"i430lx", "i430lx", {"i430lx"}, i430lx_c_start, 0, LIST(i430fx_indexes), LIST(i430lx_data), 1,
         .values = i430lx_values, .value_count = LEN(i430lx_values), .pci_cards = i430fx_cards, .pci_card_count = 1},
        {"piix", "piix", {"piix"}, NULL, 0, LIST(piix_indexes), LIST(piix_data), 1, .values = piix_values,
         .value_count = LEN(piix_values), .pci_cards = south_cards, .pci_card_count = 1, .board_start = piix_board_start,
         .step = piix_step, .pci_funcs = 4},
        {"piix4", "piix", {"piix4"}, NULL, 0, LIST(piix_indexes), LIST(piix_data), 1, .values = piix_values,
         .value_count = LEN(piix_values), .pci_cards = south_cards, .pci_card_count = 1, .board_start = piix4_board_start,
         .step = piix_step, .pci_funcs = 4},
        {"vt82c586b", "vt82c586b", {"vt82c586b"}, NULL, 0, LIST(vt82c586b_indexes), LIST(vt82c586b_data), 1,
         .pci_cards = south_cards, .pci_card_count = 1, .board_start = vt82c586b_board_start, .step = vt82c586b_step,
         .pci_funcs = 4},
        {"sio", "sio", {"sio"}, NULL, 0, LIST(sio_indexes), LIST(sio_data), 1, .pci_cards = sio_cards, .pci_card_count = 1,
         .board_start = sio_board_start},
        {"cmd640", "cmd640", {"cmd640"}, NULL, 0, LIST(cmd640_indexes), .pci_cards = cmd640_cards, .pci_card_count = 1,
         .board_start = cmd640_board_start},
        {"compaq", "compaq", {"compaq"}, compaq_c_start, 0, NULL, 0, NULL, 0, 0, NULL, 0, 0, NULL, 0, NULL, 0, NULL, 0, 1},
        {"scamp", "scamp", {"scamp"}, scamp_c_start, 0xec, LIST(scamp_indexes), LIST(scamp_data), 1, NULL, 0, 1,
         .ram_mappings = 1, .mem_sizes = scamp_mem_sizes, .mem_size_count = LEN(scamp_mem_sizes),
         .scamp_ems = 1},
        {"acer386sx", "acer386sx", {"acer386sx"}, acer386sx_c_start, 0x22, LIST(acer386sx_indexes), LIST(acer386sx_data), 0,
         .cyrix = 1, .values = acer386sx_values, .value_count = LEN(acer386sx_values)},
        {"sis496", "sis496", {"sis496"}, sis496_c_start, 0, LIST(sis496_indexes), NULL, 0, 0, NULL, 0, 0, NULL, 0,
         LIST(sis496_cards)},
        {"dells200", "dells200", {"dells200"}, dells200_c_start, 0xa4, LIST(dells200_indexes), LIST(dells200_data), 1},
        {"intel_batman", "intel_board", {"intel_batman"}, intel_batman_c_start, 0x78, LIST(intel_batman_indexes),
         LIST(intel_batman_data), 1, .values = intel_batman_values, .value_count = LEN(intel_batman_values), .intel_board = 1},
        {"intel_endeavor", "intel_board", {"intel_endeavor"}, intel_endeavor_c_start, 0x79, LIST(intel_batman_indexes),
         LIST(intel_switches_data), 1, .intel_board = 1},
        {"intel_zappa", "intel_board", {"intel_zappa"}, intel_zappa_c_start, 0x79, LIST(intel_batman_indexes),
         LIST(intel_switches_data), 1, .intel_board = 1},
        {"scat", "scat", {"scat"}, scat_c_start, 0x22, LIST(scat_indexes), LIST(scat_data), 1, NULL, 0, 1,
         .romsets = scat_romsets, .romset_count = 2, .ram_mappings = 1},
        {"scatsx", "scat", {"scatsx"}, scatsx_c_start, 0x22, LIST(scat_indexes), LIST(scat_data), 1, NULL, 0, 1,
         .ram_mappings = 1},
        {"headland", "headland", {"headland"}, headland_c_start, 0x1ed, LIST(headland_indexes), LIST(headland_data), 1, NULL,
         1, 1, .romsets = headland_romsets, .romset_count = 3, .ram_mappings = 1, .mem_sizes = headland_mem_sizes,
         .mem_size_count = 10},
        {"apic", "apic", {"apic"}, .board_start = apics_board_start, .program = run_apic_program},
        {"ioapic", "ioapic", {"ioapic"}, .board_start = apics_board_start, .program = run_apic_program},
        {"apics", "apic", {"apic", "ioapic"}, .board_start = apics_board_start, .program = run_apic_program,
         .plugin2 = "ioapic"},
};

static const chipset_t *find_chipset(const char *name) {
        size_t c;

        for (c = 0; c < sizeof(chipsets) / sizeof(chipsets[0]); c++)
                if (!strcmp(chipsets[c].name, name))
                        return &chipsets[c];
        return NULL;
}

/* ---- Random programs ---- */

static uint32_t rng;

static uint32_t next_rand(void) {
        /*xorshift32*/
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}

/*The port writes that open the registers of the F82C710 at 390h and 391h.*/
static const uint16_t f82c710_prologue[] = {0x2fa, 0x55, 0x3fa, 0xaa, 0x3fa, 0x36, 0x3fa, 0xe4, 0x2fa, 0x1b};

/*What only a program of the F82C710 does.*/
static void upc_step(uint32_t v, uint32_t w) {
        int c;

        switch ((v >> 8) % 6) {
        case 0:
        case 1: /*open the registers, one time in eight with a wrong byte, or at 270h*/
                for (c = 0; c < (int)LEN(f82c710_prologue); c += 2) {
                        uint8_t val = f82c710_prologue[c + 1];

                        if (!(w & 7) && (int)((w >> 8) % 5) == c / 2)
                                val ^= 1 << ((w >> 16) & 7);
                        if ((w & 7) == 1 && c >= 6)
                                val = (c == 6) ? 0x9c : 0x63;
                        outb(f82c710_prologue[c], val);
                }
                break;
        case 2: /*the mouse sends up to four bytes*/
                for (c = 0; c < 4 && ((mouse_queue_end + 1) & 0xf) != mouse_queue_start; c++) {
                        mouse_queue[mouse_queue_end] = w >> (c * 8);
                        mouse_queue_end = (mouse_queue_end + 1) & 0xf;
                }
                break;
        case 3: /*turn the mouse port on at 240h, as a driver does*/
                outb(0x390, 0x0d);
                outb(0x391, 0x90);
                outb(0x241, (w & 1) ? 0x90 : 0x80);
                break;
        default: /*a millisecond goes by*/
                if (added_timer && added_timer->enabled) {
                        added_timer->enabled = 0;
                        added_timer->callback(added_timer->p);
                }
                event(EV_READ, 0x241, inb(0x241), 0);
                event(EV_READ, 0x240, inb(0x240), 0);
                event(EV_READ, 0x001, inb(0x001), 0); /*a mouse port at address 0 is off, not there*/
                break;
        }
        event(EV_READ, 0x50000000, (mouse_queue_start << 8) | mouse_queue_end, mouse_scan);
}

/*What only a program of the SCAMP does: an EMS page turned on, from the 16 KB
  before the end of the RAM to those after the 384 KB that may be moved
  there.*/
static void scamp_ems_step(uint32_t v, uint32_t w) {
        int page = (v >> 8) % 12, addr = mem_size / 16 - 1 + (w >> 8) % 26;

        outb(0xec, 0x03);
        outb(0xed, (w & 0x0f) | ((w & 0x30) ? 0x10 : 0));
        outb(0xe8, page);
        outb(0xea, addr & 0xff);
        outb(0xeb, addr >> 8);
        outb(0xec, 0x0c);
        outb(0xed, (1 << page) & 0xff);
        outb(0xec, 0x0b);
        outb(0xed, 0x80 | (1 << page) >> 8);
}

/*Time goes by on an Intel board, up to 70 ms: the timer at 78h may run out.*/
static void intel_board_step(uint32_t v) {
        tsc += (v >> 8) % ((v & 0x80) ? 70000 : 300);
        if (added_timer && added_timer->enabled && (int32_t)(added_timer->ts_integer - (uint32_t)tsc) <= 0) {
                added_timer->enabled = 0;
                added_timer->callback(added_timer->p);
        }
        event(EV_READ, 0x78, inw(0x78), 0);
        event(EV_CYCLES, cycles, 0, 0);
}

static void open_registers(const chipset_t *chip) {
        int c;

        for (c = 0; c + 1 < chip->prologue_count; c += 2)
                outb(chip->prologue[c], chip->prologue[c + 1]);
}

/*Give a logical device an address, an IRQ and its two registers of its own,
  and turn it on.*/
static void logical_device_step(const chipset_t *chip, uint32_t v, uint32_t w) {
        const uint8_t regs[][2] = {{0x07, (v >> 8) % 11}, {0x60, w}, {0x61, w >> 8}, {0x70, w >> 16},
                                   {0xf0, w >> 24}, {0xf1, v >> 16}, {0x30, 1}};
        int c;

        open_registers(chip);
        for (c = 0; c < (int)LEN(regs); c++) {
                outb(chip->index_port, regs[c][0]);
                outb(chip->data[0], regs[c][1]);
        }
}

/*Every register of every logical device but AAh, which closes them.*/
static void read_logical_devices(const chipset_t *chip) {
        int dev, c;

        open_registers(chip);
        for (dev = 0; dev < 16; dev++) {
                outb(chip->index_port, 0x07);
                outb(chip->data[0], dev);
                for (c = 0; c < 0x100; c++) {
                        if (c == 0xaa)
                                continue;
                        outb(chip->index_port, c);
                        event(EV_READ, chip->data[0] | (c << 16) | (dev << 24), inb(chip->data[0]), 0);
                }
        }
}

/*What a machine start does before the chipset's: every port handler and
  mapping is taken out.*/
static void chipset_ports_clear(void) {
        io_init();
        added_count = 0; /*mem_init()*/
        timer_count = 0; /*timer_reset()*/
        ram_low_handled = 0;
        ram_low_mapping.enable = 1;
        ram_low_mapping.base = 0;
        ram_low_mapping.size = 0xa0000;
        ram_low_mapping.p = NULL;
        smram_enable = smram_disable = NULL; /*mem_init()*/
        memset(pci_read_fn, 0, sizeof(pci_read_fn));
        memset(pci_write_fn, 0, sizeof(pci_write_fn));
        memset(pci_priv_fn, 0, sizeof(pci_priv_fn));
}

/*Start the chipset as a machine start does.*/
static void start(const chipset_t *chip, int on_plugin) {
        int c;

        chipset_ports_clear();
        if (chip->board_start) {
                c_chipset_enabled = on_plugin;
                chip->board_start();
                for (c = 0; on_plugin && c < 3 && chip->starts[c]; c++) {
                        if (!c_chipset_reset(chip->starts[c])) {
                                fprintf(stdout, "the C plugin did not set %s up (run with -v to see why)\n", chip->starts[c]);
                                exit(1);
                        }
                }
        } else if (on_plugin) {
                c_chipset_enabled = 1;
                for (c = 0; c < 3 && chip->starts[c]; c++) {
                        if (!c_chipset_start(chip->starts[c])) {
                                fprintf(stdout, "the C plugin did not set %s up (run with -v to see why)\n", chip->starts[c]);
                                exit(1);
                        }
                }
        } else
                chip->c_start();
        if (chip->upc)
                upc_set_mouse(mouse_standin, mouse_queue); /*mouse_ps2_init(), after the board's devices*/
        if (chip->reset)
                chip->reset(); /*pc_reset(), after the machine's own start*/
}

/*A read or write through one of the mappings a chipset that maps the RAM
  itself has on, at a random address. Words and longs go to the byte handler
  if there is none for them, as mem.c does.*/
static void mapping_access(uint32_t v, uint32_t w) {
        mem_mapping_t *on[MAX_ADDED + 1];
        mem_mapping_t *m;
        int c, count = 0;
        uint32_t addr;

        for (c = 0; c < added_count; c++)
                if (added[c]->enable && added[c]->size)
                        on[count++] = added[c];
        if (ram_low_handled && ram_low_mapping.enable)
                on[count++] = &ram_low_mapping;
        if (!count)
                return;
        m = on[v % count];
        addr = m->base + (w % m->size);
        if (!m->read_w) {
                for (c = 0; c < (1 << (((v >> 16) % 6) % 3)); c++) {
                        if ((v >> 16) % 6 < 3)
                                event(EV_READ, addr + c, m->read_b(addr + c, m->p), 1);
                        else
                                m->write_b(addr + c, v >> (c * 8), m->p);
                }
                return;
        }
        switch ((v >> 16) % 6) {
        case 0:
                event(EV_READ, addr, m->read_b(addr, m->p), 1);
                break;
        case 1:
                event(EV_READ, addr, m->read_w(addr, m->p), 2);
                break;
        case 2:
                event(EV_READ, addr, m->read_l(addr, m->p), 4);
                break;
        case 3:
                m->write_b(addr, v >> 8, m->p);
                break;
        case 4:
                m->write_w(addr, v >> 8, m->p);
                break;
        default:
                m->write_l(addr, v ^ w, m->p);
                break;
        }
}

/*The RAM filled from the seed, and compared at the end 64 KB at a time: at
  least the first MB, as the mapping of the low RAM may go past 512 KB.*/
static uint32_t compared_ram(void) { return (mem_size < 1024 ? 1024 : mem_size) << 10; }
static void fill_ram(uint32_t bytes) {
        uint32_t c;

        for (c = 0; c < bytes; c += 4) {
                uint32_t v = next_rand();
                memcpy(&ram[c], &v, 4);
        }
}
static void sum_ram(uint32_t bytes, uint32_t step) {
        uint32_t c;

        for (c = 0; c < bytes; c += step) {
                uint32_t sum = 0, d;

                for (d = 0; d < step; d += 4) {
                        uint32_t v;

                        memcpy(&v, &ram[c + d], 4);
                        sum = sum * 31 + v;
                }
                event(EV_READ, 0x40000000 | c, sum, 0);
        }
}

static void run_program(const chipset_t *chip, int seed, int on_plugin) {
        int c;

        recording = on_plugin;
        event_count[recording] = 0;
        port92_events = chip->port92;
        mem_a20_alt = 0;
        mem_a20_key = (seed & 2) ? 2 : 0;
        cpu_waitstates = (seed & 4) ? 2 : 1;
        cpu_iscyrix = chip->cyrix && (seed & 1);
        mem_size = chip->ram_sizes ? ram_sizes[seed % (int)(sizeof(ram_sizes) / sizeof(ram_sizes[0]))] : 4096;
        if (chip->mem_sizes)
                mem_size = chip->mem_sizes[seed % chip->mem_size_count];
        if (chip->romsets)
                romset = chip->romsets[(seed / 8) % chip->romset_count];
        rng = 0x9e3779b9u ^ (uint32_t)(seed * 2654435761u);
        if (!rng)
                rng = 1;
        if (chip->ram_mappings)
                fill_ram(compared_ram());
        serial_irq = (seed & 1) ? 3 : 4;
        mouse_queue_start = mouse_queue_end = mouse_scan = 0;
        added_timer = NULL;
        if (chip->intel_board) {
                cpu = seed % (int)LEN(intel_cpus);
                cpu_s = &intel_cpus[cpu];
                tsc = 1000;
                cycles = 0;
        }
        fdd_swap = seed & 1; /*as the machine before left it*/
        start(chip, on_plugin);
        event(EV_FDD_SWAP, fdd_swap, 0, 0);
        open_registers(chip);
        for (c = 0; c < 400; c++) {
                uint32_t r = next_rand() % 100, v = next_rand();
                int swap = fdd_swap;
                uint16_t port = chip->data[(v >> 12) % 4 ? 0 : (v >> 14) % chip->data_count];

                if (chip->ram_mappings && (v >> 28) < 6) {
                        mapping_access(v, next_rand());
                } else if (chip->upc && (v >> 28) < 4) {
                        upc_step(v, next_rand());
                } else if (chip->scamp_ems && (v >> 28) == 6) {
                        scamp_ems_step(v, next_rand());
                } else if (chip->intel_board && (v >> 28) < 3) {
                        intel_board_step(next_rand());
                } else if (chip->logical_devices && (v >> 28) < 2) {
                        logical_device_step(chip, v, next_rand());
                } else if (r < 30) {
                        outb(chip->index_port, (v & 0x300) ? chip->indexes[(v & 0xff) % chip->index_count] : (v & 0xff));
                } else if (r < 60) {
                        outb(port, (chip->values && (v & 0x800)) ? chip->values[(v >> 16) % chip->value_count] : (v & 0xff));
                } else if (r < 80) {
                        event(EV_READ, port, inb(port), 0);
                } else if (r < 85) {
                        event(EV_READ, chip->index_port, inb(chip->index_port), 0);
                } else if (r < 90) {
                        /*ports next to the chipset's*/
                        port = (chip->index_port & ~7) + (v & 7);
                        event(EV_READ, port, inb(port), 0);
                        outb(port, (v >> 8) & 0xff);
                } else if (r < 95) {
                        /*word accesses go to the byte handlers*/
                        port = (v & 1) ? chip->index_port : port;
                        if (v & 2)
                                event(EV_READ, port | 0x10000, inw(port), 0);
                        else
                                outw(port, (v >> 8) & 0xffff);
                } else if (r < 99 || (v & 3)) {
                        outl(chip->index_port, v);
                        event(EV_READ, chip->index_port | 0x20000, inl(chip->index_port), 0);
                } else if (chip->reset && (v & 4)) {
                        chip->reset(); /*a reset of the PC that does not start the machine again*/
                } else {
                        start(chip, on_plugin); /*a reset (one in 400 accesses: it clears all 65536 ports)*/
                }
                if (fdd_swap != swap)
                        event(EV_FDD_SWAP, fdd_swap, 0, 0);
        }
        if (chip->upc)
                upc_step(0, 2); /*open*/
        if (chip->logical_devices)
                read_logical_devices(chip);
        /*the state at the end: every register, through every data port*/
        for (c = 0; c < 0x100; c++) {
                int d;

                for (d = 0; d < chip->data_count; d++) {
                        outb(chip->index_port, c);
                        event(EV_READ, chip->data[d] | (c << 16), inb(chip->data[d]), 0);
                }
        }
        if (chip->ram_mappings)
                sum_ram(compared_ram(), 0x10000);
}

/*A program of a PCI chipset: reads and writes of its cards' configuration
  space, and resets now and then.*/
static uint8_t pci_read(int card, int func, int addr) {
        return pci_read_fn[card] ? pci_read_fn[card](func, addr, pci_priv_fn[card]) : 0xff;
}

static void pci_write(int card, int func, int addr, uint8_t val) {
        if (pci_write_fn[card])
                pci_write_fn[card](func, addr, val, pci_priv_fn[card]);
}

/*A transfer of an IDE drive of up to 4 KB through the bus master of a south
  bridge (function 1 of its card, whose registers 20h-21h have its address),
  a sector at a time, to or from one or two pieces of the RAM, and all of the
  bus master's registers.*/
#define PRD_TABLE 0x1000
#define DMA_BUFFER 0x10000
static void bus_master_step(int card, uint32_t v, uint32_t w) {
        uint8_t sector[512];
        uint32_t prd[4], sum = 0;
        int channel = v & 1, to_ram = (v >> 1) & 1, sectors = 1 + ((v >> 2) & 7), size = sectors * 512;
        int first = 2 * (1 + (w >> 8) % (size / 2)), split = first < size;
        uint16_t base = 0xf000 | ((v >> 1) & 0x30), port = base + channel * 8;
        int c, d;

        pci_write(card, 1, 0x20, base & 0xff);
        pci_write(card, 1, 0x21, base >> 8);
        pci_write(card, 1, 0x04, 0x05);
        for (c = 0; c < size; c++)
                ram[DMA_BUFFER + c] = to_ram ? 0 : (uint8_t)(w + c * 7);
        prd[0] = DMA_BUFFER;
        prd[1] = first | (split ? 0 : 0x80000000u);
        prd[2] = DMA_BUFFER + first;
        prd[3] = (size - first) | 0x80000000u;
        memcpy(&ram[PRD_TABLE], prd, sizeof(prd));
        outb(port, 0);
        outb(port + 2, 6);
        for (c = 0; c < 4; c++)
                outb(port + 4 + c, PRD_TABLE >> (c * 8));
        outb(port, (to_ram ? 8 : 0) | 1);
        for (c = 0; c <= sectors; c++) { /*one more than there are: refused*/
                int refused;

                for (d = 0; d < 512; d++)
                        sector[d] = to_ram ? (uint8_t)(w + c * 13 + d) : 0;
                refused = (to_ram ? bus_master_read_data : bus_master_write_data)(channel, sector, 512, bus_master_p);
                for (d = 0; d < 512; d++)
                        sum = sum * 31 + sector[d];
                event(EV_READ, 0x60000000 | c, refused, sum);
                event(EV_READ, port + 2, inb(port + 2), 0);
        }
        bus_master_set_irq(channel, bus_master_p);
        for (c = 0; c < 16; c++)
                event(EV_READ, base + c, inb(base + c), 0);
        for (c = 0, sum = 0; c < size; c++)
                sum = sum * 31 + ram[DMA_BUFFER + c];
        event(EV_READ, 0x60001000, sum, 0);
        outb(port, 0);
        outb(port + 2, w & 0x66);
        event(EV_READ, port + 2, inb(port + 2), 0);
}

/*Not where the steps below have other ports, whose writes would start it on
  any address.*/
static void bus_master_away(int card) {
        if ((pci_read(card, 1, 0x21) & 0xf0) == 0x40)
                pci_write(card, 1, 0x21, 0xf0);
}

/*What only a program of the PIIX and PIIX4 does; the PIIX has no function 3,
  and nothing at its ports.*/
static void piix_step(uint32_t v, uint32_t w) {
        uint16_t port;
        int c;

        tsc += w >> 8;
        bus_master_away(7);
        switch ((v >> 8) % 8) {
        case 0:
                bus_master_step(7, v >> 12, w);
                break;
        case 1: /*the power management and SMBus ports, and the port that is trapped, moved*/
                pci_write(7, 3, 0x40, w);
                pci_write(7, 3, 0x41, 0x40);
                pci_write(7, 3, 0x90, (w >> 16) & 0x3f);
                pci_write(7, 3, 0x91, 0x42);
                pci_write(7, 3, 0x70, w >> 10);
                pci_write(7, 3, 0x71, 0x44);
                pci_write(7, 3, 0x72, w >> 24);
                pci_write(7, 3, 0x04, (w & 7) != 0);
                break;
        case 2: /*system management interrupts of the APM port on or off*/
                pci_write(7, 3, 0x5b, w);
                pci_write(7, 0, 0xa0, w >> 8);
                pci_write(7, 0, 0xa2, w >> 16);
                outb(0xb2, w >> 24);
                event(EV_READ, 0xaa, pci_read(7, 0, 0xaa), 0);
                break;
        case 3: /*the trapped port, and its status*/
                port = pci_read(7, 3, 0x70) | (pci_read(7, 3, 0x71) << 8);
                if ((port & 0xff00) != 0x4400)
                        break;
                port += (w >> 8) & 0x1f;
                if (w & 1)
                        outb(port, w >> 16);
                else
                        event(EV_READ, port, inb(port), 0);
                break;
        case 4: /*all of the power management and SMBus ports, on; the timer is at 08h*/
                pci_write(7, 3, 0x40, 0x00);
                pci_write(7, 3, 0x41, 0x40);
                pci_write(7, 3, 0x90, 0x00);
                pci_write(7, 3, 0x91, 0x42);
                pci_write(7, 3, 0x04, 0x01);
                if ((w & 3) == 0)
                        outb(0x4005, (w & 4) ? 0x20 : 0x24); /*off, and not (another state)*/
                for (port = 0; port < 0x40; port++)
                        event(EV_READ, 0x4000 | port, inb(0x4000 | port), 0);
                for (port = 0; port < 0x10; port++)
                        event(EV_READ, 0x4200 | port, inb(0x4200 | port), 0);
                break;
        case 5: /*the trapped port with its interrupt on (device control bit 25), and its status*/
                outb(0x402f, w);
                pci_write(7, 3, 0x70, w >> 8);
                pci_write(7, 3, 0x71, 0x44);
                pci_write(7, 3, 0x72, 0x10 | (w >> 16));
                port = 0x4400 | ((w >> 8) & 0xff);
                if (w & 1)
                        outb(port, v);
                else
                        event(EV_READ, port, inb(port), 0);
                event(EV_READ, 0x401f, inb(0x401f), 0);
                break;
        default: /*eight power management ports, or SMBus ones, at one of the places above*/
                for (c = 0; c < 8; c++, w = next_rand()) {
                        if ((w & 0x30) == 0x30)
                                port = 0x4200 | ((w >> 4) & 0x30) | ((w >> 12) & 0x0f);
                        else
                                port = 0x4000 | ((w & 0x40) ? (w >> 4) & 0xc0 : 0) | ((w >> 12) & 0x3f);
                        if (w & 1)
                                event(EV_READ, port, inb(port), 0);
                        else
                                outb(port, w >> 24);
                }
                break;
        }
}

/*What only a program of the VT82C586B does.*/
static void vt82c586b_step(uint32_t v, uint32_t w) {
        uint16_t port;
        int c;

        tsc += w >> 4;
        bus_master_away(7);
        switch ((v >> 8) % 8) {
        case 0:
                bus_master_step(7, v >> 12, w);
                break;
        case 1: /*the power management ports on or off, their page, and the timer's size*/
                pci_write(7, 3, 0x41, w);
                pci_write(7, 3, 0x49, 0x40 | ((w >> 8) & 1));
                break;
        case 2: /*all of them, on*/
                pci_write(7, 3, 0x49, 0x40);
                pci_write(7, 3, 0x41, 0x80 | w);
                if ((w & 0x300) == 0)
                        outb(0x4005, (w & 0x400) ? 0x20 : 0x24); /*off, and not (another state)*/
                for (port = 0x4000; port < 0x4040; port++)
                        event(EV_READ, port, inb(port), 0);
                break;
        case 3: /*the USB ports*/
                pci_write(7, 2, 0x20, w & 0x2f);
                pci_write(7, 2, 0x21, 0x43);
                pci_write(7, 2, 0x04, w >> 8);
                outb(0x4310 | (w & 0x2f), w >> 16);
                for (port = 0x4300; port < 0x4340; port++)
                        event(EV_READ, port, inb(port), 0);
                break;
        default: /*eight power management ports, half the time the global ones with the command that interrupts*/
                for (c = 0; c < 8; c++, w = next_rand()) {
                        port = 0x4000 | ((w & 2) ? 0x28 | ((w >> 12) & 0x07) : (w >> 12) & 0x3f);
                        if (w & 1)
                                event(EV_READ, port, inb(port), 0);
                        else
                                outb(port, w >> 24);
                }
                break;
        }
}

static void run_pci_program(const chipset_t *chip, int seed, int on_plugin) {
        int c;

        recording = on_plugin;
        event_count[recording] = 0;
        port92_events = chip->port92;
        mem_a20_alt = 0;
        cpu_iscyrix = 0;
        cpu_cur_status = 0;
        tsc = 0;
        mem_size = 4096;
        rng = 0x9e3779b9u ^ (uint32_t)(seed * 2654435761u);
        if (!rng)
                rng = 1;
        start(chip, on_plugin);
        for (c = 0; c < 400; c++) {
                uint32_t r = next_rand() % 100, v = next_rand();
                int card = chip->pci_cards[(v >> 20) % chip->pci_card_count];
                int func = (v & 0x10000000) ? (int)((v >> 29) & 7) : 0;
                int addr = (v & 0x300) ? chip->indexes[(v & 0xff) % chip->index_count] : (int)(v & 0xff);
                uint8_t val = (v >> 10) & 0xff;

                if (chip->step && (v >> 28) >= 12) {
                        chip->step(v, next_rand());
                } else if (chip->data_count && (v >> 28) < 3) {
                        uint32_t w = next_rand();
                        uint16_t port = chip->data[(w >> 16) % chip->data_count];

                        if (w & 3)
                                outb(port, (chip->values && (w & 4)) ? chip->values[(w >> 4) % chip->value_count] : ((w >> 4) & 0xff));
                        else
                                event(EV_READ, port, inb(port), 0);
                } else if (r < 55) {
                        if (pci_write_fn[card])
                                pci_write_fn[card](func, addr, val, pci_priv_fn[card]);
                } else if (r < 95) {
                        event(EV_READ, (card << 16) | (func << 8) | addr, pci_read(card, func, addr), 0);
                } else if (r < 97 && smram_enable && smram_disable) {
                        /*the CPU enters or leaves System Management Mode, which some
                          chipsets look at (MVP3)*/
                        if (v & 8) {
                                smram_enable();
                                cpu_cur_status |= CPU_STATUS_SMM;
                        } else {
                                cpu_cur_status &= ~CPU_STATUS_SMM;
                                smram_disable();
                        }
                } else if (r < 99 || (v & 3)) {
                        /*the same register written twice*/
                        if (pci_write_fn[card]) {
                                pci_write_fn[card](func, addr, val, pci_priv_fn[card]);
                                pci_write_fn[card](func, addr, val ^ 0xff, pci_priv_fn[card]);
                        }
                } else if (chip->reset && (v & 4)) {
                        chip->reset();
                } else {
                        start(chip, on_plugin);
                }
        }
        /*the state at the end: every register of every card's functions*/
        for (c = 0; c < chip->pci_card_count; c++) {
                int func, addr;

                for (func = 0; func < (chip->pci_funcs ? chip->pci_funcs : 2); func++)
                        for (addr = 0; addr < 0x100; addr++)
                                event(EV_READ, (chip->pci_cards[c] << 16) | (func << 8) | addr,
                                      pci_read(chip->pci_cards[c], func, addr), 0);
        }
}

/*A program of a chipset with a memory mapping of its own: byte, word and
  long reads and writes through it, from random logical addresses, over RAM
  filled from the seed; the RAM at the end is compared too.*/
static void run_mapping_program(const chipset_t *chip, int seed, int on_plugin) {
        int c;

        recording = on_plugin;
        event_count[recording] = 0;
        port92_events = chip->port92;
        mem_a20_alt = 0;
        cpu_iscyrix = 0;
        mem_size = 4096;
        rng = 0x9e3779b9u ^ (uint32_t)(seed * 2654435761u);
        if (!rng)
                rng = 1;
        for (c = 0; c < RAM_STANDIN; c += 4) {
                uint32_t v = next_rand();
                memcpy(&ram[c], &v, 4);
        }
        added_mapping = NULL;
        start(chip, on_plugin);
        if (!added_mapping) {
                event(EV_READ, 0xffffffff, 0, 0); /*no mapping*/
                return;
        }
        for (c = 0; c < 400; c++) {
                uint32_t r = next_rand() % 100, v = next_rand(), w = next_rand();
                mem_mapping_t *m = added_mapping;
                uint32_t addr = m->base + (v % m->size);

                if (addr > m->base + m->size - 4 && (r % 3))
                        addr = m->base + m->size - 4;
                mem_logical_addr = w;
                if (r < 15)
                        event(EV_READ, addr, m->read_b(addr, m->p), 1);
                else if (r < 30)
                        event(EV_READ, addr, m->read_w(addr, m->p), 2);
                else if (r < 45)
                        event(EV_READ, addr, m->read_l(addr, m->p), 4);
                else if (r < 65)
                        m->write_b(addr, w >> 8, m->p);
                else if (r < 80)
                        m->write_w(addr, w >> 8, m->p);
                else if (r < 99 || (v & 3))
                        m->write_l(addr, w ^ v, m->p);
                else
                        start(chip, on_plugin); /*a reset*/
        }
        /*the RAM at the end, 4 KB at a time*/
        for (c = 0; c < RAM_STANDIN; c += 4096) {
                uint32_t sum = 0;
                int d;

                for (d = 0; d < 4096; d++)
                        sum = sum * 31 + ram[c + d];
                event(EV_READ, 0x40000000 | c, sum, 0);
        }
}

/* ---- The local APICs and the I/O APIC ---- */

/*Registers of a local APIC, those with more to them more often.*/
static const uint16_t apic_regs[] = {0x020, 0x030, 0x080, 0x080, 0x080, 0x090, 0x0a0, 0x0b0, 0x0b0, 0x0b0, 0x0b0, 0x0b0,
                                     0x0d0, 0x0e0, 0x0f0, 0x0f0, 0x100, 0x120, 0x170, 0x180, 0x1a0, 0x1f0, 0x200, 0x220,
                                     0x270, 0x280, 0x280, 0x300, 0x300, 0x300, 0x300, 0x300, 0x300, 0x310, 0x310, 0x320,
                                     0x320, 0x340, 0x350, 0x360, 0x370, 0x380, 0x380, 0x380, 0x390, 0x390, 0x3e0, 0x3f0};
static const uint8_t ioapic_regs[] = {0x00, 0x01, 0x02, 0x03, 0x0f, 0x40, 0xff};
static const int apic_modes[] = {APIC_DM_FIXED, APIC_DM_FIXED, APIC_DM_FIXED, APIC_DM_FIXED, APIC_DM_LOWEST, APIC_DM_LOWEST,
                                 APIC_DM_SMI, 3, APIC_DM_NMI, APIC_DM_INIT, APIC_DM_STARTUP, APIC_DM_EXTINT};
static const uint8_t apic_dests[] = {0x00, 0x01, 0x02, 0x03, 0x0f, 0xff, 0x11, 0x12, 0xf1};
static const int bus_speeds[] = {0, 33333333, 50000000, 60000000, 66666666};

/*A value a system would write to a register (any, one time in eight).*/
static uint32_t apic_value(uint32_t reg, uint32_t v, uint32_t w) {
        /*often one of three, sent again as an edge and as a level*/
        uint32_t vector = (v & 0x800) ? 0x31 + (w % 3) * 0x40 : (v & 0x700) ? 0x10 + (w % 0xf0) : w % 0x20;
        uint32_t mode = apic_modes[(w >> 8) % LEN(apic_modes)] << 8;

        if (!(v & 7))
                return w;
        switch (reg) {
        case 0x020:
                return (w & 1) << 24;
        case 0x080:
                return (v & 8) ? (w & 0xf0) : (w & 0xcf) | 0x30; /*the class of the three*/
        case 0x0d0:
                return apic_dests[w % LEN(apic_dests)] << 24;
        case 0x0e0:
                return (v & 0x18) ? 0xffffffff : 0x0fffffff;
        case 0x0f0:
                return ((v & 0x78) ? 0x100 : 0) | vector;
        case 0x300:
                return vector | mode | (w & 0xc800) | ((w >> 4) & 0xc0000);
        case 0x310:
                return apic_dests[w % LEN(apic_dests)] << 24;
        case 0x320:
                return vector | ((v & 0x18) ? 0 : 0x10000) | ((v & 0x20) ? 0x20000 : 0);
        case 0x350:
        case 0x360:
        case 0x370:
                return vector | mode | ((v & 0x18) ? 0 : 0x10000);
        case 0x380:
                return w % ((v & 0x18) ? 5000 : 0x40000000);
        case 0x3e0:
                return w & 0xb;
        }
        return w;
}

static mem_mapping_t *mapping_at(uint32_t base) {
        int c;

        for (c = 0; c < added_count; c++)
                if (added[c]->enable && added[c]->base == base)
                        return added[c];
        fprintf(stdout, "nothing is mapped at %08X\n", base);
        exit(1);
}
static void mapping_read(mem_mapping_t *m, uint32_t addr, int size) {
        event(EV_READ, addr, size == 1 ? m->read_b(addr, m->p) : size == 2 ? m->read_w(addr, m->p) : m->read_l(addr, m->p), size);
}
static void mapping_write(mem_mapping_t *m, uint32_t addr, uint32_t val, int size) {
        if (size == 1)
                m->write_b(addr, val, m->p);
        else if (size == 2)
                m->write_w(addr, val, m->p);
        else
                m->write_l(addr, val, m->p);
}

/*The timers that are due fire, as timer_process() does between the CPUs' periods: on the first
  CPU's thread.*/
static void apic_timers(void) {
        cpu_ctx_t *cur = cpu_cur;
        int c;

        cpu_cur_set(&cpu_ctxs[0]);
        for (c = 0; c < timer_count; c++) {
                if (timers[c]->enabled && (int32_t)(timers[c]->ts_integer - (uint32_t)tsc) <= 0) {
                        timers[c]->enabled = 0;
                        event(EV_TIMER, c, 0, 0xffffffff);
                        timers[c]->callback(timers[c]->p);
                }
        }
        cpu_cur_set(cur);
}

/*Both CPUs' time goes on, the second one's not quite with the first's.*/
static void apic_time(uint64_t by, uint32_t skew) {
        cpu_ctx_t *cur = cpu_cur;
        uint64_t now;

        cpu_cur_set(&cpu_ctxs[0]);
        now = tsc += by;
        cpu_cur_set(&cpu_ctxs[1]);
        tsc = now + (skew % 3000);
        cpu_cur_set(cur);
}

/*cpu_apic_waiting[]: zero, a CPU does not ask its APIC while the board's pins are quiet, so it must be
  set whenever the APIC has something of its own; and only then, or the CPU asks for nothing.*/
static void check_apic_waiting(int on_plugin) {
        cpu_ctx_t *cur = cpu_cur;
        int c, reg;

        for (c = 0; c < apic_cpu_count; c++) {
                int pic_was = pic_intpending, nmi_was = nmi, something;

                pic_intpending = nmi = 0;
                cpu_cur_set(&cpu_ctxs[c]);
                something = cpu_apic_nmi_pending();
                if (cpu_apic_irq_pending() && !something)
                        something = 1;
                for (reg = 0x200; reg < 0x280; reg += 0x10)
                        something |= apic_read_reg(c, reg) != 0;
                pic_intpending = pic_was;
                nmi = nmi_was;
                if (!cpu_apic_waiting[c] != !something) {
                        fprintf(stdout, "%s: CPU %d's APIC %s something for it, and cpu_apic_waiting[] says %d\n",
                                on_plugin ? "plugin" : "C code", c, something ? "has" : "does not have", cpu_apic_waiting[c]);
                        exit(1);
                }
        }
        cpu_cur_set(cur);
}

/*A program of the APICs: the two CPUs in turn reach the registers of their local APIC, those of
  the I/O APIC, and take what waits for them; the I/O APIC's inputs, the 8259 and the NMI line
  change; time goes by, and the APICs' timers fire.*/
static void run_apic_program(const chipset_t *chip, int seed, int on_plugin) {
        int bus_speed = cpu_busspeed;
        int c, n;

        recording = on_plugin;
        event_count[recording] = 0;
        port92_events = 0;
        mem_size = 4096;
        rng = 0x9e3779b9u ^ (uint32_t)(seed * 2654435761u);
        if (!rng)
                rng = 1;
        cpu_cur_set(&cpu_ctxs[0]);
        tsc = 0;
        apic_time((uint64_t)next_rand() << (seed % 8), next_rand());
        pic_intpending = nmi = nmi_auto_clear = 0;
        nmi_mask = 1;
        smp_concurrent = 0;
        apic_cpu_count = (seed % 8) ? 2 : 1;
        cpu_apic_version = (seed & 16) ? 0x00040011 : 0x00030011; /*a Pentium Pro's, a Pentium's*/
        cpu_apic_off[0] = cpu_apic_off[1] = 0;
        cpu_busspeed = bus_speeds[seed % LEN(bus_speeds)];
        start(chip, on_plugin);
        for (c = 0; (seed & 3) && c < 2; c++) {
                /*both APICs on, as a system has them*/
                apic_write_reg(c, 0x0f0, 0x1ff);
                apic_write_reg(c, 0x0d0, 0x01000000 << c);
        }
        for (n = 0; n < 600; n++) {
                uint32_t r = next_rand() % 100, v = next_rand(), w = next_rand();
                int size = (v & 0x7000) ? 4 : (v & 0x8000) ? 2 : 1;

                cpu_cur_set(&cpu_ctxs[apic_cpu_count == 2 ? (v >> 31) : 0]);
                smp_concurrent = (v >> 30) & 1;
                if (r < 40) {
                        uint32_t reg = apic_regs[(v >> 16) % LEN(apic_regs)];
                        uint32_t addr = APIC_BASE + reg + ((size == 4) ? 0 : (w >> 28) & 3 & ~(size - 1));

                        if (!(v & 0xf00))
                                addr += 4 * (w & 3); /*between the registers*/
                        if (v & 0x100000)
                                mapping_write(mapping_at(APIC_BASE), addr, apic_value(reg, v, w), size);
                        else
                                mapping_read(mapping_at(APIC_BASE), addr, size);
                } else if (r < 55) {
                        mem_mapping_t *m = mapping_at(IOAPIC_BASE);
                        uint8_t reg = (v & 0xf0000) ? 0x10 + (v >> 20) % (2 * IOAPIC_PINS) : ioapic_regs[(v >> 20) % LEN(ioapic_regs)];

                        mapping_write(m, IOAPIC_BASE, reg, size);
                        mapping_read(m, IOAPIC_BASE, size);
                        if (w & 0x40000000) {
                                uint32_t val = (reg & 1) ? apic_value(0x310, v, w)
                                                         : apic_value(0x300, v, w) & ~((v & 0x18) ? 0x10000 : 0);

                                mapping_write(m, IOAPIC_BASE + 0x10, val, (v & 0x80) ? 4 : size);
                        }
                        mapping_read(m, IOAPIC_BASE + ((v & 0x60) ? 0x10 : w & 0xfc), size);
                } else if (r < 70) {
                        /*(a pin out of range too, now and then)*/
                        ioapic_set_pin((v & 0xf00) ? (int)((v >> 16) % IOAPIC_PINS) : (int)(w % 40) - 8, (int)((v >> 4) % 3));
                } else if (r < 85) {
                        /*the CPU takes an interrupt, an NMI*/
                        int irq = cpu_irq_pending(), waiting = cpu_nmi_pending();

                        event(EV_APIC, irq, waiting, 0);
                        if (irq || !(v & 0xf0))
                                event(EV_APIC, cpu_irq_ack(), 1, 0);
                        if (waiting || !(v & 0xf00))
                                cpu_nmi_ack();
                } else if (r < 89) {
                        pic_intpending = v & 1;
                        if (v & 2)
                                nmi = (v >> 2) & 1;
                        nmi_auto_clear = nmi && (v & 8);
                        nmi_mask = (v & 0x30) ? 1 : 0;
                } else if (r < 97) {
                        smp_concurrent = 0;
                        apic_time((v & 0xf00) ? w % 20000 : w, v >> 8);
                        apic_timers();
                } else if (r < 98) {
                        event(EV_APIC, apic_match(w, (v >> 4) & 1), 2, 0);
                        apic_bus_message(w, (v >> 4) & 1, apic_modes[(w >> 8) % LEN(apic_modes)], w >> 16, (v >> 5) & 1, -1);
                } else if (r < 99) {
                        int cpu = (int)(v % 5) - 1;

                        cpu_apic_off[(v >> 20) & 1] = !(v & 0xe0000); /*some off now and then*/
                        apic_reset_cpu(cpu);
                        event(EV_APIC, apic_read_reg(cpu, 0x0f0), 3, 0);
                        apic_write_reg(cpu, 0x0f0, 0x1ff);
                        if (w & 1)
                                ioapic_reset();
                } else if (!(v & 0x300)) {
                        smp_concurrent = 0;
                        start(chip, on_plugin);
                }
                event(EV_APIC, apic_cpu_wakeup(0, 1) | apic_cpu_wakeup(1, 1) << 1 | apic_cpu_wakeup(0, 0) << 2 |
                                       apic_cpu_wakeup(1, 0) << 3 | apic_cpu_wakeup((int)(v % 7) - 3, 1) << 4,
                      apic_extint_cpus, 4);
                check_apic_waiting(on_plugin);
                if (io_lock_depth) {
                        fprintf(stdout, "the I/O lock is still held\n");
                        exit(1);
                }
        }
        /*the state at the end*/
        smp_concurrent = 0;
        for (c = 0; c < 2; c++)
                for (n = 0; n < 0x400; n += 0x10)
                        event(EV_READ, (c << 16) | n, apic_read_reg(c, n), 4);
        for (n = 0; n < 0x44; n++)
                event(EV_READ, 0x20000 | n, ioapic_read_reg(n), 4);
        /*the machine stops*/
        cpu_cur_set(&cpu_ctxs[0]);
        apic_close();
        ioapic_close();
        event(EV_APIC, cpu_apic_active, apic_extint_cpus, apic_match(0xff, 0));
        if (!cpu_apic_waiting[0] || !cpu_apic_waiting[1]) {
                fprintf(stdout, "an APIC that does not know cpu_apic_waiting[] would not be asked\n");
                exit(1);
        }
        cpu_busspeed = bus_speed;
}

static void print_event(const char *who, event_t *e) {
        fprintf(stdout, "  %s: %s %X %X %X\n", who, event_names[e->kind], e->a, e->b, e->c);
}

static int diff(const chipset_t *chip, int count) {
        int seed, c, total = 0;

        for (seed = 0; seed < count; seed++) {
                if (chip->program) {
                        chip->program(chip, seed, 0);
                        chip->program(chip, seed, 1);
                } else if (chip->mapping) {
                        run_mapping_program(chip, seed, 0);
                        run_mapping_program(chip, seed, 1);
                } else if (chip->pci_card_count) {
                        run_pci_program(chip, seed, 0);
                        run_pci_program(chip, seed, 1);
                } else {
                        run_program(chip, seed, 0);
                        run_program(chip, seed, 1);
                }
                for (c = 0; c < event_count[0] || c < event_count[1]; c++) {
                        if (c >= event_count[0] || c >= event_count[1] ||
                            memcmp(&events[0][c], &events[1][c], sizeof(event_t))) {
                                int p;

                                fprintf(stdout, "%s, program %d: event %d differs\n", chip->name, seed, c);
                                for (p = (c > 8 ? c - 8 : 0); p < c; p++)
                                        print_event("before", &events[0][p]);
                                if (c < event_count[0])
                                        print_event("C code", &events[0][c]);
                                if (c < event_count[1])
                                        print_event("plugin", &events[1][c]);
                                return 1;
                        }
                }
                total += event_count[0];
        }
        fprintf(stdout, "%s: %d programs, %d events: the C plugin does what the C code does\n", chip->name, count, total);
        return 0;
}

/* ---- Port 92h of the OPTi 82C802G ---- */

static int check(int ok, const char *what) {
        if (!ok)
                fprintf(stdout, "port 92h: %s\n", what);
        return !ok;
}

static int port92(void) {
        int fails = 0;

        mem_a20_alt = 2;
        start(find_chipset("opti802g"), 1);
        fails += check(mem_a20_alt == 0 && inb(0x92) == 0, "A20 not off after a reset");
        a20_recalcs = cpu_resets = edx_sets = 0;
        outb(0x92, 0x02);
        fails += check(mem_a20_alt == 2 && a20_recalcs == 1 && inb(0x92) == 0x02, "bit 1 does not turn A20 on");
        fails += check(cpu_resets == 0, "turning A20 on resets the CPU");
        outb(0x92, 0x02);
        fails += check(a20_recalcs == 1, "A20 recalculated with no change");
        outb(0x92, 0x03);
        fails += check(cpu_resets == 1 && edx_sets == 1 && inb(0x92) == 0x03, "bit 0 set does not reset the CPU");
        outb(0x92, 0x03);
        fails += check(cpu_resets == 1, "bit 0 left set resets the CPU again");
        outb(0x92, 0x02);
        outb(0x92, 0x03);
        fails += check(cpu_resets == 2, "bit 0 set again does not reset the CPU");
        outb(0x92, 0xfc);
        fails += check(mem_a20_alt == 0 && inb(0x92) == 0x00, "bits 7-2 are kept, or A20 is not turned off");
        if (!fails)
                fprintf(stdout, "port 92h: A20 and CPU reset as expected\n");
        return fails != 0;
}

/* ---- Logical devices a Super I/O does not have ---- */

/*The chip has logical devices 0 to last, with its configuration ports at
  index and the port after it.*/
static int logical_devices(const char *name, uint16_t index, int last) {
        static const uint8_t regs[] = {0x30, 0x60, 0x61, 0x70, 0x74};
        int dev, c, failed = 0;

        for (dev = 0; dev < 16; dev++) {
                outb(index, 0x07);
                outb(index + 1, dev);
                for (c = 0; c < (int)sizeof(regs); c++) {
                        int want = (dev <= last) ? 0x5a : 0xff, got;

                        outb(index, regs[c]);
                        outb(index + 1, 0x5a);
                        got = inb(index + 1);
                        if (got != want) {
                                fprintf(stdout, "logical device %d, register %02X: %02X, expected %02X\n", dev, regs[c], got, want);
                                failed = 1;
                        }
                }
        }
        if (!failed)
                fprintf(stdout, "%s: devices 0 to %d keep their registers, %d to 15 read FFh, as expected\n", name, last, last + 1);
        return failed;
}

/* ---- The second register of each serial port of the 82091AA ---- */

static int i82091aa_serial2(void) {
        /*bit 1 is read only, and set*/
        static const uint8_t writes[][2] = {{0x31, 0x04}, {0x41, 0x11}};
        static const uint8_t wants[][2] = {{0x31, 0x06}, {0x41, 0x13}};
        int c, failed = 0;

        io_init();
        i82091aa_c_start();
        for (c = 0; c < 2; c++) {
                outb(0x22, writes[c][0]);
                outb(0x23, writes[c][1]);
        }
        for (c = 0; c < 2; c++) {
                int got;

                outb(0x22, wants[c][0]);
                got = inb(0x23);
                if (got != wants[c][1]) {
                        fprintf(stdout, "register %02X: %02X, expected %02X\n", wants[c][0], got, wants[c][1]);
                        failed = 1;
                }
        }
        if (!failed)
                fprintf(stdout, "82091AA: registers 31h and 41h keep each its own value, as expected\n");
        return failed;
}

/* ---- The only parallel port of the 82091AA ---- */

static int i82091aa_lpt2(void) {
        int c;

        recording = 0;
        event_count[recording] = 0;
        io_init();
        i82091aa_c_start();
        outb(0x22, 0x20);
        outb(0x23, 0x01); /*on, at 378h*/
        for (c = 0; c < event_count[recording]; c++) {
                if (events[recording][c].kind == EV_LPT_REMOVE && events[recording][c].a == 2) {
                        fprintf(stdout, "82091AA: the machine's second parallel port is taken out, as expected\n");
                        return 0;
                }
        }
        fprintf(stdout, "82091AA: the parallel port is set, and the machine's second one stays\n");
        return 1;
}

/* ---- The mouse port of the F82C710 ---- */

static int f82c710_mouse(void) {
        /*the addresses written to register 0Dh, one after another*/
        static const uint8_t addrs[] = {0x90, 0x90, 0x94, 0x90};
        int c, d, failed = 0;

        recording = 0;
        io_init();
        f82c710_c_start();
        upc_set_mouse(mouse_standin, mouse_queue);
        for (c = 0; c < (int)LEN(f82c710_prologue); c += 2)
                outb(f82c710_prologue[c], f82c710_prologue[c + 1]);
        for (c = 0; c < (int)sizeof(addrs); c++) {
                uint16_t data = addrs[c] * 4;
                int count = 0;

                outb(0x390, 0x0d);
                outb(0x391, addrs[c]);
                outb(data + 1, 0x80); /*on*/
                event_count[recording] = 0;
                outb(data, 0xf4);
                for (d = 0; d < event_count[recording]; d++)
                        count += events[recording][d].kind == EV_MOUSE_WRITE;
                if (count != 1) {
                        fprintf(stdout, "mouse port set at %03X (write %d of its address): a command reached the mouse %d times\n",
                                data, c + 1, count);
                        failed = 1;
                }
        }
        if (!failed)
                fprintf(stdout, "F82C710: each command reaches the mouse once, as expected\n");
        return failed;
}

/* ---- The reset port of the i430LX ---- */

static int i430lx_reset_port(void) {
        int c, d, failed = 0;

        recording = 0;
        for (c = 0; c < 2; c++) {
                int resets = 0, got;

                io_init();
                i430lx_c_start();
                got = inb(0xcf9);
                event_count[recording] = 0;
                outb(0xcf9, 0x06);
                for (d = 0; d < event_count[recording]; d++)
                        resets += events[recording][d].kind == EV_HARD_RESET && events[recording][d].a == 1;
                if (got != 0 || resets != 1) {
                        fprintf(stdout, "start %d: CF9h reads %02X, expected 00; 06h written resets the CPU %d times, expected 1\n",
                                c + 1, got, resets);
                        failed = 1;
                }
        }
        if (!failed)
                fprintf(stdout, "i430LX: CF9h starts at 00h and resets the PC on every start, as expected\n");
        return failed;
}

/* ---- The PAM registers of the Intel north bridges at the start ---- */

static int pam_start(void) {
        static const struct {
                const char *name;
                void (*start)(void);
        } chips[] = {{"i430LX", i430lx_c_start}, {"i430FX", i430fx_c_start}, {"i430HX", i430hx_c_start},
                     {"i430VX", i430vx_c_start}, {"i440FX", i440fx_c_start}, {"i440BX", i440bx_c_start}};
        int c, reg, area, d, failed = 0;

        recording = 0;
        for (c = 0; c < (int)LEN(chips); c++) {
                for (reg = 0x5a; reg <= 0x5f; reg++) {
                        io_init();
                        chips[c].start();
                        event_count[recording] = 0;
                        pci_write_fn[0](0, reg, 0x22, pci_priv_fn[0]);
                        for (area = 0; area < 2; area++) {
                                uint32_t base = 0xc0000 + (reg - 0x5a) * 0x8000 + area * 0x4000;
                                int set = 0;

                                for (d = 0; d < event_count[recording]; d++)
                                        set |= events[recording][d].kind == EV_MEM_STATE && events[recording][d].a == base &&
                                               events[recording][d].c == (MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL);
                                if (!set) {
                                        fprintf(stdout, "%s: 22h written to %02Xh does not set %05X\n", chips[c].name, reg, base);
                                        failed = 1;
                                }
                        }
                }
        }
        if (!failed)
                fprintf(stdout, "the first write to each PAM register sets its areas, as expected\n");
        return failed;
}

/* ---- The Acer 386SX's registers at the start ---- */

static int acer386sx_start(void) {
        int c, reg, failed = 0;

        recording = 0;
        event_count[recording] = 0;
        for (c = 0; c < 2; c++) {
                io_init();
                acer386sx_c_start();
                if (inb(0x22) != 0x00) {
                        fprintf(stdout, "start %d: port 22h reads %02X, expected 00\n", c + 1, inb(0x22));
                        failed = 1;
                }
                for (reg = 0x0a; reg <= 0x0b; reg++) {
                        outb(0x22, reg);
                        if (inb(0x23) != 0x00) {
                                fprintf(stdout, "start %d: register %02X reads %02X, expected 00\n", c + 1, reg, inb(0x23));
                                failed = 1;
                        }
                        outb(0x23, 0x30);
                }
                /*closed, as a BIOS leaves them*/
                outb(0x22, 0xff);
                outb(0x23, 0xff);
        }
        if (!failed)
                fprintf(stdout, "Acer 386SX: the registers are open and clear on every start, as expected\n");
        return failed;
}

/* ---- The shadow RAM of the SiS 496/497 ---- */

static int sis496_shadow(void) {
        static const uint8_t areas[] = {0x00, 0x0f, 0xf0, 0xf1, 0xff};
        static const int states[] = {MEM_READ_EXTERNAL | MEM_WRITE_INTERNAL, MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL,
                                     MEM_READ_INTERNAL | MEM_WRITE_INTERNAL, MEM_READ_INTERNAL | MEM_WRITE_EXTERNAL};
        int from, to, area, c, failed = 0;

        recording = 0;
        /*a setting: one of areas[] in 44h, and 0 to 3 in 45h*/
        for (from = 0; from < (int)LEN(areas) * 4; from++) {
                for (to = 0; to < (int)LEN(areas) * 4; to++) {
                        int state[8], bad = 0;

                        for (area = 0; area < 8; area++)
                                state[area] = MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL;
                        event_count[recording] = 0;
                        chipset_ports_clear();
                        sis496_c_start();
                        pci_write_fn[5](0, 0x44, areas[from / 4], pci_priv_fn[5]);
                        pci_write_fn[5](0, 0x45, from % 4, pci_priv_fn[5]);
                        pci_write_fn[5](0, 0x44, areas[to / 4], pci_priv_fn[5]);
                        pci_write_fn[5](0, 0x45, to % 4, pci_priv_fn[5]);
                        for (c = 0; c < event_count[recording]; c++) {
                                event_t *e = &events[recording][c];

                                if (e->kind == EV_MEM_STATE)
                                        state[(e->a - 0xc0000) >> 15] = (int)e->c;
                        }
                        for (area = 0; area < 8; area++) {
                                int on = areas[to / 4] & (1 << area);

                                bad |= state[area] != (on ? states[to % 4] : (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL));
                        }
                        if (bad) {
                                fprintf(stdout, "44h, 45h: %02X, %02X and then %02X, %02X: the memory is not as they say\n",
                                        areas[from / 4], from % 4, areas[to / 4], to % 4);
                                failed = 1;
                        }
                }
        }
        if (!failed)
                fprintf(stdout, "SiS 496/497: the shadow RAM is as 44h and 45h say after every change, as expected\n");
        return failed;
}

/* ---- DRAM banks of the SCAMP ---- */

/*Every setting of the DRAM (RAMMAP, register 03h) on every amount of RAM,
  as a BIOS that looks for the RAM makes them: a write must land in the RAM
  the machine has. With 256 Kbit DRAMs set as 4 Mbit ones, all of the RAM
  must be reached: 512 rows of 512 columns.*/
static int scamp_banks(void) {
        static const int sizes[] = {512, 1024, 1536, 2048, 3072, 4096, 5120, 6144, 8192, 12288, 16384};
        int c, map, d, failed = 0;

        recording = 0;
        for (c = 0; c < (int)LEN(sizes); c++) {
                for (map = 0; map < 16; map++) {
                        mem_mapping_t *m[3];
                        uint32_t bytes = (uint32_t)sizes[c] << 10, addr, missed = 0;

                        event_count[recording] = 0;
                        mem_size = sizes[c];
                        chipset_ports_clear();
                        scamp_c_start();
                        outb(0xec, 0x03);
                        outb(0xed, map);
                        memset(ram, 0, RAM_STANDIN);
                        m[0] = &ram_low_mapping;
                        m[1] = added[0];
                        m[2] = added[1];
                        for (d = 0; d < 3; d++) {
                                if (!m[d]->enable)
                                        continue;
                                for (addr = m[d]->base; addr < m[d]->base + m[d]->size; addr += 512)
                                        m[d]->write_b(addr, 0x5a, m[d]->p);
                        }
                        /*no board has less than 1 MB*/
                        for (addr = bytes; addr < RAM_STANDIN && sizes[c] >= 1024; addr++) {
                                if (ram[addr]) {
                                        fprintf(stdout, "%d KB, RAMMAP %Xh: a write lands at %X, past the RAM\n", sizes[c], map,
                                                addr);
                                        failed = 1;
                                        break;
                                }
                        }
                        if (map != 0x9 || sizes[c] > 1024)
                                continue;
                        for (addr = 0; addr < bytes; addr += 512)
                                missed += !ram[addr];
                        if (missed) {
                                fprintf(stdout, "%d KB, RAMMAP %Xh: %u KB of the RAM are not reached\n", sizes[c], map,
                                        missed / 2);
                                failed = 1;
                        }
                }
        }
        if (!failed)
                fprintf(stdout, "SCAMP: the DRAM settings reach the RAM there is and nothing past it, as expected\n");
        return failed;
}

/* ---- DRAM banks of the OPTi 82C802G ---- */

#define MB 0x100000u

static uint8_t *bank_ram;

/*Where a physical address is in the RAM, as mem_window.c makes it: through
  the window that has it (above 1 MB), else the RAM itself; -1 for nothing.*/
static int64_t ram_address(uint32_t addr) {
        uint32_t ram_bytes = (uint32_t)mem_size * 1024;
        int c;

        if (addr >= MB) {
                for (c = 0; c < MEM_WINDOWS; c++) {
                        window_t *w = &windows[c];

                        if (w->size && addr >= w->base && addr - w->base < w->size) {
                                uint32_t offset;

                                if (!w->ram_size)
                                        return -1;
                                offset = w->ram_offset + (addr - w->base) % w->ram_size;
                                return offset < ram_bytes ? (int64_t)offset : -1;
                        }
                }
        }
        return addr < ram_bytes ? (int64_t)addr : -1;
}

static uint32_t phys_readl(uint32_t addr) {
        int64_t a = ram_address(addr);
        uint32_t val;

        if (a < 0)
                return 0xffffffff;
        memcpy(&val, &bank_ram[a], 4);
        return val;
}

static void phys_writel(uint32_t addr, uint32_t val) {
        int64_t a = ram_address(addr);

        if (a >= 0)
                memcpy(&bank_ram[a], &val, 4);
}

/*The IBM PS/ValuePoint BIOS's memory sizing (LDJT80A, F000:2643h): with
  register 24h set to 46h (eight 16 MB banks), see where each bank repeats.
  Returns its two bits per bank (0 none, 1: 1 MB, 2: 4 MB, 3: 16 MB).*/
static uint32_t ibm_bank_probe(void) {
        uint32_t found = 0;
        int bank;

        outb(0x22, 0x24);
        outb(0x24, inb(0x24) | 0x46);
        for (bank = 0; bank < 8; bank++) {
                uint32_t base = bank * 16 * MB;
                int code;

                phys_writel(base, 0x55aaaa55);
                phys_writel(base + 4, 0);
                if (phys_readl(base) != 0x55aaaa55)
                        code = 0;
                else {
                        phys_writel(base + MB, 0xaa5555aa);
                        phys_writel(base + MB + 4, 0);
                        if (phys_readl(base) == 0xaa5555aa)
                                code = 1;
                        else {
                                phys_writel(base, 0x55aaaa55);
                                phys_writel(base + 4, 0);
                                phys_writel(base + 4 * MB, 0xaa5555aa);
                                phys_writel(base + 4 * MB + 4, 0);
                                code = (phys_readl(base) == 0xaa5555aa) ? 2 : 3;
                        }
                }
                found = (found << 2) | code;
        }
        return found;
}

static int windows_set(void) {
        int c;

        for (c = 0; c < MEM_WINDOWS; c++)
                if (windows[c].size)
                        return 1;
        return 0;
}

static int banks(void) {
        /*RAM in KB, the banks the plugin should give it, and the value of
          register 24h for them (the IBM BIOS's table; 0: none fits)*/
        static const struct {
                int kb;
                uint32_t banks;
                uint8_t reg24;
        } cases[] = {
                {2048, 0x5000, 0x00},  {4096, 0x8000, 0x02},  {8192, 0xa000, 0x05},  {12288, 0x8a00, 0x07},
                {16384, 0xc000, 0x11}, {20480, 0x8c00, 0x57}, {32768, 0xf000, 0x13}, {65536, 0xff00, 0x14},
                {131072, 0xffff, 0x46}, {3072, 0, 0},
        };
        const chipset_t *chip = find_chipset("opti802g");
        int fails = 0;
        size_t c;

        for (c = 0; c < sizeof(cases) / sizeof(cases[0]); c++) {
                uint32_t found, addr;
                int bad = 0;

                mem_size = cases[c].kb;
                bank_ram = calloc(mem_size, 1024);
                start(chip, 1);
                found = ibm_bank_probe();
                if (!cases[c].banks) {
                        /*no banks for this size: the RAM is left alone*/
                        if (windows_set()) {
                                fprintf(stdout, "%d KB: RAM windows set, though no banks hold this size\n", cases[c].kb);
                                bad = 1;
                        }
                } else {
                        if (found != cases[c].banks) {
                                fprintf(stdout, "%d KB: the BIOS found banks %04X, expected %04X\n", cases[c].kb, found,
                                        cases[c].banks);
                                bad = 1;
                        }
                        outb(0x22, 0x24);
                        outb(0x24, (inb(0x24) & 0x88) | cases[c].reg24);
                        if (windows_set()) {
                                fprintf(stdout, "%d KB: RAM windows left with register 24h set for the banks\n", cases[c].kb);
                                bad = 1;
                        }
                        /*the RAM is all there, once each*/
                        for (addr = MB; addr < (uint32_t)mem_size * 1024 && !bad; addr += 256 * 1024)
                                phys_writel(addr, addr);
                        for (addr = MB; addr < (uint32_t)mem_size * 1024 && !bad; addr += 256 * 1024) {
                                if (phys_readl(addr) != addr) {
                                        fprintf(stdout, "%d KB: %08X does not keep what was written\n", cases[c].kb, addr);
                                        bad = 1;
                                }
                        }
                        if (phys_readl((uint32_t)mem_size * 1024) != 0xffffffff) {
                                fprintf(stdout, "%d KB: something answers past the RAM\n", cases[c].kb);
                                bad = 1;
                        }
                }
                if (!bad && verbose)
                        fprintf(stdout, "%d KB: banks %04X, register 24h %02X\n", cases[c].kb, found, cases[c].reg24);
                fails += bad;
                free(bank_ram);
        }

        /*register 24h set for less RAM than there is hides the rest*/
        mem_size = 8192;
        bank_ram = calloc(mem_size, 1024);
        start(chip, 1);
        outb(0x22, 0x24);
        outb(0x24, 0x02); /*one 4 MB bank*/
        phys_writel(2 * MB, 0x12345678);
        if (phys_readl(5 * MB) != 0xffffffff || phys_readl(2 * MB) != 0x12345678) {
                fprintf(stdout, "8 MB with one 4 MB bank decoded: the RAM past 4 MB still answers\n");
                fails++;
        }
        free(bank_ram);
        mem_size = 4096;

        if (!fails)
                fprintf(stdout, "DRAM banks: the IBM BIOS's sizing finds the banks for every size, as expected\n");
        return fails != 0;
}

/* ---- The Suntac ST62C00x (286): its EMS and where its RAM is ---- */

/*It has no C code to compare with: what is checked is what the chipset's
  manual says ("EMS registers and setup", pages 14 to 17).*/

static int suntac_fails;
static void suntac_check(int ok, const char *what) {
        if (!ok) {
                fprintf(stdout, "Suntac, %d KB, EMS %s at %Xh: %s\n", mem_size, suntac_ems ? "on" : "off", suntac_ems_port, what);
                suntac_fails++;
        }
}

/*The last mapping of the chipset's that is on and has the address.*/
static mem_mapping_t *suntac_mapping(uint32_t addr) {
        int c;

        for (c = added_count - 1; c >= 0; c--)
                if (added[c]->enable && addr >= added[c]->base && addr - added[c]->base < added[c]->size)
                        return added[c];
        return NULL;
}
/*-1: no page of the chipset's there*/
static int suntac_read(uint32_t addr) {
        mem_mapping_t *m = suntac_mapping(addr);

        return m ? m->read_b(addr, m->p) : -1;
}
static void suntac_write(uint32_t addr, uint8_t val) {
        mem_mapping_t *m = suntac_mapping(addr);

        if (m)
                m->write_b(addr, val, m->p);
}
/*The state set last for the 16 KB at base, or -1.*/
static int suntac_state(uint32_t base) {
        int c;

        for (c = event_count[recording] - 1; c >= 0; c--) {
                event_t *e = &events[recording][c];

                if (e->kind == EV_MEM_STATE && base >= e->a && base - e->a < e->b)
                        return (int)e->c;
        }
        return -1;
}

static void suntac_start(int kb, int ems, int port) {
        mem_size = kb;
        suntac_ems = ems;
        suntac_ems_port = port;
        recording = 0;
        event_count[0] = 0;
        added_count = 0;
        mem_windows_clear();
        chipset_ports_clear();
        c_chipset_enabled = 1;
        suntac_check(c_chipset_start("suntac286"), "the plugin does not start");
}

static int suntac_remaps(void) {
        int c, n = 0;

        for (c = 0; c < event_count[0]; c++)
                n += events[0][c].kind == EV_REMAP_TOP && events[0][c].a == 384;
        return n;
}

static int suntac(void) {
        static const struct {
                int kb, page_count; /*pages the DRAM decoding has, before they repeat*/
        } sizes[] = {{1024, 64}, {2048, 128}, {4096, 256}};
        static const int port_of[] = {0xe8, 0x98};
        static const uint8_t init[] = {0x9d, 0x93}; /*the manual's initial values of R0*/
        int c, p, i;

        /*Extended memory: the RAM from A0000h goes after the rest; no EMS.*/
        for (c = 0; c < (int)LEN(sizes); c++) {
                suntac_start(sizes[c].kb, 0, 0xe8);
                suntac_check(suntac_remaps() == 1, "the 384 KB from A0000h are not remapped, once");
                suntac_check(!windows_set(), "RAM hidden above 1 MB");
                outb(0xe8, 0x9d);
                outb(0xeb, 0xd0);
                outb(0xec, 0x28);
                suntac_check(inb(0xe8) == 0xff, "the EMS registers answer");
                suntac_check(suntac_read(0xd0000) == -1, "an EMS page is there");
        }

        for (c = 0; c < (int)LEN(sizes); c++) {
                for (p = 0; p < 2; p++) {
                        int port = port_of[p], other = port_of[!p];
                        int last = sizes[c].page_count - 1;

                        suntac_start(sizes[c].kb, 1, port);
                        memset(ram, 0, RAM_STANDIN);
                        for (i = 0; i < sizes[c].page_count; i++)
                                ram[i * 0x4000 + 5] = i;

                        /*all the RAM past 640 KB is EMS, none of it extended*/
                        suntac_check(suntac_remaps() == 0, "the RAM from A0000h is remapped");
                        if (sizes[c].kb > 1024)
                                suntac_check(windows[0].base == 0x100000 && !windows[0].ram_size &&
                                                     windows[0].size == (uint32_t)(sizes[c].kb - 1024) * 1024,
                                             "extended memory is there");
                        suntac_check(suntac_read(0xd0000) == -1, "an EMS page is there after a reset");

                        /*R0: read enable (bit 7) and the port address (A9-A3); read, bit 7 is 1 while a register
                          is transferred and then 0. Suntac's EMS drivers (SEMS4.SYS, SEMS5.SYS) look for both:
                          without the 1 after a write they say "EMS HARDWARE NOT FOUND".*/
                        suntac_check(inb(port) == 0xff, "R0 reads before bit 7 enables it");
                        outb(port, init[p]);
                        suntac_check(inb(port) == (init[p] | 0x80), "R0 does not read a transfer after a write");
                        suntac_check(inb(port) == (init[p] & 0x7f), "R0 does not read the port address, transfer done");
                        suntac_check(inb(port) == (init[p] & 0x7f), "the transfer starts again without a write");
                        suntac_check(inb(other) == 0xff, "registers at the other address");
                        for (i = 1; i < 8; i++)
                                suntac_check(inb(port + i) == 0xff, "a register other than R0 reads");

                        outb(port + 2, 0xa0);
                        outb(port + 3, 0xd0);
                        for (i = 0; i < 4; i++) {
                                outb(port + 4 + i, 0x28 + i);
                                suntac_check((inb(port) & 0x80) && !(inb(port) & 0x80), "a bank's register is not transferred");
                        }
                        for (i = 0; i < 4; i++) {
                                uint32_t at = 0xd0000 + i * 0x4000;

                                suntac_check(suntac_read(at + 5) == 0x28 + i, "a bank does not show its page");
                                suntac_check(suntac_state(at) == (MEM_READ_INTERNAL | MEM_WRITE_INTERNAL),
                                             "a bank's area is not read and written from the RAM");
                                suntac_check(suntac_mapping(at) && suntac_mapping(at)->exec == ram + (0x28 + i) * 0x4000,
                                             "code would not run from the page");
                                suntac_write(at + 0x3fff, 0x60 + i);
                                suntac_check(ram[(0x28 + i) * 0x4000 + 0x3fff] == 0x60 + i, "a write does not land in the page");
                        }
                        suntac_check(suntac_read(0xe0000) == -1 && suntac_read(0xcffff) == -1, "pages outside of the frame");

                        outb(port + 5, last);
                        suntac_check(suntac_read(0xd4005) == (last & 0xff), "the last page does not show");
                        /*1 MB: page 40h is 00000h again*/
                        if (sizes[c].page_count < 256) {
                                outb(port + 5, sizes[c].page_count);
                                suntac_check(suntac_read(0xd4005) == 0 && suntac_mapping(0xd4000)->exec == ram,
                                             "the page after the last is not the first");
                        }
                        /*0 lets a bank go*/
                        outb(port + 5, 0);
                        suntac_check(suntac_read(0xd4005) == -1, "page 0 does not release the bank");
                        suntac_check(suntac_state(0xd4000) == (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL),
                                     "a released bank's area does not go back to the bus");
                        suntac_check(suntac_read(0xd0005) == 0x28, "releasing a bank changes another");

                        /*the frame elsewhere (bits 1-0 of R3 are fixed 0)*/
                        outb(port + 3, 0xc3);
                        suntac_check(suntac_read(0xc0005) == 0x28 && suntac_read(0xd0005) == -1, "the frame does not move");
                        suntac_check(suntac_state(0xd0000) == (MEM_READ_EXTERNAL | MEM_WRITE_EXTERNAL),
                                     "where the frame was does not go back to the bus");
                        /*over the BIOS there is none*/
                        outb(port + 3, 0xf0);
                        suntac_check(suntac_read(0xf0005) == -1, "an EMS page over the BIOS");

                        /*R0 moves the registers*/
                        outb(port, 0x80 | (0x258 >> 3));
                        inb(0x258);
                        suntac_check(inb(0x258) == (0x258 >> 3) && inb(port) == 0xff, "R0 does not move the registers");
                }
        }
        /*RAM no DIP setting has: a page past it is open*/
        suntac_start(1536, 1, 0xe8);
        outb(0xeb, 0xd0);
        outb(0xec, 0x70);
        suntac_check(suntac_read(0xd0005) == 0xff && !suntac_mapping(0xd0000)->exec, "a page past the RAM reads something");
        mem_size = 4096;
        mem_windows_clear();
        if (!suntac_fails)
                fprintf(stdout, "Suntac ST62C00x: EMS and RAM as in its manual\n");
        return suntac_fails != 0;
}

/* ---- Plugins MetaPC does not use, or stops using ---- */

/*The opti495 plugin under test was taken: on its C code, the chipset must
  have started, with nothing of the plugin left in the port tables.*/
static int expect_c(void) {
        extern uint8_t (*port_inb[0x10000][2])(uint16_t addr, void *priv);

        c_chipset_enabled = 1;
        io_init();
        if (c_chipset_start("opti495")) {
                fprintf(stdout, "the chipset runs on the plugin, expected the C code\n");
                return 1;
        }
        if (port_inb[0x24][0] || port_inb[0x24][1]) {
                fprintf(stdout, "the port handlers of the failed start were left in\n");
                return 1;
        }
        io_init();
        opti495_init(); /*the C code, now that the plugin is dropped*/
        outb(0x22, 0x22);
        if (inb(0x24) != 0x80) {
                fprintf(stdout, "the C code did not take over\n");
                return 1;
        }
        fprintf(stdout, "the chipset runs on the C code, as expected\n");
        return 0;
}

static char path_buffer[1024];
static void set_sdk(void) {
        c_plugins_set_sdk_dir(TEST_C_PLUGIN_SDK);
        c_plugins_set_tcc_dir(TEST_C_PLUGIN_TCC);
}

static int load(const char *dir) {
        set_sdk();
        if (c_plugins_load_dir(dir)) {
                fprintf(stdout, "cannot load %s (run with -v to see why)\n", dir);
                return 1;
        }
        return 0;
}

/*A plugin for the local APICs that puts itself in and then fails to start.*/
static int apic_fallback(void) {
        snprintf(path_buffer, sizeof(path_buffer), "%s/apic-start-fails", TEST_BAD_PLUGIN_DIR);
        if (load(path_buffer))
                return 1;
        c_chipset_enabled = 1;
        recording = 0;
        event_count[0] = 0;
        chipset_ports_clear();
        apics_board_start();
        if (c_chipset_reset("apic")) {
                fprintf(stdout, "the plugin was not dropped\n");
                return 1;
        }
        apic_write_reg(1, 0x0f0, 0x1ff);
        apic_bus_message(1, 0, APIC_DM_FIXED, 0x41, 0, -1);
        if (cpu_apic_waiting[0] || !cpu_apic_waiting[1]) {
                fprintf(stdout, "cpu_apic_waiting[] is not the C code's\n");
                return 1;
        }
        if (!cpu_apic_active || apic_read_reg(1, 0x220) != 2 || !apic_cpu_wakeup(1, 1) || apic_cpu_wakeup(0, 1)) {
                fprintf(stdout, "the local APICs do not run on their C code\n");
                return 1;
        }
        apic_close();
        fprintf(stdout, "the local APICs run on the C code, as expected\n");
        return 0;
}

static int apic_p6_fails;
static void apic_p6_check(int on_plugin, const char *what, uint32_t got, uint32_t want) {
        if (got == want)
                return;
        fprintf(stdout, "%s: %s is %08X, not %08X\n", on_plugin ? "plugin" : "C code", what, got, want);
        apic_p6_fails++;
}

/*The Pentium Pro's local APIC (Intel SDM 3A, "Local APIC"): five local vectors, the fifth the
  performance counters' at 340h; and bit 11 of its APIC base register, cpu_apic_off[].*/
static int apic_p6(int on_plugin) {
        uint32_t (*readl)(uint32_t addr, void *priv);
        int c;

        recording = on_plugin;
        event_count[recording] = 0;
        cpu_apic_off[0] = cpu_apic_off[1] = 0;
        cpu_apic_version = 0x00030011;
        start(find_chipset("apic"), on_plugin);
        apic_p6_check(on_plugin, "the Pentium's version", apic_read_reg(0, 0x030), 0x00030011);
        apic_write_reg(0, 0x0f0, 0x1ff);
        apic_write_reg(0, 0x340, 0x45);
        apic_p6_check(on_plugin, "the Pentium's 340h", apic_read_reg(0, 0x340), 0);

        cpu_apic_version = 0x00040011;
        start(find_chipset("apic"), on_plugin);
        apic_p6_check(on_plugin, "the version", apic_read_reg(0, 0x030), 0x00040011);
        apic_p6_check(on_plugin, "340h after a reset", apic_read_reg(0, 0x340), 0x00010000);
        for (c = 0; c < 2; c++)
                apic_write_reg(c, 0x0f0, 0x1ff);
        apic_write_reg(0, 0x340, 0xffffffff);
        apic_p6_check(on_plugin, "340h", apic_read_reg(0, 0x340), 0x000107ff);
        apic_write_reg(0, 0x340, 0x45);
        apic_write_reg(0, 0x0f0, 0x0ff);
        apic_p6_check(on_plugin, "340h with the APIC off by software", apic_read_reg(0, 0x340), 0x00010045);
        apic_write_reg(0, 0x0f0, 0x1ff);

        /*CPU 1's off: its registers are not there and nothing reaches it; CPU 0's goes on*/
        readl = mapping_at(APIC_BASE)->read_l;
        cpu_apic_off[1] = 1;
        cpu_cur_set(&cpu_ctxs[1]);
        apic_p6_check(on_plugin, "FEE00030h with the APIC off", readl(APIC_BASE + 0x30, mapping_at(APIC_BASE)->p), 0xffffffff);
        cpu_cur_set(&cpu_ctxs[0]);
        apic_p6_check(on_plugin, "FEE00030h of the other CPU", readl(APIC_BASE + 0x30, mapping_at(APIC_BASE)->p), 0x00040011);
        apic_p6_check(on_plugin, "the CPUs a message for all reaches", apic_match(0xff, 0), 1);
        apic_bus_message(1, 0, APIC_DM_FIXED, 0x41, 0, -1);
        apic_p6_check(on_plugin, "an interrupt for a CPU with the APIC off", apic_read_reg(1, 0x220), 0);
        apic_write_reg(0, 0x280, 0);
        apic_write_reg(0, 0x310, 0x01000000);
        apic_write_reg(0, 0x300, 0x41);
        apic_write_reg(0, 0x280, 0);
        apic_p6_check(on_plugin, "the send accept error", apic_read_reg(0, 0x280), 4);
        cpu_apic_off[1] = 0;
        apic_bus_message(1, 0, APIC_DM_FIXED, 0x41, 0, -1);
        apic_p6_check(on_plugin, "an interrupt with the APIC on again", apic_read_reg(1, 0x220), 2);

        /*CPU 0's off: the 8259 reaches it through its INTR pin*/
        apic_write_reg(0, 0x350, 0x10000);
        pic_intpending = 1;
        apic_p6_check(on_plugin, "the 8259's interrupt with LINT0 masked", cpu_irq_pending() != 0, 0);
        cpu_apic_off[0] = 1;
        apic_p6_check(on_plugin, "the 8259's interrupt with the APIC off", cpu_irq_pending() != 0, 1);
        pic_intpending = 0;
        cpu_apic_off[0] = 0;
        cpu_apic_version = 0x00030011;
        if (!apic_p6_fails)
                fprintf(stdout, "%s: the Pentium Pro's local APIC, as expected\n", on_plugin ? "plugin" : "C code");
        return apic_p6_fails != 0;
}

/*The FDC37C665GT's 0Dh and 0Eh (SMSC's data sheet, "CRD" and "CRE"): its ID, 65h, and its revision,
  02h; both read only.*/
static int fdc37c665_id(int on_plugin) {
        static const uint8_t want[2] = {0x65, 0x02};
        int c, fails = 0;

        recording = on_plugin;
        event_count[recording] = 0;
        start(find_chipset("fdc37c665"), on_plugin);
        outb(0x3f0, 0x55);
        outb(0x3f0, 0x55);
        for (c = 0; c < 4; c++) { /*as they are, then after a write*/
                uint8_t got;

                outb(0x3f0, 0x0d + (c & 1));
                if (c >= 2)
                        outb(0x3f1, 0xa5);
                got = inb(0x3f1);
                if (got != want[c & 1]) {
                        fprintf(stdout, "%s: register %02Xh is %02Xh%s, not %02Xh\n", on_plugin ? "plugin" : "C code", 0x0d + (c & 1),
                                got, c >= 2 ? " after a write" : "", want[c & 1]);
                        fails++;
                }
        }
        outb(0x3f0, 0xaa);
        if (!fails)
                fprintf(stdout, "%s: the FDC37C665GT's ID and revision, as expected\n", on_plugin ? "plugin" : "C code");
        return fails != 0;
}

/*What cpu_nmi_pending() and cpu_irq_pending() cost with an APIC on, in turns, the best of each.*/
/*src/thread.c; thread.h's event_t is not this file's*/
void *thread_create(void (*thread_rout)(void *param), void *param);
void thread_sleep(int t);

static volatile int race_stop, race_ended;
static int race_found;

static void race_cpu(void *p) {
        (void)p;
        cpu_cur_set(&cpu_ctxs[1]);
        while (!race_stop)
                race_found += cpu_irq_pending();
        race_ended = 1;
}

/*CPU 1 asks for interrupts while CPU 0 sends it one and resets its APIC, over and over.*/
static int apic_reset_race(int on_plugin) {
        int c;

        race_stop = race_ended = race_found = 0;
        recording = on_plugin;
        start(find_chipset("apic"), on_plugin);
        cpu_cur_set(&cpu_ctxs[0]);
        thread_create(race_cpu, NULL);
        for (c = 0; c < 5000000; c++) {
                event_count[recording] = 0;
                apic_write_reg(1, 0x0f0, 0x1ff);
                apic_bus_message(1, 0, APIC_DM_FIXED, 0x41, 0, -1);
                apic_reset_cpu(1);
        }
        race_stop = 1;
        for (c = 0; c < 1000 && !race_ended; c++)
                thread_sleep(10);
        if (!race_ended) {
                fprintf(stdout, "%s: a CPU asks for an interrupt for ever\n", on_plugin ? "plugin" : "C code");
                fflush(stdout);
                _exit(1);
        }
        if (!race_found) {
                fprintf(stdout, "CPU 1 never saw an interrupt: nothing was tested\n");
                return 1;
        }
        fprintf(stdout, "%s: a CPU whose APIC is reset while it asks for an interrupt goes on, as expected\n",
                on_plugin ? "plugin" : "C code");
        return 0;
}

/*CPU 1 takes interrupts and NMIs, as its core does, as they come from CPU 0, which sends each when
  the one before has been taken: none is lost on the way.*/
#define SENDS 200000
static volatile int sends_taken;
static void taking_cpu(void *p) {
        (void)p;
        cpu_cur_set(&cpu_ctxs[1]);
        nmi_enable = 1;
        while (!race_stop) {
                if (cpu_nmi_pending()) {
                        cpu_nmi_ack();
                        __atomic_add_fetch(&sends_taken, 1, __ATOMIC_SEQ_CST);
                } else if (cpu_irq_pending()) {
                        uint8_t vector = cpu_irq_ack();

                        smp_io_lock();
                        apic_write_reg(1, 0x0b0, 0);
                        smp_io_unlock();
                        if (vector == 0x41)
                                __atomic_add_fetch(&sends_taken, 1, __ATOMIC_SEQ_CST);
                }
        }
        race_ended = 1;
}

static int apic_wake_race(int on_plugin) {
        const char *who = on_plugin ? "plugin" : "C code";
        int c, failed = 0;

        race_stop = race_ended = sends_taken = 0;
        recording = on_plugin;
        event_count[recording] = 0;
        start(find_chipset("apic"), on_plugin);
        cpu_cur_set(&cpu_ctxs[0]);
        apic_write_reg(1, 0x0f0, 0x1ff);
        io_lock_real = smp_concurrent = 1;
        thread_create(taking_cpu, NULL);
        for (c = 0; c < SENDS && !failed; c++) {
                time_t t0 = time(NULL);
                int spins = 0;

                smp_io_lock();
                apic_bus_message(1, 0, (c & 1) ? APIC_DM_NMI : APIC_DM_FIXED, 0x41, 0, -1);
                smp_io_unlock();
                while (__atomic_load_n(&sends_taken, __ATOMIC_SEQ_CST) == c && !failed)
                        if (++spins >= 1000000) {
                                spins = 0;
                                failed = time(NULL) - t0 > 20;
                        }
        }
        race_stop = 1;
        while (!race_ended)
                thread_sleep(1);
        io_lock_real = smp_concurrent = 0;
        if (failed || sends_taken != SENDS) {
                fprintf(stdout, "%s: %d sent, %d taken\n", who, c, sends_taken);
                return 1;
        }
        fprintf(stdout, "%s: %d interrupts and NMIs from another CPU, each taken once\n", who, SENDS);
        return 0;
}

static int apic_cost(void) {
        double best[2] = {1e9, 1e9};
        int round, on_plugin, c, found = 0;

        for (round = 0; round < 20; round++) {
                on_plugin = round & 1;
                recording = on_plugin;
                event_count[recording] = 0;
                start(find_chipset("apic"), on_plugin);
                apic_write_reg(0, 0x0f0, 0x1ff);
                nmi_enable = 1;
                clock_t t0 = clock();
                for (c = 0; c < 20000000; c++)
                        found += cpu_nmi_pending() + cpu_irq_pending();
                double ns = (double)(clock() - t0) * 1e9 / CLOCKS_PER_SEC / c;
                if (ns < best[on_plugin])
                        best[on_plugin] = ns;
        }
        fprintf(stdout, "an interrupt and an NMI asked for: C code %.1f ns, plugin %.1f ns (%d found)\n", best[0], best[1], found);
        return 0;
}

/*The PIIX4's power management registers.*/
static int piix4_pm(void) {
        const chipset_t *chip = find_chipset("piix4");
        int on_plugin, fails = 0;

        for (on_plugin = 0; on_plugin < 2; on_plugin++) {
                const char *who = on_plugin ? "plugin" : "C code";
                uint32_t timer;

#define PM_CHECK(ok, what)                                                                                                       \
        if (!(ok)) {                                                                                                             \
                fprintf(stdout, "PIIX4, %s: %s\n", who, what);                                                                   \
                fails++;                                                                                                         \
        }
                recording = 0;
                event_count[0] = 0;
                tsc = 0;
                start(chip, on_plugin);
                pci_write(7, 3, 0x40, 0x00);
                pci_write(7, 3, 0x41, 0x40);
                pci_write(7, 3, 0x04, 0x01);
                PM_CHECK(inw(0x4002) == 0 && inw(0x400e) == 0, "nothing enabled at first");
                outw(0x4002, 0x0120);
                PM_CHECK(inw(0x4002) == 0x0120, "PMEN keeps what is written");
                PM_CHECK(inw(0x400e) == 0, "a write to PMEN leaves GPEN alone");
                outw(0x400e, 0x0a01);
                PM_CHECK(inw(0x400e) == 0x0a01, "GPEN keeps what is written");
                PM_CHECK(inw(0x4002) == 0x0120, "a write to GPEN leaves PMEN alone");
                outw(0x4002, 0);
                PM_CHECK(inw(0x400e) == 0x0a01, "clearing PMEN leaves GPEN alone");
                timer = inl(0x4008);
                tsc += cpu_get_speed() / 10; /*a tenth of a second*/
                timer = inl(0x4008) - timer;
                PM_CHECK(timer >= 357954 && timer <= 357955, "the timer runs at 3.579545 MHz");
#undef PM_CHECK
        }
        if (!fails)
                fprintf(stdout, "PIIX4: the power management registers are right on the C code and the plugin\n");
        return fails;
}

int main(int argc, char **argv) {
        const char *plugin = NULL, *expectation = NULL;
        char path[1024];
        int c;

        cpu_ctxs[1].index = 1; /*else CPU 1's questions (smp_cpu) go to CPU 0's APIC*/
        for (c = 1; c < argc; c++) {
                if (!strcmp(argv[c], "-v"))
                        verbose = 1;
                else if (!strcmp(argv[c], "--plugin") && c + 1 < argc)
                        plugin = argv[++c];
                else if (!strcmp(argv[c], "--expect") && c + 1 < argc)
                        expectation = argv[++c];
        }
        if (argc >= 4 && !strcmp(argv[1], "diff")) {
                const chipset_t *chip = find_chipset(argv[2]);

                if (!chip) {
                        fprintf(stdout, "no chipset '%s'\n", argv[2]);
                        return 1;
                }
                snprintf(path, sizeof(path), "%s/%s", TEST_C_PLUGIN_DIR, chip->plugin);
                if (load(plugin ? plugin : path))
                        return 1;
                snprintf(path, sizeof(path), "%s/%s", TEST_C_PLUGIN_DIR, chip->plugin2 ? chip->plugin2 : "");
                if (chip->plugin2 && load(path))
                        return 1;
                return diff(chip, atoi(argv[3]));
        }
        if (argc >= 2 && !strcmp(argv[1], "banks")) {
                snprintf(path, sizeof(path), "%s/opti802g", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return banks();
        }
        if (argc >= 2 && !strcmp(argv[1], "piix4-pm")) {
                snprintf(path, sizeof(path), "%s/piix", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return piix4_pm();
        }
        if (argc >= 2 && !strcmp(argv[1], "apic-fallback"))
                return apic_fallback();
        if (argc >= 2 && !strcmp(argv[1], "apic-p6")) {
                snprintf(path, sizeof(path), "%s/apic", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return apic_p6(0) | apic_p6(1);
        }
        if (argc >= 2 && !strcmp(argv[1], "fdc37c665-id")) {
                snprintf(path, sizeof(path), "%s/fdc37c665", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return fdc37c665_id(0) | fdc37c665_id(1);
        }
        if (argc >= 2 && !strcmp(argv[1], "apic-reset-race")) {
                snprintf(path, sizeof(path), "%s/apic", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return apic_reset_race(0) | apic_reset_race(1);
        }
        if (argc >= 2 && !strcmp(argv[1], "apic-wake-race")) {
                snprintf(path, sizeof(path), "%s/apic", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return apic_wake_race(0) | apic_wake_race(1);
        }
        if (argc >= 2 && !strcmp(argv[1], "apic-cost")) {
                snprintf(path, sizeof(path), "%s/apic", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return apic_cost();
        }
        if (argc >= 2 && !strcmp(argv[1], "suntac286")) {
                snprintf(path, sizeof(path), "%s/suntac286", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return suntac();
        }
        if (argc >= 2 && !strcmp(argv[1], "pc87307-devices")) {
                io_init();
                pc87307_c_start();
                return logical_devices("PC87307", 0x2e, 8);
        }
        if (argc >= 2 && !strcmp(argv[1], "w83977tf-devices")) {
                io_init();
                w83977tf_c_start();
                outb(0x3f0, 0x87);
                outb(0x3f0, 0x87);
                return logical_devices("W83977TF", 0x3f0, 10);
        }
        if (argc >= 2 && !strcmp(argv[1], "82091aa-serial2"))
                return i82091aa_serial2();
        if (argc >= 2 && !strcmp(argv[1], "82091aa-lpt2"))
                return i82091aa_lpt2();
        if (argc >= 2 && !strcmp(argv[1], "f82c710-mouse"))
                return f82c710_mouse();
        if (argc >= 2 && !strcmp(argv[1], "i430lx-reset-port"))
                return i430lx_reset_port();
        if (argc >= 2 && !strcmp(argv[1], "scamp-banks"))
                return scamp_banks();
        if (argc >= 2 && !strcmp(argv[1], "acer386sx-start"))
                return acer386sx_start();
        if (argc >= 2 && !strcmp(argv[1], "sis496-shadow"))
                return sis496_shadow();
        if (argc >= 2 && !strcmp(argv[1], "pam-start"))
                return pam_start();
        if (argc >= 2 && !strcmp(argv[1], "port92")) {
                snprintf(path, sizeof(path), "%s/opti802g", TEST_C_PLUGIN_DIR);
                if (load(plugin ? plugin : path))
                        return 1;
                return port92();
        }
        if (argc >= 3 && !strcmp(argv[1], "load") && expectation) {
                int loaded;

                set_sdk();
                loaded = !c_plugins_load_dir(argv[2]);
                if (!strcmp(expectation, "refused")) {
                        fprintf(stdout, loaded ? "the plugin was taken, expected it to be refused\n" : "refused, as expected\n");
                        return loaded;
                }
                if (!loaded) {
                        fprintf(stdout, "cannot load %s (run with -v to see why)\n", argv[2]);
                        return 1;
                }
                if (!strcmp(expectation, "c"))
                        return expect_c();
                fprintf(stdout, "unknown expectation '%s'\n", expectation);
                return 1;
        }
        fprintf(stdout, "usage: test-chipset diff opti495|opti802g|acc2036|acc2168|acc3221|pb410a|ali1429|cs8230|neat|sl82c460|vl82c480|wd76c10|um8669f|fdc37c669|fdc37c669_370|fdc37c665|fdc37c932fr|pc87306|pc87307|w83877f|w83877tf|w83977tf|i82091aa|f82c710|um8881f|compaq|i430fx|i430lx|i430hx|i430vx|i440fx|i440bx|mvp3|scamp|acer386sx|sis496|dells200|intel_batman|intel_endeavor|intel_zappa|piix|piix4|vt82c586b|sio|cmd640|apic|ioapic|apics COUNT [--plugin DIR] [-v]\n"
                        "       test-chipset port92 [--plugin DIR] [-v]\n"
                        "       test-chipset pc87307-devices\n"
                        "       test-chipset w83977tf-devices\n"
                        "       test-chipset 82091aa-serial2\n"
                        "       test-chipset 82091aa-lpt2\n"
                        "       test-chipset f82c710-mouse\n"
                        "       test-chipset i430lx-reset-port\n"
                        "       test-chipset scamp-banks\n"
                        "       test-chipset acer386sx-start\n"
                        "       test-chipset sis496-shadow\n"
                        "       test-chipset pam-start\n"
                        "       test-chipset piix4-pm [--plugin DIR] [-v]\n"
                        "       test-chipset apic-fallback [-v]\n"
                        "       test-chipset apic-p6 [--plugin DIR]\n"
                        "       test-chipset fdc37c665-id [--plugin DIR]\n"
                        "       test-chipset apic-reset-race [--plugin DIR]\n"
                        "       test-chipset apic-wake-race [--plugin DIR]\n"
                        "       test-chipset apic-cost [--plugin DIR]\n"
                        "       test-chipset banks [--plugin DIR] [-v]\n"
                        "       test-chipset suntac286 [--plugin DIR] [-v]\n"
                        "       test-chipset load DIR --expect refused|c [-v]\n");
        return 1;
}

/*The CPU's own variables (cpu_state, cpu_cache_int_enabled, pages, ...) are fields of its context
  (cpu_ctx.h). Last in this file: the initializer names a field that the code above reaches
  through the macro of the same name.*/
#undef pages
cpu_ctx_t cpu_ctxs[CPU_CTX_MAX] = {[0] = {.pages = page_standin}};
#define CPU_CUR_FIRST (&cpu_ctxs[0])
#include "cpu_cur_impl.h"
