#ifndef _C_PLUGINS_H_
#define _C_PLUGINS_H_

/*
  C component plugins: plain C source that MetaPC compiles with TinyCC (libtcc)
  when a machine first needs it. See c-plugins.c and docs/c-plugins.md.

  CPU cores (kind "cpu"), motherboard chipsets (kind "chipset") and expansion
  cards (kind "card") are C plugins.
*/

/*1: the first version. 2: types and model in plugin.ini; cpu808x_fpu_op()
  takes the ModR/M byte, and the 808x core's state is exported. 3: chipset
  plugins (kind "chipset"); the chipset functions are exported (ports,
  memory states, RAM windows, A20, the external cache). 4: base in
  plugin.ini (a plugin built on another's files); metapc_cpu_run() for multiprocessor
  boards; the CPU interrupt hooks (cpu_irq.h) and the multiprocessor
  scheduler's variables are exported. 5: card plugins (kind "card"); a card's
  sound is exported.*/
#define C_PLUGIN_API_VERSION 5

/*Find the C plugins and read their manifests (plugin.ini). Nothing is
  compiled yet: a plugin is compiled the first time the machine needs it.*/
void c_plugins_load(void);

/*Where the plugin SDK (MetaPC's headers) and TinyCC's own files (its
  include/ and lib/) are. Found next to the installed plugins unless set
  (the tests set them).*/
void c_plugins_set_sdk_dir(const char *dir);
void c_plugins_set_tcc_dir(const char *dir);

/*Load one plugin directory as it is, enabled or not (used by the tests).
  Returns 0, or -1 if its manifest is wrong.*/
int c_plugins_load_dir(const char *dir);

/* ---- CPU cores (kind "cpu") ---- */

/*Non-zero when the current CPU (cpu_s) runs on a C core. The first call for
  a core compiles it; a core that fails to compile is dropped, and its CPUs
  run on the built-in C cores.*/
int c_cpu_ready(void);

/*Run the current CPU's C core for cycs cycles (after c_cpu_ready()).*/
void c_cpu_exec(int cycs);
/*The same, with MetaPC's exec running the core (the multiprocessor scheduler, smp_exec(), which
  runs each CPU's blocks through c_cpu_run()).*/
void c_cpu_exec_with(void (*exec)(int cycs), int cycs);

/*How many CPU contexts the machine has (cpu/smp.c sets it; 1 by default).
  With more than one, only a core with metapc_cpu_run() runs the CPU: the
  multiprocessor scheduler runs the other CPUs through c_cpu_run().*/
extern int c_cpu_contexts;

/*Run the running C core's blocks until the CPU has used up its cycles, as
  exec386_dynarec_run() does (for the multiprocessor scheduler, while the
  core runs): on the copy of the core compiled for the running CPU (cpu_cur),
  which c_cpu_can_run() made.*/
void c_cpu_run(void);

/*Non-zero if a C core runs the CPUs and CPU cpu can run on it: its copy
  for that CPU compiles (the first call compiles it, with cpu_cur that CPU).*/
int c_cpu_can_run(int cpu);

/*A multiprocessor machine starts: the copies of the cores for the CPUs other
  than the first forget their code, and put their opcode tables in again the
  next time they run.*/
void c_cpu_cpus_reset(void);

/*Non-zero while a C core runs the CPU (between c_cpu_exec() and its end).*/
int c_cpu_running(void);

/*Stop running the C core until the next c_cpu_ready(): MetaPC's opcode
  tables are put back (used by the tests, which run the built-in core in
  between).*/
void c_cpu_release(void);

/*Name of the C core that runs the current CPU, or NULL.*/
const char *c_cpu_name(void);

/*Log which CPUs run on which C cores.*/
void c_cpu_report(void);

/* ---- Chipsets (kind "chipset") ---- */

/*Run chipsets on C plugins when one is loaded for them (1, the default); 0
  runs every chipset on its built-in C code (used by the tests).*/
extern int c_chipset_enabled;

/*Called by the C code of chipset name (one of the names in c-plugins.c)
  when the machine starts, in place of setting the chipset up. Returns
  non-zero when a C plugin has set the chipset up, and the C code must do
  nothing; 0 when the C code sets it up as usual (no plugin for it, or the
  plugin failed to compile or to start, and is dropped). The first call for
  a plugin compiles it.*/
int c_chipset_start(const char *name);

/*How the board wires a PCI chip that is not the same on every board, set by the
  chip's C code just before c_chipset_start(), for the plugin to read in its
  metapc_chipset_start(): the chip's PCI card number (pci_add_specific()), and
  what of the north bridge a reset of the PCI bus resets (a south bridge
  with the reset port CF9h).*/
extern int chipset_pci_card;
extern void (*chipset_pci_reset)(void);

/*The same for the APICs of a multiprocessor board (apic_init(), ioapic_init()): how many CPUs
  have a local APIC, and the address and the ID of the I/O APIC.*/
extern int chipset_apic_cpus;
extern uint32_t chipset_ioapic_base;
extern uint8_t chipset_ioapic_id;

/*Called by the C code of chipset name where it resets the chipset without
  the machine starting again (ali1429_reset(), on every reset of the PC;
  i430fx_reset(), i430hx_reset(), i430vx_reset(), i440fx_reset() and
  i440bx_reset(), when the PIIX resets the PCI bus): the plugin's
  metapc_chipset_reset(), if it has one, and if the plugin is loaded and not
  dropped. Returns non-zero when the chipset runs on a plugin, and the C
  code must leave it alone; 0 when it runs on its C code. Does nothing (0)
  with c_chipset_enabled 0.*/
int c_chipset_reset(const char *name);

/*Log which chipsets run on C plugins.*/
void c_chipset_report(void);

/* ---- Expansion cards (kind "card") ---- */

struct device_t;

/*device_add() calls it for every device (device_card_plugin in device.h, set
  by pc.c once the plugins are found). When a C plugin has the card d, runs the
  plugin's init and returns the card's device: d's name, flags, available and
  config, with the plugin's functions, and in *priv what its init returned.
  NULL when d runs on its built-in code: it is no card with a plugin, or the
  plugin failed to compile or to start, and is dropped. The first call for a
  plugin compiles it.*/
struct device_t *c_card_add(struct device_t *d, void **priv);

/*Log which cards run on C plugins.*/
void c_card_report(void);

#endif /* _C_PLUGINS_H_ */
