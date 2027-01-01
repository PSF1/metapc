/*
  Dynarec C plugin for MetaPC: a copy of includes/private/cpu/x87_ops_loadstore.h of PCem,
  compiled by MetaPC when the machine starts (see README.md here).

  Original code (PCem, https://pcem-emulator.co.uk/):
    Copyright (C) 2007-2020 Sarah Walker and Contributors
    Copyright (C) 2021-2026 Michael Manley, Sarah Walker and Contributors

  MetaPC changes:
    Copyright (C) 2026, 2027 Pedro A. Pelaez

  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef _X87_OPS_LOADSTORE_H_
#define _X87_OPS_LOADSTORE_H_
static int opFILDiw_a16(uint32_t fetchdat) {
        int16_t temp;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FILDw %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", (double)temp);
        x87_push((double)temp);
        CLOCK_CYCLES(x87_timings.fild_16);
        return 0;
}
static int opFILDiw_a32(uint32_t fetchdat) {
        int16_t temp;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FILDw %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp = geteaw();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", (double)temp);
        x87_push((double)temp);
        CLOCK_CYCLES(x87_timings.fild_16);
        return 0;
}

static int opFISTiw_a16(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTw %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 16);
        seteaw((int16_t)temp64);
        CLOCK_CYCLES(x87_timings.fist_16);
        return cpu_state.abrt;
}
static int opFISTiw_a32(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTw %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 16);
        seteaw((int16_t)temp64);
        CLOCK_CYCLES(x87_timings.fist_16);
        return cpu_state.abrt;
}

static int opFISTPiw_a16(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTw %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 16);
        seteaw((int16_t)temp64);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fist_16);
        return 0;
}
static int opFISTPiw_a32(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTw %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 16);
        seteaw((int16_t)temp64);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fist_16);
        return 0;
}

static int opFILDiq_a16(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FILDl %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = geteaq();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f  %08X %08X\n", (double)temp64, readmeml(easeg, cpu_state.eaaddr),
                      readmeml(easeg, cpu_state.eaaddr + 4));
        x87_push((double)temp64);
        cpu_state.MM[cpu_state.TOP & 7].q = temp64;
        cpu_state.tag[cpu_state.TOP & 7] = TAG_VALID | TAG_UINT64;

        CLOCK_CYCLES(x87_timings.fild_64);
        return 0;
}
static int opFILDiq_a32(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FILDl %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = geteaq();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f  %08X %08X\n", (double)temp64, readmeml(easeg, cpu_state.eaaddr),
                      readmeml(easeg, cpu_state.eaaddr + 4));
        x87_push((double)temp64);
        cpu_state.MM[cpu_state.TOP & 7].q = temp64;
        cpu_state.tag[cpu_state.TOP & 7] = TAG_VALID | TAG_UINT64;

        CLOCK_CYCLES(x87_timings.fild_64);
        return 0;
}

/* Packed BCD: 18 digits in 9 bytes, and a byte with the sign */
#define X87_BCD_MAX 999999999999999999ll

static inline void x87_load_bcd() {
        uint64_t digits = readmemq(easeg, cpu_state.eaaddr);
        uint16_t top = readmemw(easeg, cpu_state.eaaddr + 8);
        int64_t n = ((top >> 4) & 0xf) * 10 + (top & 0xf);
        int c;

        if (cpu_state.abrt)
                return;
        for (c = 60; c >= 0; c -= 4)
                n = n * 10 + ((digits >> c) & 0xf);
        x87_push(top & 0x8000 ? -(double)n : (double)n); /* -0 is one */
        if (n > (1ll << 53)) { /* more than a double holds: as FILD m64 */
                cpu_state.MM[cpu_state.TOP & 7].q = top & 0x8000 ? -n : n;
                cpu_state.tag[cpu_state.TOP & 7] = TAG_VALID | TAG_UINT64;
        }
}

/* Rounded as the control word says. What does not fit in 18 digits, and a
   NaN, give the BCD indefinite. */
static inline void x87_store_bcd() {
        x87_td d;
        int64_t n;
        uint64_t digits = 0;
        uint16_t top;
        int c;

        d.d = ST(0);
        top = d.i >> 63 ? 0x8000 : 0;
        if (cpu_state.tag[cpu_state.TOP & 7] & TAG_UINT64)
                n = cpu_state.MM[cpu_state.TOP & 7].q;
        else
                n = x87_fist(d.d, 64);
        if (n > X87_BCD_MAX || n < -X87_BCD_MAX) {
                digits = 0xc000000000000000ull;
                top = 0xffff;
        } else {
                if (n < 0)
                        n = -n;
                for (c = 0; c < 64; c += 4, n /= 10)
                        digits |= (uint64_t)(n % 10) << c;
                top |= (n / 10) << 4 | (n % 10);
        }
        writememl(easeg, cpu_state.eaaddr, digits);
        writememl(easeg, cpu_state.eaaddr + 4, digits >> 32);
        writememw(easeg, cpu_state.eaaddr + 8, top);
}

static int FBLD_a16(uint32_t fetchdat) {
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FBLD %08X:%08X\n", easeg, cpu_state.eaaddr);
        x87_load_bcd();
        if (cpu_state.abrt)
                return 1;
        CLOCK_CYCLES(x87_timings.fbld);
        return 0;
}
static int FBLD_a32(uint32_t fetchdat) {
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FBLD %08X:%08X\n", easeg, cpu_state.eaaddr);
        x87_load_bcd();
        if (cpu_state.abrt)
                return 1;
        CLOCK_CYCLES(x87_timings.fbld);
        return 0;
}
static int FBSTP_a16(uint32_t fetchdat) {
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FBSTP %08X:%08X\n", easeg, cpu_state.eaaddr);
        x87_store_bcd();
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fbstp);
        return 0;
}
static int FBSTP_a32(uint32_t fetchdat) {
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FBSTP %08X:%08X\n", easeg, cpu_state.eaaddr);
        x87_store_bcd();
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fbstp);
        return 0;
}

static int FISTPiq_a16(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTPl %08X:%08X\n", easeg, cpu_state.eaaddr);
        if (cpu_state.tag[cpu_state.TOP & 7] & TAG_UINT64)
                temp64 = cpu_state.MM[cpu_state.TOP & 7].q;
        else
                temp64 = x87_fist(ST(0), 64);
        seteaq(temp64);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fist_64);
        return 0;
}
static int FISTPiq_a32(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTPl %08X:%08X\n", easeg, cpu_state.eaaddr);
        if (cpu_state.tag[cpu_state.TOP & 7] & TAG_UINT64)
                temp64 = cpu_state.MM[cpu_state.TOP & 7].q;
        else
                temp64 = x87_fist(ST(0), 64);
        seteaq(temp64);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fist_64);
        return 0;
}

static int opFILDil_a16(uint32_t fetchdat) {
        int32_t templ;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FILDs %08X:%08X\n", easeg, cpu_state.eaaddr);
        templ = geteal();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f %08X %i\n", (double)templ, templ, templ);
        x87_push((double)templ);
        CLOCK_CYCLES(x87_timings.fild_32);
        return 0;
}
static int opFILDil_a32(uint32_t fetchdat) {
        int32_t templ;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FILDs %08X:%08X\n", easeg, cpu_state.eaaddr);
        templ = geteal();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f %08X %i\n", (double)templ, templ, templ);
        x87_push((double)templ);
        CLOCK_CYCLES(x87_timings.fild_32);
        return 0;
}

static int opFISTil_a16(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 32);
        seteal((int32_t)temp64);
        CLOCK_CYCLES(x87_timings.fist_32);
        return cpu_state.abrt;
}
static int opFISTil_a32(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 32);
        seteal((int32_t)temp64);
        CLOCK_CYCLES(x87_timings.fist_32);
        return cpu_state.abrt;
}

static int opFISTPil_a16(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 32);
        seteal((int32_t)temp64);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fist_32);
        return 0;
}
static int opFISTPil_a32(uint32_t fetchdat) {
        int64_t temp64;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FISTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        temp64 = x87_fist(ST(0), 32);
        seteal((int32_t)temp64);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fist_32);
        return 0;
}

static int opFLDe_a16(uint32_t fetchdat) {
        double t;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FLDe %08X:%08X\n", easeg, cpu_state.eaaddr);
        t = x87_ld80();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", t);
        x87_push(t);
        CLOCK_CYCLES(x87_timings.fld_80);
        return 0;
}
static int opFLDe_a32(uint32_t fetchdat) {
        double t;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FLDe %08X:%08X\n", easeg, cpu_state.eaaddr);
        t = x87_ld80();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", t);
        x87_push(t);
        CLOCK_CYCLES(x87_timings.fld_80);
        return 0;
}

static int opFSTPe_a16(uint32_t fetchdat) {
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FSTPe %08X:%08X\n", easeg, cpu_state.eaaddr);
        x87_st80(ST(0));
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fst_80);
        return 0;
}
static int opFSTPe_a32(uint32_t fetchdat) {
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FSTPe %08X:%08X\n", easeg, cpu_state.eaaddr);
        x87_st80(ST(0));
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fst_80);
        return 0;
}

static int opFLDd_a16(uint32_t fetchdat) {
        x87_td t;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FLDd %08X:%08X\n", easeg, cpu_state.eaaddr);
        t.i = geteaq();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", t.d);
        x87_push(t.d);
        CLOCK_CYCLES(x87_timings.fld_64);
        return 0;
}
static int opFLDd_a32(uint32_t fetchdat) {
        x87_td t;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FLDd %08X:%08X\n", easeg, cpu_state.eaaddr);
        t.i = geteaq();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", t.d);
        x87_push(t.d);
        CLOCK_CYCLES(x87_timings.fld_64);
        return 0;
}

static int opFSTd_a16(uint32_t fetchdat) {
        x87_td t;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 7);
        if (fplog)
                pclog("FSTd %08X:%08X\n", easeg, cpu_state.eaaddr);
        t.d = ST(0);
        seteaq(t.i);
        CLOCK_CYCLES(x87_timings.fst_64);
        return cpu_state.abrt;
}
static int opFSTd_a32(uint32_t fetchdat) {
        x87_td t;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 7);
        if (fplog)
                pclog("FSTd %08X:%08X\n", easeg, cpu_state.eaaddr);
        t.d = ST(0);
        seteaq(t.i);
        CLOCK_CYCLES(x87_timings.fst_64);
        return cpu_state.abrt;
}

static int opFSTPd_a16(uint32_t fetchdat) {
        x87_td t;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 7);
        if (fplog)
                pclog("FSTd %08X:%08X\n", easeg, cpu_state.eaaddr);
        t.d = ST(0);
        seteaq(t.i);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fst_64);
        return 0;
}
static int opFSTPd_a32(uint32_t fetchdat) {
        x87_td t;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        CHECK_WRITE(cpu_state.ea_seg, cpu_state.eaaddr, cpu_state.eaaddr + 7);
        if (fplog)
                pclog("FSTd %08X:%08X\n", easeg, cpu_state.eaaddr);
        t.d = ST(0);
        seteaq(t.i);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fst_64);
        return 0;
}

static int opFLDs_a16(uint32_t fetchdat) {
        x87_ts ts;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FLDs %08X:%08X\n", easeg, cpu_state.eaaddr);
        ts.i = geteal();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", ts.s);
        x87_push((double)ts.s);
        CLOCK_CYCLES(x87_timings.fld_32);
        return 0;
}
static int opFLDs_a32(uint32_t fetchdat) {
        x87_ts ts;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_READ(cpu_state.ea_seg);
        if (fplog)
                pclog("FLDs %08X:%08X\n", easeg, cpu_state.eaaddr);
        ts.i = geteal();
        if (cpu_state.abrt)
                return 1;
        if (fplog)
                pclog("  %f\n", ts.s);
        x87_push((double)ts.s);
        CLOCK_CYCLES(x87_timings.fld_32);
        return 0;
}

static int opFSTs_a16(uint32_t fetchdat) {
        x87_ts ts;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FSTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        ts.s = (float)ST(0);
        seteal(ts.i);
        CLOCK_CYCLES(x87_timings.fst_32);
        return cpu_state.abrt;
}
static int opFSTs_a32(uint32_t fetchdat) {
        x87_ts ts;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FSTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        ts.s = (float)ST(0);
        seteal(ts.i);
        CLOCK_CYCLES(x87_timings.fst_32);
        return cpu_state.abrt;
}

static int opFSTPs_a16(uint32_t fetchdat) {
        x87_ts ts;
        FP_ENTER();
        fetch_ea_16(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FSTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        ts.s = (float)ST(0);
        seteal(ts.i);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fst_32);
        return 0;
}
static int opFSTPs_a32(uint32_t fetchdat) {
        x87_ts ts;
        FP_ENTER();
        fetch_ea_32(fetchdat);
        SEG_CHECK_WRITE(cpu_state.ea_seg);
        if (fplog)
                pclog("FSTs %08X:%08X\n", easeg, cpu_state.eaaddr);
        ts.s = (float)ST(0);
        seteal(ts.i);
        if (cpu_state.abrt)
                return 1;
        x87_pop();
        CLOCK_CYCLES(x87_timings.fst_32);
        return 0;
}

#endif /* _X87_OPS_LOADSTORE_H_ */
