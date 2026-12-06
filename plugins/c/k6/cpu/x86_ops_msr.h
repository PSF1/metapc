/*
  AMD K6-2 C plugin for MetaPC: a copy of includes/private/cpu/x86_ops_msr.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _X86_OPS_MSR_H_
#define _X86_OPS_MSR_H_
static int opRDTSC(uint32_t fetchdat) {
        if (!cpu_has_feature(CPU_FEATURE_RDTSC)) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        if ((cr4 & CR4_TSD) && CPL) {
                x86gpf("RDTSC when TSD set and CPL != 0", 0);
                return 1;
        }
        EAX = (tsc + tsc_read_offset) & 0xffffffff;
        EDX = (tsc + tsc_read_offset) >> 32;
        CLOCK_CYCLES(1);
        return 0;
}

static int opRDPMC(uint32_t fetchdat) {
        if (ECX > 1 || (!(cr4 & CR4_PCE) && (cr0 & 1) && CPL)) {
                x86gpf("RDPMC not allowed", 0);
                return 1;
        }
        EAX = EDX = 0;
        CLOCK_CYCLES(1);
        return 0;
}

#endif /* _X86_OPS_MSR_H_ */
