/*
  AMD K6-2 C plugin for MetaPC: what MetaPC calls (see README.md here and
  src/cplugin/c-plugins.c).

  The rest of the plugin is a copy of PCem's 386-and-later dynamic
  recompiler: cpu/386_dynarec.c, cpu/386_dynarec_ops.c and the instruction
  headers, codegen/ and its x86-64 backend.

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdint.h>
#include "ibm.h"
#include "codegen.h"

#if !defined(__x86_64__) && !defined(_M_X64)
#error The K6-2 C plugin has the dynarec's x86-64 backend only
#endif

void exec386_dynarec(int cycs);

/*Variables of MetaPC's 808x core that the instruction code shares by name.
  MetaPC does not give them to plugins (their names are also used for locals
  and fields), so the plugin has its own: MetaPC's ins (an instruction count
  for statistics) stays as it is while the plugin runs.*/
int ins;
uint32_t rmdat;
int tempc;

int metapc_cpu_init(void) {
        codegen_init();
        codegen_reset();
        return 0;
}

void metapc_cpu_reset(void) { codegen_reset(); }

void metapc_cpu_exec(int cycs) { exec386_dynarec(cycs); }
