/*
  Dynarec C plugin for MetaPC: a copy of includes/private/cpu/x86_ops_bcd.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _X86_OPS_BCD_H_
#define _X86_OPS_BCD_H_
static int opAAA(uint32_t fetchdat) {
        flags_rebuild();
        if ((cpu_state.flags & A_FLAG) || ((AL & 0xF) > 9)) {
                AX += 0x106; /*with the carry from AL into AH, as from the 286 on*/
                cpu_state.flags |= (A_FLAG | C_FLAG);
        } else
                cpu_state.flags &= ~(A_FLAG | C_FLAG);
        AL &= 0xF;
        CLOCK_CYCLES(is486 ? 3 : 4);
        PREFETCH_RUN(is486 ? 3 : 4, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}

static int opAAD(uint32_t fetchdat) {
        int base = getbytef();
        if (cpu_manufacturer != MANU_INTEL)
                base = 10;
        AL = (AH * base) + AL;
        AH = 0;
        setznp8(AL); /*the flags follow AL*/
        CLOCK_CYCLES((is486) ? 14 : 19);
        PREFETCH_RUN(is486 ? 14 : 19, 2, -1, 0, 0, 0, 0, 0);
        return 0;
}

static int opAAM(uint32_t fetchdat) {
        int base = getbytef();
        if (cpu_manufacturer != MANU_INTEL)
                base = 10;
        if (!base) { /*a division by zero. ZF and SF end clear; PF set in most tests of a real 286 and 386*/
                flags_rebuild();
                cpu_state.flags = (cpu_state.flags & ~(Z_FLAG | N_FLAG)) | P_FLAG;
                x86_int(0);
                return 1;
        }
        AH = AL / base;
        AL %= base;
        setznp8(AL); /*the flags follow AL*/
        CLOCK_CYCLES((is486) ? 15 : 17);
        PREFETCH_RUN(is486 ? 15 : 17, 2, -1, 0, 0, 0, 0, 0);
        return 0;
}

static int opAAS(uint32_t fetchdat) {
        flags_rebuild();
        if ((cpu_state.flags & A_FLAG) || ((AL & 0xF) > 9)) {
                AX -= 0x106; /*with the borrow from AH, as from the 286 on*/
                cpu_state.flags |= (A_FLAG | C_FLAG);
        } else
                cpu_state.flags &= ~(A_FLAG | C_FLAG);
        AL &= 0xF;
        CLOCK_CYCLES(is486 ? 3 : 4);
        PREFETCH_RUN(is486 ? 3 : 4, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}

static int opDAA(uint32_t fetchdat) {
        uint16_t tempw;
        int high;

        flags_rebuild();
        high = (cpu_state.flags & C_FLAG) || (AL > 0x99); /*the high digit is judged on AL as it was*/
        if ((cpu_state.flags & A_FLAG) || ((AL & 0xf) > 9)) {
                int tempi = ((uint16_t)AL) + 6;
                AL += 6;
                cpu_state.flags |= A_FLAG;
                if (tempi & 0x100)
                        cpu_state.flags |= C_FLAG;
        }
        if (high) {
                AL += 0x60;
                cpu_state.flags |= C_FLAG;
        }

        tempw = cpu_state.flags & (C_FLAG | A_FLAG);
        setznp8(AL);
        flags_rebuild();
        cpu_state.flags |= tempw;
        CLOCK_CYCLES(4);
        PREFETCH_RUN(4, 1, -1, 0, 0, 0, 0, 0);

        return 0;
}

static int opDAS(uint32_t fetchdat) {
        uint16_t tempw;
        int high;

        flags_rebuild();
        high = (cpu_state.flags & C_FLAG) || (AL > 0x99); /*the high digit is judged on AL as it was*/
        if ((cpu_state.flags & A_FLAG) || ((AL & 0xf) > 9)) {
                int tempi = ((uint16_t)AL) - 6;
                AL -= 6;
                cpu_state.flags |= A_FLAG;
                if (tempi & 0x100)
                        cpu_state.flags |= C_FLAG;
        }
        if (high) {
                AL -= 0x60;
                cpu_state.flags |= C_FLAG;
        }

        tempw = cpu_state.flags & (C_FLAG | A_FLAG);
        setznp8(AL);
        flags_rebuild();
        cpu_state.flags |= tempw;
        CLOCK_CYCLES(4);
        PREFETCH_RUN(4, 1, -1, 0, 0, 0, 0, 0);

        return 0;
}

#endif /* _X86_OPS_BCD_H_ */
