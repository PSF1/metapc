/*
  Dynarec C plugin for MetaPC: what MetaPC calls (see README.md here and
  src/cplugin/c-plugins.c). The CPU plugins of the 386 to the P6 are built
  on this plugin (base = dynarec): each one compiles these files.

  The rest of the plugin is a copy of PCem's 386-and-later dynamic
  recompiler: cpu/386_dynarec.c, cpu/386_dynarec_ops.c and the instruction
  headers, codegen/ and its x86-64 and arm64 backends; and of its
  interpreter, cpu/386.c.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdint.h>
#if defined(__APPLE__) && defined(__aarch64__)
#include <pthread.h>
#endif
#include "ibm.h"
#include "cpu.h"
#include "codegen.h"

#if !defined(__x86_64__) && !defined(_M_X64) && !defined(__aarch64__) && !defined(_M_ARM64)
#error The dynarec C plugin has the dynarec's x86-64 and arm64 backends only
#endif

void exec386(int cycs);
void exec386_dynarec(int cycs);
void exec386_dynarec_run(void);

/*Variables of MetaPC's 808x core that the instruction code shares by name.
  MetaPC does not give them to plugins (their names are also used for locals
  and fields), so the plugin has its own: MetaPC's ins (an instruction count
  for statistics) stays as it is while the plugin runs. output (the
  interpreter's trace level) and timetolive (a debugging limit on
  instructions) are for debugging, 0 here: the plugin's own too.*/
int ins;
uint32_t rmdat;
int tempc;
int output;
int timetolive;

int metapc_cpu_init(void) {
        /*codegen_init() writes the backend's routines into the code memory:
          on macOS arm64 that memory is writable only after this call, as in
          pc_init() for the built-in core.*/
#if defined(__APPLE__) && defined(__aarch64__)
        pthread_jit_write_protect_np(0);
#endif
        codegen_init();
#if defined(__APPLE__) && defined(__aarch64__)
        pthread_jit_write_protect_np(1);
#endif
        codegen_reset();
        return 0;
}

void metapc_cpu_reset(void) { codegen_reset(); }

/*The recompiler when the machine's configuration asks for it (the "Dynamic
  recompiler" box: offered for a CPU that supports it, always on for one
  that requires it), otherwise the interpreter, as MetaPC's runpc() does
  for the built-in core.*/
void metapc_cpu_exec(int cycs) {
        if (cpu_use_dynarec)
                exec386_dynarec(cycs);
        else
                exec386(cycs);
}

/*The multiprocessor scheduler (MetaPC's cpu/smp.c) runs the other CPUs'
  turns through this, from exec386_dynarec().*/
void metapc_cpu_run(void) { exec386_dynarec_run(); }
