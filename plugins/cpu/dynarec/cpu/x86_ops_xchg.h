/*
  Dynarec C plugin for MetaPC: a copy of includes/private/cpu/x86_ops_xchg.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026, 2027 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _X86_OPS_XCHG_H_
#define _X86_OPS_XCHG_H_
static int opXCHG_b_a16_unlocked(uint32_t fetchdat) {
        uint8_t temp;

        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteab();
        if (cpu_state.abrt)
                return 1;
        {
                uint8_t *locked = LOCKED_RAM(uint8_t);

                if (locked)
                        temp = __atomic_exchange_n(locked, (uint8_t)(getr8(cpu_reg)), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteab(getr8(cpu_reg));
        }
        if (cpu_state.abrt)
                return 1;
        setr8(cpu_reg, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 5);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
        return 0;
}
static int opXCHG_b_a32_unlocked(uint32_t fetchdat) {
        uint8_t temp;

        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteab();
        if (cpu_state.abrt)
                return 1;
        {
                uint8_t *locked = LOCKED_RAM(uint8_t);

                if (locked)
                        temp = __atomic_exchange_n(locked, (uint8_t)(getr8(cpu_reg)), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteab(getr8(cpu_reg));
        }
        if (cpu_state.abrt)
                return 1;
        setr8(cpu_reg, temp);
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 5);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
        return 0;
}

static int opXCHG_w_a16_unlocked(uint32_t fetchdat) {
        uint16_t temp;

        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        {
                uint16_t *locked = LOCKED_RAM(uint16_t);

                if (locked)
                        temp = __atomic_exchange_n(locked, (uint16_t)(cpu_state.regs[cpu_reg].w), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteaw(cpu_state.regs[cpu_reg].w);
        }
        if (cpu_state.abrt)
                return 1;
        cpu_state.regs[cpu_reg].w = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 5);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 0);
        return 0;
}
static int opXCHG_w_a32_unlocked(uint32_t fetchdat) {
        uint16_t temp;

        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        {
                uint16_t *locked = LOCKED_RAM(uint16_t);

                if (locked)
                        temp = __atomic_exchange_n(locked, (uint16_t)(cpu_state.regs[cpu_reg].w), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteaw(cpu_state.regs[cpu_reg].w);
        }
        if (cpu_state.abrt)
                return 1;
        cpu_state.regs[cpu_reg].w = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 5);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0, 1);
        return 0;
}

static int opXCHG_l_a16_unlocked(uint32_t fetchdat) {
        uint32_t temp;

        fetch_ea_16(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        if (cpu_state.abrt)
                return 1;
        {
                uint32_t *locked = LOCKED_RAM(uint32_t);

                if (locked)
                        temp = __atomic_exchange_n(locked, (uint32_t)(cpu_state.regs[cpu_reg].l), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteal(cpu_state.regs[cpu_reg].l);
        }
        if (cpu_state.abrt)
                return 1;
        cpu_state.regs[cpu_reg].l = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 5);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 0);
        return 0;
}
static int opXCHG_l_a32_unlocked(uint32_t fetchdat) {
        uint32_t temp;

        fetch_ea_32(fetchdat);
        if (cpu_mod != 3)
                SEG_CHECK_WRITE(cpu_state.ea_seg);
        temp = geteal();
        if (cpu_state.abrt)
                return 1;
        {
                uint32_t *locked = LOCKED_RAM(uint32_t);

                if (locked)
                        temp = __atomic_exchange_n(locked, (uint32_t)(cpu_state.regs[cpu_reg].l), __ATOMIC_SEQ_CST); /*(MetaPC)*/
                else
                        seteal(cpu_state.regs[cpu_reg].l);
        }
        if (cpu_state.abrt)
                return 1;
        cpu_state.regs[cpu_reg].l = temp;
        CLOCK_CYCLES((cpu_mod == 3) ? 3 : 5);
        PREFETCH_RUN((cpu_mod == 3) ? 3 : 5, 2, rmdat, 0, (cpu_mod == 3) ? 0 : 1, 0, (cpu_mod == 3) ? 0 : 1, 1);
        return 0;
}

/*XCHG with memory is a locked instruction: on a multiprocessor board whose CPUs run on their own
  threads it runs under the bus lock (cpu_irq.h). (MetaPC)*/
#define XCHG_LOCKED(name)                                                                                                        \
        static int name(uint32_t fetchdat) {                                                                                     \
                int ret;                                                                                                         \
                                                                                                                                 \
                if (!smp_lock_ops)                                                                                               \
                        return name##_unlocked(fetchdat);                                                                        \
                smp_bus_lock();                                                                                                  \
                cpu_lock_rmw.bus = 1;                                                                                            \
                ret = name##_unlocked(fetchdat);                                                                                 \
                LOCK_RAM_DONE();                                                                                                 \
                smp_bus_unlock();                                                                                                \
                return ret;                                                                                                      \
        }
XCHG_LOCKED(opXCHG_b_a16)
XCHG_LOCKED(opXCHG_b_a32)
XCHG_LOCKED(opXCHG_w_a16)
XCHG_LOCKED(opXCHG_w_a32)
XCHG_LOCKED(opXCHG_l_a16)
XCHG_LOCKED(opXCHG_l_a32)

static int opXCHG_AX_BX(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = BX;
        BX = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_AX_CX(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = CX;
        CX = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_AX_DX(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = DX;
        DX = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_AX_SI(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = SI;
        SI = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_AX_DI(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = DI;
        DI = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_AX_BP(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = BP;
        BP = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_AX_SP(uint32_t fetchdat) {
        uint16_t temp = AX;
        AX = SP;
        SP = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}

static int opXCHG_EAX_EBX(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = EBX;
        EBX = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_EAX_ECX(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = ECX;
        ECX = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_EAX_EDX(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = EDX;
        EDX = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_EAX_ESI(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = ESI;
        ESI = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_EAX_EDI(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = EDI;
        EDI = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_EAX_EBP(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = EBP;
        EBP = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}
static int opXCHG_EAX_ESP(uint32_t fetchdat) {
        uint32_t temp = EAX;
        EAX = ESP;
        ESP = temp;
        CLOCK_CYCLES(3);
        PREFETCH_RUN(3, 1, -1, 0, 0, 0, 0, 0);
        return 0;
}

#define opBSWAP(reg)                                                                                                             \
        static int opBSWAP_##reg(uint32_t fetchdat) {                                                                            \
                ILLEGAL_ON(!is486);                                                                                              \
                reg = (reg >> 24) | ((reg >> 8) & 0xff00) | ((reg << 8) & 0xff0000) | ((reg << 24) & 0xff000000);                \
                CLOCK_CYCLES(1);                                                                                                 \
                PREFETCH_RUN(1, 1, -1, 0, 0, 0, 0, 0);                                                                           \
                return 0;                                                                                                        \
        }

opBSWAP(EAX) opBSWAP(EBX) opBSWAP(ECX) opBSWAP(EDX) opBSWAP(ESI) opBSWAP(EDI) opBSWAP(EBP) opBSWAP(ESP)

#endif /* _X86_OPS_XCHG_H_ */
