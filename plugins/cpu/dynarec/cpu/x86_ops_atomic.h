/*
  Dynarec C plugin for MetaPC: a copy of includes/private/cpu/x86_ops_atomic.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026, 2027 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _X86_OPS_ATOMIC_H_
#define _X86_OPS_ATOMIC_H_
static int opCMPXCHG_b_a16(uint32_t fetchdat) {
        uint8_t temp, temp2 = AL;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteab();
        if (cpu_state.abrt)
                return 1;
        if (AL == temp) {
                uint8_t *locked = LOCKED_RAM(uint8_t);

                if (!locked) {
                        seteab(getr8(cpu_reg));
                } else if (!__atomic_compare_exchange_n(locked, &temp, (uint8_t)(getr8(cpu_reg)), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                        AL = temp; /*changed meanwhile: as if it had not matched (MetaPC)*/
        } else
                AL = temp;
        if (cpu_state.abrt)
                return 1;
        setsub8(temp2, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 6 : 10);
        return 0;
}
static int opCMPXCHG_b_a32(uint32_t fetchdat) {
        uint8_t temp, temp2 = AL;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteab();
        if (cpu_state.abrt)
                return 1;
        if (AL == temp) {
                uint8_t *locked = LOCKED_RAM(uint8_t);

                if (!locked) {
                        seteab(getr8(cpu_reg));
                } else if (!__atomic_compare_exchange_n(locked, &temp, (uint8_t)(getr8(cpu_reg)), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                        AL = temp; /*changed meanwhile: as if it had not matched (MetaPC)*/
        } else
                AL = temp;
        if (cpu_state.abrt)
                return 1;
        setsub8(temp2, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 6 : 10);
        return 0;
}

static int opCMPXCHG_w_a16(uint32_t fetchdat) {
        uint16_t temp, temp2 = AX;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        if (AX == temp) {
                uint16_t *locked = LOCKED_RAM(uint16_t);

                if (!locked) {
                        seteaw(cpu_state.regs[cpu_reg].w);
                } else if (!__atomic_compare_exchange_n(locked, &temp, (uint16_t)(cpu_state.regs[cpu_reg].w), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                        AX = temp; /*changed meanwhile: as if it had not matched (MetaPC)*/
        } else
                AX = temp;
        if (cpu_state.abrt)
                return 1;
        setsub16(temp2, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 6 : 10);
        return 0;
}
static int opCMPXCHG_w_a32(uint32_t fetchdat) {
        uint16_t temp, temp2 = AX;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        if (AX == temp) {
                uint16_t *locked = LOCKED_RAM(uint16_t);

                if (!locked) {
                        seteaw(cpu_state.regs[cpu_reg].w);
                } else if (!__atomic_compare_exchange_n(locked, &temp, (uint16_t)(cpu_state.regs[cpu_reg].w), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                        AX = temp; /*changed meanwhile: as if it had not matched (MetaPC)*/
        } else
                AX = temp;
        if (cpu_state.abrt)
                return 1;
        setsub16(temp2, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 6 : 10);
        return 0;
}

static int opCMPXCHG_l_a16(uint32_t fetchdat) {
        uint32_t temp, temp2 = EAX;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        if (cpu_state.abrt)
                return 1;
        if (EAX == temp) {
                uint32_t *locked = LOCKED_RAM(uint32_t);

                if (!locked) {
                        seteal(cpu_state.regs[cpu_reg].l);
                } else if (!__atomic_compare_exchange_n(locked, &temp, (uint32_t)(cpu_state.regs[cpu_reg].l), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                        EAX = temp; /*changed meanwhile: as if it had not matched (MetaPC)*/
        } else
                EAX = temp;
        if (cpu_state.abrt)
                return 1;
        setsub32(temp2, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 6 : 10);
        return 0;
}
static int opCMPXCHG_l_a32(uint32_t fetchdat) {
        uint32_t temp, temp2 = EAX;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        if (cpu_state.abrt)
                return 1;
        if (EAX == temp) {
                uint32_t *locked = LOCKED_RAM(uint32_t);

                if (!locked) {
                        seteal(cpu_state.regs[cpu_reg].l);
                } else if (!__atomic_compare_exchange_n(locked, &temp, (uint32_t)(cpu_state.regs[cpu_reg].l), 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST))
                        EAX = temp; /*changed meanwhile: as if it had not matched (MetaPC)*/
        } else
                EAX = temp;
        if (cpu_state.abrt)
                return 1;
        setsub32(temp2, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 6 : 10);
        return 0;
}

static int opCMPXCHG8B_a16(uint32_t fetchdat) {
        uint32_t temp, temp_hi, temp2 = EAX, temp2_hi = EDX;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 0;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod == 3) { /*memory only*/
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 0;
        }
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        temp_hi = readmeml(easeg, cpu_state.eaaddr + 4);
        if (cpu_state.abrt)
                return 0;
        if (EAX == temp && EDX == temp_hi) {
                uint64_t *locked = LOCKED_RAM(uint64_t);
                uint64_t was = temp | ((uint64_t)temp_hi << 32);

                if (!locked) {
                        seteal(EBX);
                        writememl(easeg, cpu_state.eaaddr + 4, ECX);
                } else if (!__atomic_compare_exchange_n(locked, &was, EBX | ((uint64_t)ECX << 32), 0, __ATOMIC_SEQ_CST,
                                                        __ATOMIC_SEQ_CST)) {
                        /*changed meanwhile: as if it had not matched (MetaPC)*/
                        temp = (uint32_t)was;
                        temp_hi = (uint32_t)(was >> 32);
                        EAX = temp;
                        EDX = temp_hi;
                }
        } else {
                EAX = temp;
                EDX = temp_hi;
        }
        if (cpu_state.abrt)
                return 0;
        flags_rebuild();
        if (temp == temp2 && temp_hi == temp2_hi)
                cpu_state.flags |= Z_FLAG;
        else
                cpu_state.flags &= ~Z_FLAG;
        cycles -= (cpu_mod == 3) ? 6 : 10;
        return 0;
}
static int opCMPXCHG8B_a32(uint32_t fetchdat) {
        uint32_t temp, temp_hi, temp2 = EAX, temp2_hi = EDX;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 0;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod == 3) { /*memory only*/
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 0;
        }
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        temp_hi = readmeml(easeg, cpu_state.eaaddr + 4);
        if (cpu_state.abrt)
                return 0;
        if (EAX == temp && EDX == temp_hi) {
                uint64_t *locked = LOCKED_RAM(uint64_t);
                uint64_t was = temp | ((uint64_t)temp_hi << 32);

                if (!locked) {
                        seteal(EBX);
                        writememl(easeg, cpu_state.eaaddr + 4, ECX);
                } else if (!__atomic_compare_exchange_n(locked, &was, EBX | ((uint64_t)ECX << 32), 0, __ATOMIC_SEQ_CST,
                                                        __ATOMIC_SEQ_CST)) {
                        /*changed meanwhile: as if it had not matched (MetaPC)*/
                        temp = (uint32_t)was;
                        temp_hi = (uint32_t)(was >> 32);
                        EAX = temp;
                        EDX = temp_hi;
                }
        } else {
                EAX = temp;
                EDX = temp_hi;
        }
        if (cpu_state.abrt)
                return 0;
        flags_rebuild();
        if (temp == temp2 && temp_hi == temp2_hi)
                cpu_state.flags |= Z_FLAG;
        else
                cpu_state.flags &= ~Z_FLAG;
        cycles -= (cpu_mod == 3) ? 6 : 10;
        return 0;
}

static int opXADD_b_a16(uint32_t fetchdat) {
        uint8_t temp;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteab();
        if (cpu_state.abrt)
                return 1;
        {
                uint8_t *locked = LOCKED_RAM(uint8_t);

                if (locked)
                        temp = __atomic_fetch_add(locked, (uint8_t)(getr8(cpu_reg)), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteab(temp + getr8(cpu_reg));
        }
        if (cpu_state.abrt)
                return 1;
        setadd8(temp, getr8(cpu_reg));
        setr8(cpu_reg, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 4);
        return 0;
}
static int opXADD_b_a32(uint32_t fetchdat) {
        uint8_t temp;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteab();
        if (cpu_state.abrt)
                return 1;
        {
                uint8_t *locked = LOCKED_RAM(uint8_t);

                if (locked)
                        temp = __atomic_fetch_add(locked, (uint8_t)(getr8(cpu_reg)), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteab(temp + getr8(cpu_reg));
        }
        if (cpu_state.abrt)
                return 1;
        setadd8(temp, getr8(cpu_reg));
        setr8(cpu_reg, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 4);
        return 0;
}

static int opXADD_w_a16(uint32_t fetchdat) {
        uint16_t temp;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        {
                uint16_t *locked = LOCKED_RAM(uint16_t);

                if (locked)
                        temp = __atomic_fetch_add(locked, (uint16_t)(cpu_state.regs[cpu_reg].w), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteaw(temp + cpu_state.regs[cpu_reg].w);
        }
        if (cpu_state.abrt)
                return 1;
        setadd16(temp, cpu_state.regs[cpu_reg].w);
        cpu_state.regs[cpu_reg].w = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 4);
        return 0;
}
static int opXADD_w_a32(uint32_t fetchdat) {
        uint16_t temp;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        {
                uint16_t *locked = LOCKED_RAM(uint16_t);

                if (locked)
                        temp = __atomic_fetch_add(locked, (uint16_t)(cpu_state.regs[cpu_reg].w), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteaw(temp + cpu_state.regs[cpu_reg].w);
        }
        if (cpu_state.abrt)
                return 1;
        setadd16(temp, cpu_state.regs[cpu_reg].w);
        cpu_state.regs[cpu_reg].w = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 4);
        return 0;
}

static int opXADD_l_a16(uint32_t fetchdat) {
        uint32_t temp;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        if (cpu_state.abrt)
                return 1;
        {
                uint32_t *locked = LOCKED_RAM(uint32_t);

                if (locked)
                        temp = __atomic_fetch_add(locked, (uint32_t)(cpu_state.regs[cpu_reg].l), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteal(temp + cpu_state.regs[cpu_reg].l);
        }
        if (cpu_state.abrt)
                return 1;
        setadd32(temp, cpu_state.regs[cpu_reg].l);
        cpu_state.regs[cpu_reg].l = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 4);
        return 0;
}
static int opXADD_l_a32(uint32_t fetchdat) {
        uint32_t temp;
        if (!is486) {
                cpu_state.pc = cpu_state.oldpc;
                x86illegal();
                return 1;
        }
        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        if (cpu_state.abrt)
                return 1;
        {
                uint32_t *locked = LOCKED_RAM(uint32_t);

                if (locked)
                        temp = __atomic_fetch_add(locked, (uint32_t)(cpu_state.regs[cpu_reg].l), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteal(temp + cpu_state.regs[cpu_reg].l);
        }
        if (cpu_state.abrt)
                return 1;
        setadd32(temp, cpu_state.regs[cpu_reg].l);
        cpu_state.regs[cpu_reg].l = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 4);
        return 0;
}

#endif /* _X86_OPS_ATOMIC_H_ */
