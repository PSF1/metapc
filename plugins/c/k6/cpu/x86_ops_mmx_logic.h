/*
  AMD K6-2 C plugin for MetaPC: a copy of includes/private/cpu/x86_ops_mmx_logic.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _X86_OPS_MMX_LOGIC_H_
#define _X86_OPS_MMX_LOGIC_H_
static int opPAND_a16(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_16(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q &= src.q;
        return 0;
}
static int opPAND_a32(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_32(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q &= src.q;
        return 0;
}

static int opPANDN_a16(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_16(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q = ~cpu_state.MM[cpu_reg].q & src.q;
        return 0;
}
static int opPANDN_a32(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_32(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q = ~cpu_state.MM[cpu_reg].q & src.q;
        return 0;
}

static int opPOR_a16(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_16(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q |= src.q;
        return 0;
}
static int opPOR_a32(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_32(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q |= src.q;
        return 0;
}

static int opPXOR_a16(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_16(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q ^= src.q;
        return 0;
}
static int opPXOR_a32(uint32_t fetchdat) {
        MMX_REG src;
        MMX_ENTER();

        fetch_ea_32(fetchdat);
        MMX_GETSRC();

        cpu_state.MM[cpu_reg].q ^= src.q;
        return 0;
}

#endif /* _X86_OPS_MMX_LOGIC_H_ */
