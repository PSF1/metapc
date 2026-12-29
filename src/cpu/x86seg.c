//#if 0
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include "ibm.h"
#include "mem.h"
#include "x86.h"
#include "x86_flags.h"
#include "386_common.h"
#include "cpu.h"
#include "config.h"
#include "paths.h"
#include "i440bx.h"
#include "logging-internal.h"

/*Controls whether the accessed bit in a descriptor is set when CS is loaded.*/
#define CS_ACCESSED

/*Controls whether the accessed bit in a descriptor is set when a data or stack
  selector is loaded.*/
#define SEL_ACCESSED
int stimes = 0;
int dtimes = 0;
int btimes = 0;
extern int is486;
/*abrt_error, cgate16, cgate32, intgatesize: per CPU (cpu_ctx.h)*/

#define breaknullsegs 0


static void taskswitch(uint16_t seg, uint16_t *segdat, int ext);
void PUSHW(uint16_t v);
void PUSHL(uint32_t v);

/*NOT PRESENT is INT 0B
  GPF is INT 0D*/

void x86abort(const char *format, ...) {
        va_list ap;
        va_start(ap, format);
        error(format, ap);
        va_end(ap);
        dumpregs();
        pclog_end();
        exit(-1);
}

static void seg_reset(x86seg *s) {
        s->access = (0 << 5) | 2;
        s->access2 = 0;
        s->limit = 0xFFFF;
        s->limit_low = 0;
        s->limit_high = 0xffff;
        if (s == &cpu_state.seg_cs) {
                // TODO - When the PC is reset, initialization of the CS descriptor must be like the annotated line below.
                // s->base = AT ? (cpu_16bitbus ? 0xFF0000 : 0xFFFF0000) : 0xFFFF0;
                s->base = AT ? 0xF0000 : 0xFFFF0;
                s->seg = AT ? 0xF000 : 0xFFFF;
        } else {
                s->base = 0;
                s->seg = 0;
        }
}

void x86seg_reset() {
        seg_reset(&cpu_state.seg_cs);
        seg_reset(&cpu_state.seg_ds);
        seg_reset(&cpu_state.seg_es);
        seg_reset(&cpu_state.seg_fs);
        seg_reset(&cpu_state.seg_gs);
        seg_reset(&cpu_state.seg_ss);
}

/*What a far transfer changes before it can still fail (a page fault on the
  new stack): the exception handler must find the CPU as the instruction
  found it.*/
typedef struct seg_state_t {
        x86seg seg_cs, seg_ss, seg_ds, seg_es, seg_fs, seg_gs;
        uint32_t esp, use32_, pc;
        uint16_t flags, eflags, status;
        int stack32_, oldcpl_;
} seg_state_t;

static void seg_state_save(seg_state_t *st) {
        st->seg_cs = cpu_state.seg_cs;
        st->seg_ss = cpu_state.seg_ss;
        st->seg_ds = cpu_state.seg_ds;
        st->seg_es = cpu_state.seg_es;
        st->seg_fs = cpu_state.seg_fs;
        st->seg_gs = cpu_state.seg_gs;
        st->esp = ESP;
        st->pc = cpu_state.pc;
        st->flags = cpu_state.flags;
        st->eflags = cpu_state.eflags;
        st->status = cpu_cur_status;
        st->use32_ = use32;
        st->stack32_ = stack32;
        st->oldcpl_ = oldcpl;
}

static void seg_state_restore(const seg_state_t *st) {
        cpu_state.seg_cs = st->seg_cs;
        cpu_state.seg_ss = st->seg_ss;
        cpu_state.seg_ds = st->seg_ds;
        cpu_state.seg_es = st->seg_es;
        cpu_state.seg_fs = st->seg_fs;
        cpu_state.seg_gs = st->seg_gs;
        ESP = st->esp;
        cpu_state.pc = st->pc;
        cpu_state.flags = st->flags;
        cpu_state.eflags = st->eflags;
        cpu_cur_status = st->status;
        use32 = st->use32_;
        stack32 = st->stack32_;
        cpl_override = 0;
        /*Pages of the supervisor may have been cached meanwhile*/
        if (st->oldcpl_ == 3 && oldcpl != 3)
                flushmmucache_cr3();
        oldcpl = st->oldcpl_;
}

/*Raise the exception x86_abrt, with the error code abrt_error. An exception
  while it is raised is raised in its place, or is a double fault, or after a
  double fault resets the CPU: cpu_state.abrt is 0 when this returns.*/
void x86_doabrt(int x86_abrt) {
        cpu_state.pc = cpu_state.oldpc;
        cpu_state.seg_cs.access = oldcpl << 5;

        if (!(msw & 1)) {
                uint32_t addr = (x86_abrt << 2) + idt.base;
                if (stack32) {
                        writememw(ss, ESP - 2, cpu_state.flags);
                        writememw(ss, ESP - 4, CS);
                        writememw(ss, ESP - 6, cpu_state.pc);
                        ESP -= 6;
                } else {
                        writememw(ss, ((SP - 2) & 0xFFFF), cpu_state.flags);
                        writememw(ss, ((SP - 4) & 0xFFFF), CS);
                        writememw(ss, ((SP - 6) & 0xFFFF), cpu_state.pc);
                        SP -= 6;
                }

                cpu_state.flags &= ~I_FLAG;
                cpu_state.flags &= ~T_FLAG;
                cpu_state.pc = readmemw(0, addr);
                loadcs(readmemw(0, addr + 2));
                return;
        }

        while (1) {
                uint16_t error = abrt_error;
                uint16_t old_tr = tr.seg;
                seg_state_t st;
                int second;

                seg_state_save(&st);
                pmodeint(x86_abrt, 0);
                if (x86_was_reset)
                        return;
                if (!cpu_state.abrt) {
                        cpl_override = 1;
                        if (intgatesize == 16)
                                PUSHW(error);
                        else
                                PUSHL(error);
                        cpl_override = 0;
                        if (!cpu_state.abrt)
                                return;
                        /*in a new task the exception is the new task's*/
                        if (tr.seg == old_tr)
                                seg_state_restore(&st);
                }

                second = cpu_state.abrt & ABRT_MASK;
                cpu_state.abrt = 0;
                if (x86_abrt == ABRT_DF) {
                        pclog("Triple fault - reset\n");
                        softresetx86();
                        cpu_set_edx();
                        return;
                }
                /*All the exceptions with an error code are contributory but the
                  page fault, which is raised after them as usual*/
                if (second != ABRT_PF || x86_abrt == ABRT_PF) {
                        pclog("Double fault %i\n", ins);
                        x86_abrt = ABRT_DF;
                        abrt_error = 0;
                } else
                        x86_abrt = second;
        }
}
void x86gpf(char *s, uint16_t error) {
        //        pclog("GPF %04X %04x(%08x):%08x\n", error, CS,cs,cpu_state.pc);
        cpu_state.abrt = ABRT_GPF;
        abrt_error = error;
}
void x86gpf_expected(char *s, uint16_t error) {
        //        pclog("GPF_v86 %04X %04x(%08x):%08x\n", error, CS,cs,cpu_state.pc);
        cpu_state.abrt = ABRT_GPF | ABRT_EXPECTED;
        abrt_error = error;
}
void x86ss(char *s, uint16_t error) {
        //        pclog("SS %04X\n", error);
        cpu_state.abrt = ABRT_SS;
        abrt_error = error;
}
void x86ts(char *s, uint16_t error) {
        //        pclog("TS %04X\n", error);
        cpu_state.abrt = ABRT_TS;
        abrt_error = error;
}
void x86np(char *s, uint16_t error) {
        //        pclog("NP %04X : %s\n", error, s);
        cpu_state.abrt = ABRT_NP;
        abrt_error = error;
}

static void set_stack32(int s) {
        stack32 = s;
        if (stack32)
                cpu_cur_status |= CPU_STATUS_STACK32;
        else
                cpu_cur_status &= ~CPU_STATUS_STACK32;
}

static void set_use32(int u) {
        if (u) {
                use32 = 0x300;
                cpu_cur_status |= CPU_STATUS_USE32;
        } else {
                use32 = 0;
                cpu_cur_status &= ~CPU_STATUS_USE32;
        }
}

static void do_seg_load(x86seg *s, uint16_t *segdat) {
        s->limit = segdat[0] | ((segdat[3] & 0xF) << 16);
        s->limit_raw = s->limit;
        if (segdat[3] & 0x80)
                s->limit = (s->limit << 12) | 0xFFF;
        s->base = segdat[1] | ((segdat[2] & 0xFF) << 16);
        if (is386)
                s->base |= ((segdat[3] >> 8) << 24);
        s->access = segdat[2] >> 8;
        s->access2 = segdat[3] & 0xf0;

        if ((segdat[2] & 0x1800) != 0x1000 || !(segdat[2] & (1 << 10))) /*expand-down*/
        {
                s->limit_high = s->limit;
                s->limit_low = 0;
        } else {
                s->limit_high = (segdat[3] & 0x40) ? 0xffffffff : 0xffff;
                s->limit_low = s->limit + 1;
        }
        //        if (output) pclog("SEG : base=%08x limit=%08x low=%08x high=%08x\n", s->base, s->limit, s->limit_low,
        //        s->limit_high);

        if (s == &cpu_state.seg_ds) {
                if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
                        cpu_cur_status &= ~CPU_STATUS_NOTFLATDS;
                else
                        cpu_cur_status |= CPU_STATUS_NOTFLATDS;
        }
        if (s == &cpu_state.seg_ss) {
                if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
                        cpu_cur_status &= ~CPU_STATUS_NOTFLATSS;
                else
                        cpu_cur_status |= CPU_STATUS_NOTFLATSS;
        }
}

/*Load CS with the descriptor segdat, at addr, to run at the ring cpl*/
static void do_cs_load(uint16_t seg, uint16_t *segdat, uint32_t addr, int cpl) {
        do_seg_load(&cpu_state.seg_cs, segdat);
        /*Conforming code runs at the caller's ring, not at its DPL*/
        cpu_state.seg_cs.access = (cpu_state.seg_cs.access & ~(3 << 5)) | (cpl << 5);
        CS = (seg & ~3) | cpl;
        if (CPL == 3 && oldcpl != 3)
                flushmmucache_cr3();
        oldcpl = CPL;
        set_use32(segdat[3] & 0x40);

#ifdef CS_ACCESSED
        cpl_override = 1;
        writememw(0, addr + 4, segdat[2] | 0x100); /*Set accessed bit*/
        cpl_override = 0;
#endif
}

static void do_seg_v86_init(x86seg *s) {
        s->access = (3 << 5) | 2;
        s->access2 = 0;
        s->limit = 0xffff;
        s->limit_low = 0;
        s->limit_high = 0xffff;
}

static void check_seg_valid(x86seg *s) {
        int dpl = (s->access >> 5) & 3;
        int valid = 1;

        if (s->seg & 4) {
                if ((s->seg & ~7) >= ldt.limit) {
                        //                        pclog("Bigger than LDT limit %04X %04X %02X %02X %02X\n", s->seg, ldt.limit,
                        //                        opcode, opcode2, rmdat);
                        valid = 0;
                }
        } else {
                if ((s->seg & ~7) >= gdt.limit) {
                        //                        pclog("Bigger than GDT limit %04X %04X\n", s->seg, gdt.limit);
                        valid = 0;
                }
        }

        switch (s->access & 0x1f) {
        case 0x10:
        case 0x11:
        case 0x12:
        case 0x13: /*Data segments*/
        case 0x14:
        case 0x15:
        case 0x16:
        case 0x17:
        case 0x1A:
        case 0x1B: /*Readable non-conforming code*/
                if ((s->seg & 3) > dpl || (CPL) > dpl) {
                        //                        pclog("Data seg fail - %04X:%08X %04X %i\n", CS, pc, s->seg, dpl);
                        valid = 0;
                        break;
                }
                break;

        case 0x1E:
        case 0x1F: /*Readable conforming code*/
                break;

        default:
                valid = 0;
                break;
        }

        if (!valid)
                loadseg(0, s);
}

int loadseg(uint16_t seg, x86seg *s) {
        uint16_t segdat[4];
        uint32_t addr;
        int dpl;

        if (msw & 1 && !(cpu_state.eflags & VM_FLAG)) {
                //                intcount++;
                if (!(seg & ~3)) {
                        if (s == &cpu_state.seg_ss) {
                                pclog("SS selector = NULL!\n");
                                x86gpf(NULL, 0);
                                return 1;
                                //                                dumpregs();
                                //                                exit(-1);
                        }
                        //                        if (s->base!=-1) pclog("NEW! ");
                        s->seg = seg;
                        s->access = 0;
                        s->base = -1;
                        if (s == &cpu_state.seg_ds)
                                cpu_cur_status |= CPU_STATUS_NOTFLATDS;
                        //                        pclog("NULL selector %s%s%s%s
                        //                        %04X(%06X):%06X\n",(s==&_ds)?"DS":"",(s==&_es)?"ES":"",(s==&_fs)?"FS":"",(s==&_gs)?"GS":"",CS,cs,pc);
                        return 0;
                }
                //                if (s==&_ss) pclog("Load SS %04X\n",seg);
                //                pclog("Protected mode seg load!\n");
                addr = seg & ~7;
                if (seg & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X %02X\n", seg, ldt.limit, 0 /*rmdat*/);
                                //                                dumppic();
                                //                                dumpregs();
                                //                                exit(-1);
                                x86gpf(NULL, seg & ~3);
                                return 1;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X 1\n", seg, gdt.limit);
                                //                                dumpregs();
                                //                                exit(-1);
                                x86gpf(NULL, seg & ~3);
                                return 1;
                        }
                        addr += gdt.base;
                }
                cpl_override = 1;
                segdat[0] = readmemw(0, addr);
                segdat[1] = readmemw(0, addr + 2);
                segdat[2] = readmemw(0, addr + 4);
                segdat[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt)
                        return 1;
                dpl = (segdat[2] >> 13) & 3;
                if (s == &cpu_state.seg_ss) {
                        if (!(seg & ~3)) {
                                pclog("Load SS null selector\n");
                                x86gpf(NULL, seg & ~3);
                                return 1;
                        }
                        if ((seg & 3) != CPL || dpl != CPL) {
                                pclog("Invalid SS permiss\n");
                                x86gpf(NULL, seg & ~3);
                                //                                x86abort("Invalid SS permiss for %04X!\n",seg&0xFFFC);
                                return 1;
                        }
                        switch ((segdat[2] >> 8) & 0x1F) {
                        case 0x12:
                        case 0x13:
                        case 0x16:
                        case 0x17: /*r/w*/
                                break;
                        default:
                                pclog("Invalid SS type\n");
                                x86gpf(NULL, seg & ~3);
                                //                                x86abort("Invalid SS segment type for %04X!\n",seg&0xFFFC);
                                return 1;
                        }
                        if (!(segdat[2] & 0x8000)) {
                                pclog("Load SS not present!\n");
                                x86ss(NULL, seg & ~3);
                                return 1;
                        }
                        set_stack32((segdat[3] & 0x40) ? 1 : 0);
                        //                        pclog("Load SS  %04x %04x %04x %04x\n", segdat[0], segdat[1], segdat[2],
                        //                        segdat[3]);
                } else if (s != &cpu_state.seg_cs) {
                        if (output)
                                pclog("Seg data %04X %04X %04X %04X\n", segdat[0], segdat[1], segdat[2], segdat[3]);
                        if (output)
                                pclog("Seg type %03X\n", segdat[2] & 0x1F00);
                        switch ((segdat[2] >> 8) & 0x1F) {
                        case 0x10:
                        case 0x11:
                        case 0x12:
                        case 0x13: /*Data segments*/
                        case 0x14:
                        case 0x15:
                        case 0x16:
                        case 0x17:
                        case 0x1A:
                        case 0x1B: /*Readable non-conforming code*/
                                   //                                pclog("Load seg %04X %i %i %04X:%08X\n",seg,dpl,CS&3,CS,pc);
                                if ((seg & 3) > dpl || (CPL) > dpl) {
                                        pclog("Data seg fail - %04X:%08X %04X %i %04X\n", CS, cpu_state.pc, seg, dpl, segdat[2]);
                                        x86gpf(NULL, seg & ~3);
                                        //                                        x86abort("Data segment load - level too
                                        //                                        low!\n",seg&0xFFFC);
                                        return 1;
                                }
                                break;
                        case 0x1E:
                        case 0x1F: /*Readable conforming code*/
                                break;
                        default:
                                pclog("Invalid segment type for %04X! %04X\n", seg & 0xFFFC, segdat[2]);
                                x86gpf(NULL, seg & ~3);
                                return 1;
                        }
                }

                if (!(segdat[2] & 0x8000)) {
                        x86np("Load data seg not present", seg & 0xfffc);
                        return 1;
                }
                s->seg = seg;
                do_seg_load(s, segdat);

#ifndef CS_ACCESSED
                if (s != &_cs) {
#endif
#ifdef SEL_ACCESSED
                        cpl_override = 1;
                        writememw(0, addr + 4, segdat[2] | 0x100); /*Set accessed bit*/
                        cpl_override = 0;
#endif
#ifndef CS_ACCESSED
                }
#endif
                s->checked = 0;
                if (s == &cpu_state.seg_ds)
                        codegen_flat_ds = 0;
                if (s == &cpu_state.seg_ss)
                        codegen_flat_ss = 0;
        } else {
                s->access = (3 << 5) | 2;
                s->access2 = 0;
                s->base = seg << 4;
                s->seg = seg;
                s->checked = 1;
                if (s == &cpu_state.seg_ds)
                        codegen_flat_ds = 0;
                if (s == &cpu_state.seg_ss)
                        codegen_flat_ss = 0;
                if (s == &cpu_state.seg_ss && (cpu_state.eflags & VM_FLAG))
                        set_stack32(0);
        }

        if (s == &cpu_state.seg_ds) {
                if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
                        cpu_cur_status &= ~CPU_STATUS_NOTFLATDS;
                else
                        cpu_cur_status |= CPU_STATUS_NOTFLATDS;
        }
        if (s == &cpu_state.seg_ss) {
                if (s->base == 0 && s->limit_low == 0 && s->limit_high == 0xffffffff)
                        cpu_cur_status &= ~CPU_STATUS_NOTFLATSS;
                else
                        cpu_cur_status |= CPU_STATUS_NOTFLATSS;
        }

        return cpu_state.abrt;
}

#define DPL ((segdat[2] >> 13) & 3)
#define DPL2 ((segdat2[2] >> 13) & 3)
#define DPL3 ((segdat3[2] >> 13) & 3)

void loadcs(uint16_t seg) {
        uint16_t segdat[4];
        uint32_t addr;
        if (output)
                pclog("Load CS %04X\n", seg);
        if (msw & 1 && !(cpu_state.eflags & VM_FLAG)) {
                //                intcount++;
                //                flushmmucache();
                //                pclog("Load CS %04X\n",seg);
                if (!(seg & ~3)) {
                        pclog("Trying to load CS with NULL selector! lcs\n");
                        //                        dumpregs();
                        //                        exit(-1);
                        x86gpf(NULL, 0);
                        return;
                }
                //                pclog("Protected mode CS load! %04X\n",seg);
                addr = seg & ~7;
                if (seg & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X CS\n", seg, ldt.limit);
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X CS\n", seg, gdt.limit);
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        addr += gdt.base;
                }
                cpl_override = 1;
                segdat[0] = readmemw(0, addr);
                segdat[1] = readmemw(0, addr + 2);
                segdat[2] = readmemw(0, addr + 4);
                segdat[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt)
                        return;
                if (optype == JMP)
                        pclog("Code seg - %04X - %04X %04X %04X %04X\n", seg, segdat[0], segdat[1], segdat[2], segdat[3]);
                //                if (!(segdat[2]&0x8000)) x86abort("Code segment not present!\n");
                //                if (output) pclog("Segdat2 %04X\n",segdat[2]);
                if ((segdat[2] & 0x1800) == 0x1800) /*Normal code segment*/
                {
                        if (!(segdat[2] & 0x400)) /*Not conforming*/
                        {
                                if ((seg & 3) > CPL) {
                                        x86gpf(NULL, seg & ~3);
                                        pclog("loadcs RPL > CPL %04X %04X %i\n", segdat[2], seg, CPL);
                                        return;
                                }
                                if (CPL != DPL) {
                                        x86gpf(NULL, seg & ~3);
                                        return;
                                }
                        }
                        if (CPL < DPL) {
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        if (!(segdat[2] & 0x8000)) {
                                x86np("Load CS not present", seg & 0xfffc);
                                return;
                        }
                        do_cs_load(seg, segdat, addr, CPL);
                } else /*System segment*/
                {
                        if (!(segdat[2] & 0x8000)) {
                                x86np("Load CS system seg not present\n", seg & 0xfffc);
                                return;
                        }
                        switch (segdat[2] & 0xF00) {
                        default:
                                pclog("Bad CS %02X %i special descriptor %03X %04X\n", 0 /*rmdat*/, optype, segdat[2] & 0xF00,
                                      seg);
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                }
                //                pclog("CS = %04X base=%06X limit=%04X access=%02X  %04X\n",CS,cs,_cs.limit,_cs.access,addr);
                //                dumpregs();
                //                exit(-1);
        } else {
                cpu_state.seg_cs.base = seg << 4;
                cpu_state.seg_cs.limit = 0xFFFF;
                cpu_state.seg_cs.limit_low = 0;
                cpu_state.seg_cs.limit_high = 0xffff;
                CS = seg;
                if (cpu_state.eflags & VM_FLAG)
                        cpu_state.seg_cs.access = (3 << 5) | 2;
                else
                        cpu_state.seg_cs.access = (0 << 5) | 2;
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
        }
}

/*Read the descriptor of the TSS seg, which must be in the GDT, available
  (busy, for the IRET to it) and present. bad raises the exception for one
  that is not a TSS; ext is the EXT bit of the error codes.*/
static int read_tss(uint16_t seg, uint16_t *segdat, int busy, void (*bad)(char *s, uint16_t error), int ext) {
        uint32_t addr = seg & ~7;

        if ((seg & 4) || !addr || addr >= gdt.limit) {
                pclog("Bad TSS selector %04X %04X\n", seg, gdt.limit);
                bad(NULL, (seg & ~3) | ext);
                return 1;
        }
        addr += gdt.base;
        cpl_override = 1;
        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(0, addr + 2);
        segdat[2] = readmemw(0, addr + 4);
        segdat[3] = readmemw(0, addr + 6);
        cpl_override = 0;
        if (cpu_state.abrt)
                return 1;
        if ((segdat[2] & 0x1700) != (busy ? 0x300 : 0x100)) {
                pclog("%04X is not a TSS, or its busy bit is wrong %04X\n", seg, segdat[2]);
                bad(NULL, (seg & ~3) | ext);
                return 1;
        }
        if (!(segdat[2] & 0x8000)) {
                x86np("TSS not present\n", (seg & ~3) | ext);
                return 1;
        }
        return 0;
}

/*JMP or CALL (optype) to a TSS or a task gate, whose descriptor is segdat*/
static void task_transfer(uint16_t seg, uint16_t *segdat) {
        if (DPL < CPL || DPL < (seg & 3)) {
                x86gpf(NULL, seg & ~3);
                return;
        }
        if ((segdat[2] & 0x1F00) == 0x500) {
                if (!(segdat[2] & 0x8000)) {
                        x86np("Task gate not present\n", seg & 0xfffc);
                        return;
                }
                seg = segdat[1];
        }
        if (read_tss(seg, segdat, 0, x86gpf, 0))
                return;
        taskswitch(seg, segdat, 0);
}

void loadcsjmp(uint16_t seg, uint32_t old_pc) {
        uint16_t segdat[4];
        uint32_t addr;
        uint16_t type, seg2;
        uint32_t newpc;
        //        pclog("Load CS JMP %04X\n",seg);
        if (msw & 1 && !(cpu_state.eflags & VM_FLAG)) {
                if (!(seg & ~3)) {
                        pclog("Trying to load CS with NULL selector! lcsjmp\n");
                        x86gpf(NULL, 0);
                        return;
                        //                        dumpregs();
                        //                        exit(-1);
                }
                addr = seg & ~7;
                if (seg & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X CS\n", seg, ldt.limit);
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X CS\n", seg, gdt.limit);
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        addr += gdt.base;
                }
                cpl_override = 1;
                segdat[0] = readmemw(0, addr);
                segdat[1] = readmemw(0, addr + 2);
                segdat[2] = readmemw(0, addr + 4);
                segdat[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt)
                        return;
                if (output)
                        pclog("%04X %04X %04X %04X\n", segdat[0], segdat[1], segdat[2], segdat[3]);
                if ((segdat[2] & 0x1800) == 0x1800) /*Normal code segment*/
                {
                        //                        pclog("Normal CS\n");
                        if (!(segdat[2] & 0x400)) /*Not conforming*/
                        {
                                if ((seg & 3) > CPL) {
                                        x86gpf(NULL, seg & ~3);
                                        return;
                                }
                                if (CPL != DPL) {
                                        x86gpf(NULL, seg & ~3);
                                        return;
                                }
                        }
                        if (CPL < DPL) {
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        if (!(segdat[2] & 0x8000)) {
                                x86np("Load CS JMP not present\n", seg & 0xfffc);
                                return;
                        }
                        do_cs_load(seg, segdat, addr, CPL);
                        cycles -= timing_jmp_pm;
                } else /*System segment*/
                {
                        //                        pclog("System CS\n");
                        type = segdat[2] & 0x1F00;
                        newpc = segdat[0];
                        if (type & 0x800)
                                newpc |= segdat[3] << 16;
                        switch (type) {
                        case 0x400: /*Call gate*/
                        case 0xC00:
                                //                                pclog("Call gate\n");
                                cgate32 = (type & 0x800);
                                cgate16 = !cgate32;
                                if ((DPL < CPL) || (DPL < (seg & 3))) {
                                        x86gpf(NULL, seg & ~3);
                                        return;
                                }
                                if (!(segdat[2] & 0x8000)) {
                                        x86np("Load CS JMP call gate not present\n", seg & 0xfffc);
                                        return;
                                }
                                seg2 = segdat[1];

                                if (!(seg2 & ~3)) {
                                        pclog("Trying to load CS with NULL selector! lcsjmpcg\n");
                                        x86gpf(NULL, 0);
                                        return;
                                        //                                        dumpregs();
                                        //                                        exit(-1);
                                }
                                addr = seg2 & ~7;
                                if (seg2 & 4) {
                                        if (addr >= ldt.limit) {
                                                pclog("Bigger than LDT limit %04X %04X CSJ\n", seg2, gdt.limit);
                                                x86gpf(NULL, seg2 & ~3);
                                                return;
                                        }
                                        addr += ldt.base;
                                } else {
                                        if (addr >= gdt.limit) {
                                                pclog("Bigger than GDT limit %04X %04X CSJ\n", seg2, gdt.limit);
                                                x86gpf(NULL, seg2 & ~3);
                                                return;
                                        }
                                        addr += gdt.base;
                                }
                                cpl_override = 1;
                                segdat[0] = readmemw(0, addr);
                                segdat[1] = readmemw(0, addr + 2);
                                segdat[2] = readmemw(0, addr + 4);
                                segdat[3] = readmemw(0, addr + 6);
                                cpl_override = 0;
                                if (cpu_state.abrt)
                                        return;

                                if ((segdat[2] & 0x1800) != 0x1800) {
                                        pclog("JMP Call gate bad segment type\n");
                                        x86gpf(NULL, seg2 & ~3);
                                        return;
                                }
                                /*A JMP never changes CPL: to a more privileged ring
                                  only conforming code will do*/
                                if (DPL > CPL || (DPL < CPL && !(segdat[2] & 0x400))) {
                                        x86gpf(NULL, seg2 & ~3);
                                        return;
                                }
                                if (!(segdat[2] & 0x8000)) {
                                        x86np("Load CS JMP from call gate not present\n", seg2 & 0xfffc);
                                        return;
                                }
                                do_cs_load(seg2, segdat, addr, CPL);
                                cpu_state.pc = newpc;
                                cycles -= timing_jmp_pm_gate;
                                break;

                        case 0x100: /*286 TSS*/
                        case 0x500: /*Task gate*/
                        case 0x900: /*386 TSS*/
                                cpu_state.pc = old_pc;
                                optype = JMP;
                                task_transfer(seg, segdat);
                                optype = 0;
                                return;

                        default:
                                pclog("Bad JMP CS %02X %i special descriptor %03X %04X\n", 0 /*rmdat*/, optype, segdat[2] & 0xF00,
                                      seg);
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                }
                //                pclog("CS = %04X base=%06X limit=%04X access=%02X  %04X\n",CS,cs,_cs.limit,_cs.access,addr);
                //                dumpregs();
                //                exit(-1);
        } else {
                cpu_state.seg_cs.base = seg << 4;
                cpu_state.seg_cs.limit = 0xFFFF;
                cpu_state.seg_cs.limit_low = 0;
                cpu_state.seg_cs.limit_high = 0xffff;
                CS = seg;
                if (cpu_state.eflags & VM_FLAG)
                        cpu_state.seg_cs.access = (3 << 5) | 2;
                else
                        cpu_state.seg_cs.access = (0 << 5) | 2;
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
                cycles -= timing_jmp_rm;
        }
}

void PUSHW(uint16_t v) {
        //        if (output==3) pclog("PUSHW %04X to %08X\n",v,ESP-4);
        if (stack32) {
                writememw(ss, ESP - 2, v);
                if (cpu_state.abrt)
                        return;
                ESP -= 2;
        } else {
                //                pclog("Write %04X to %08X\n", v, ss+((SP-2)&0xFFFF));
                writememw(ss, ((SP - 2) & 0xFFFF), v);
                if (cpu_state.abrt)
                        return;
                SP -= 2;
        }
}
void PUSHL(uint32_t v) {
        //        if (output==3) pclog("PUSHL %08X to %08X\n",v,ESP-4);
        if (stack32) {
                writememl(ss, ESP - 4, v);
                if (cpu_state.abrt)
                        return;
                ESP -= 4;
        } else {
                writememl(ss, ((SP - 4) & 0xFFFF), v);
                if (cpu_state.abrt)
                        return;
                SP -= 4;
        }
}
uint16_t POPW() {
        uint16_t tempw;
        if (stack32) {
                tempw = readmemw(ss, ESP);
                if (cpu_state.abrt)
                        return 0;
                ESP += 2;
        } else {
                tempw = readmemw(ss, SP);
                if (cpu_state.abrt)
                        return 0;
                SP += 2;
        }
        return tempw;
}
uint32_t POPL() {
        uint32_t templ;
        if (stack32) {
                templ = readmeml(ss, ESP);
                if (cpu_state.abrt)
                        return 0;
                ESP += 4;
        } else {
                templ = readmeml(ss, SP);
                if (cpu_state.abrt)
                        return 0;
                SP += 4;
        }
        return templ;
}

/*The stack of a ring is past the end of the TSS*/
static int stack_past_tss(int ring) {
        return (tr.access & 8) ? (uint32_t)(4 + ring * 8 + 5) > tr.limit : (uint32_t)(2 + ring * 4 + 3) > tr.limit;
}

/*Returns 1 if it switched tasks, when there is no return address to push*/
static int call_cs(uint16_t seg, uint32_t old_pc) {
        uint16_t seg2;
        uint16_t segdat[4], segdat2[4], newss;
        uint32_t addr, oldssbase = ss, oaddr;
        uint32_t newpc;
        int count;
        uint32_t old_ss, oldsp, newsp, oldsp2;
        int type;
        uint16_t tempw;

        int csout = output;

        if (msw & 1 && !(cpu_state.eflags & VM_FLAG)) {
                // flushmmucache();
                if (csout)
                        pclog("Protected mode CS load! %04X\n", seg);
                if (!(seg & ~3)) {
                        pclog("Trying to load CS with NULL selector! lcscall\n");
                        x86gpf(NULL, 0);
                        return 0;
                        //                        dumpregs();
                        //                        exit(-1);
                }
                addr = seg & ~7;
                if (seg & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X CSC\n", seg, gdt.limit);
                                x86gpf(NULL, seg & ~3);
                                return 0;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X CSC\n", seg, gdt.limit);
                                x86gpf(NULL, seg & ~3);
                                return 0;
                        }
                        addr += gdt.base;
                }
                cpl_override = 1;
                segdat[0] = readmemw(0, addr);
                segdat[1] = readmemw(0, addr + 2);
                segdat[2] = readmemw(0, addr + 4);
                segdat[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt)
                        return 0;
                type = segdat[2] & 0xF00;
                newpc = segdat[0];
                if (type & 0x800)
                        newpc |= segdat[3] << 16;

                if (csout)
                        pclog("Code seg call - %04X - %04X %04X %04X\n", seg, segdat[0], segdat[1], segdat[2]);
                if ((segdat[2] & 0x1800) == 0x1800) {
                        if (!(segdat[2] & 0x400)) /*Not conforming*/
                        {
                                if ((seg & 3) > CPL) {
                                        if (csout)
                                                pclog("Not conforming, RPL > CPL\n");
                                        x86gpf(NULL, seg & ~3);
                                        return 0;
                                }
                                if (CPL != DPL) {
                                        if (csout)
                                                pclog("Not conforming, CPL != DPL (%i %i)\n", CPL, DPL);
                                        x86gpf(NULL, seg & ~3);
                                        return 0;
                                }
                        }
                        if (CPL < DPL) {
                                if (csout)
                                        pclog("CPL < DPL\n");
                                x86gpf(NULL, seg & ~3);
                                return 0;
                        }
                        if (!(segdat[2] & 0x8000)) {
                                if (csout)
                                        pclog("Not present\n");
                                x86np("Load CS call not present", seg & 0xfffc);
                                return 0;
                        }
                        do_cs_load(seg, segdat, addr, CPL);
                        if (csout)
                                pclog("Complete\n");
                        cycles -= timing_call_pm;
                } else {
                        type = segdat[2] & 0x1F00;
                        if (csout)
                                pclog("Type %03X\n", type);
                        switch (type) {
                        case 0x400: /*Call gate*/
                        case 0xC00: /*386 Call gate*/
                                if (output)
                                        pclog("Callgate %08X\n", cpu_state.pc);
                                cgate32 = (type & 0x800);
                                cgate16 = !cgate32;
                                count = segdat[2] & 31;
                                if ((DPL < CPL) || (DPL < (seg & 3))) {
                                        x86gpf(NULL, seg & ~3);
                                        return 0;
                                }
                                if (!(segdat[2] & 0x8000)) {
                                        if (output)
                                                pclog("Call gate not present %04X\n", seg);
                                        x86np("Call gate not present\n", seg & 0xfffc);
                                        return 0;
                                }
                                seg2 = segdat[1];

                                if (output)
                                        pclog("New address : %04X:%08X\n", seg2, newpc);

                                if (!(seg2 & ~3)) {
                                        pclog("Trying to load CS with NULL selector! lcscallcg\n");
                                        x86gpf(NULL, 0);
                                        return 0;
                                        //                                        dumpregs();
                                        //                                       exit(-1);
                                }
                                addr = seg2 & ~7;
                                if (seg2 & 4) {
                                        if (addr >= ldt.limit) {
                                                pclog("Bigger than LDT limit %04X %04X CSC\n", seg2, gdt.limit);
                                                x86gpf(NULL, seg2 & ~3);
                                                return 0;
                                        }
                                        addr += ldt.base;
                                } else {
                                        if (addr >= gdt.limit) {
                                                pclog("Bigger than GDT limit %04X %04X CSC\n", seg2, gdt.limit);
                                                x86gpf(NULL, seg2 & ~3);
                                                return 0;
                                        }
                                        addr += gdt.base;
                                }
                                cpl_override = 1;
                                segdat[0] = readmemw(0, addr);
                                segdat[1] = readmemw(0, addr + 2);
                                segdat[2] = readmemw(0, addr + 4);
                                segdat[3] = readmemw(0, addr + 6);
                                cpl_override = 0;
                                if (cpu_state.abrt)
                                        return 0;

                                if (output)
                                        pclog("Code seg2 call - %04X - %04X %04X %04X\n", seg2, segdat[0], segdat[1], segdat[2]);

                                if (DPL > CPL || (segdat[2] & 0x1800) != 0x1800) {
                                        x86gpf(NULL, seg2 & ~3);
                                        return 0;
                                }
                                if (!(segdat[2] & 0x8000)) {
                                        if (output)
                                                pclog("Call gate CS not present %04X\n", seg2);
                                        x86np("Call gate CS not present", seg2 & 0xfffc);
                                        return 0;
                                }

                                switch (segdat[2] & 0x1F00) {
                                case 0x1800:
                                case 0x1900:
                                case 0x1A00:
                                case 0x1B00: /*Non-conforming code*/
                                        if (DPL < CPL) {
                                                int old_stack32 = stack32;
                                                oaddr = addr;
                                                /*Load new stack*/
                                                old_ss = SS;
                                                oldsp = oldsp2 = ESP;
                                                cpl_override = 1;
                                                if (stack_past_tss(DPL)) {
                                                        cpl_override = 0;
                                                        x86ts(NULL, tr.seg & ~3);
                                                        return 0;
                                                }
                                                if (tr.access & 8) {
                                                        addr = 4 + tr.base + (DPL * 8);
                                                        newss = readmemw(0, addr + 4);
                                                        newsp = readmeml(0, addr);
                                                } else {
                                                        addr = 2 + tr.base + (DPL * 4);
                                                        newss = readmemw(0, addr + 2);
                                                        newsp = readmemw(0, addr);
                                                }
                                                cpl_override = 0;
                                                if (cpu_state.abrt)
                                                        return 0;
                                                if (output)
                                                        pclog("New stack %04X:%08X\n", newss, newsp);
                                                if (!(newss & ~3)) {
                                                        pclog("Call gate loading null SS\n");
                                                        x86ts(NULL, newss & ~3);
                                                        return 0;
                                                }
                                                addr = newss & ~7;
                                                if (newss & 4) {
                                                        if (addr >= ldt.limit) {
                                                                pclog("Bigger than LDT limit %04X %08X %04X CSC SS\n", newss,
                                                                         addr, ldt.limit);
                                                                x86ts(NULL, newss & ~3);
                                                                return 0;
                                                        }
                                                        addr += ldt.base;
                                                } else {
                                                        if (addr >= gdt.limit) {
                                                                pclog("Bigger than GDT limit %04X %04X CSC\n", newss,
                                                                         gdt.limit);
                                                                x86ts(NULL, newss & ~3);
                                                                return 0;
                                                        }
                                                        addr += gdt.base;
                                                }
                                                cpl_override = 1;
                                                if (output)
                                                        pclog("Read stack seg\n");
                                                segdat2[0] = readmemw(0, addr);
                                                segdat2[1] = readmemw(0, addr + 2);
                                                segdat2[2] = readmemw(0, addr + 4);
                                                segdat2[3] = readmemw(0, addr + 6);
                                                cpl_override = 0;
                                                if (cpu_state.abrt)
                                                        return 0;
                                                if (output)
                                                        pclog("Read stack seg done!\n");
                                                if (((newss & 3) != DPL) || (DPL2 != DPL)) {
                                                        pclog("Call gate loading SS with wrong permissions  %04X %04X  %i %i   "
                                                              "%04X %04X\n",
                                                              newss, seg2, DPL, DPL2, segdat[2], segdat2[2]);
                                                        //                                                        dumpregs();
                                                        //                                                        exit(-1);
                                                        x86ts(NULL, newss & ~3);
                                                        return 0;
                                                }
                                                if ((segdat2[2] & 0x1A00) != 0x1200) {
                                                        pclog("Call gate loading SS wrong type\n");
                                                        x86ts(NULL, newss & ~3);
                                                        return 0;
                                                }
                                                if (!(segdat2[2] & 0x8000)) {
                                                        pclog("Call gate loading SS not present\n");
                                                        x86ss("Call gate loading SS not present\n", newss & 0xfffc);
                                                        return 0;
                                                }
                                                if (!stack32)
                                                        oldsp &= 0xFFFF;
                                                SS = newss;
                                                set_stack32((segdat2[3] & 0x40) ? 1 : 0);
                                                if (stack32)
                                                        ESP = newsp;
                                                else
                                                        SP = newsp;

                                                do_seg_load(&cpu_state.seg_ss, segdat2);

                                                if (output)
                                                        pclog("Set access 1\n");

#ifdef SEL_ACCESSED
                                                cpl_override = 1;
                                                writememw(0, addr + 4, segdat2[2] | 0x100); /*Set accessed bit*/
                                                cpl_override = 0;
#endif

                                                do_cs_load(seg2, segdat, oaddr, DPL);
                                                cpu_state.pc = newpc;

                                                if (output)
                                                        pclog("Type %04X\n", type);
                                                if (type == 0xC00) {
                                                        PUSHL(old_ss);
                                                        PUSHL(oldsp2);
                                                        if (cpu_state.abrt) {
                                                                pclog("ABRT PUSHL\n");
                                                                return 0;
                                                        }
                                                        //                                                        if (output)
                                                        //                                                        pclog("Stack now
                                                        //                                                        %04X:%08X\n",SS,ESP);
                                                        if (count) {
                                                                while (count) {
                                                                        count--;
                                                                        PUSHL(readmeml(oldssbase,
                                                                                       old_stack32 ? oldsp + (count * 4)
                                                                                                   : ((oldsp + (count * 4)) &
                                                                                                      0xFFFF)));
                                                                        if (cpu_state.abrt) {
                                                                                pclog("ABRT COPYL\n");
                                                                                return 0;
                                                                        }
                                                                }
                                                        }
                                                        //                                                                pclog("Call
                                                        //                                                                gate
                                                        //                                                                with
                                                        //                                                                count
                                                        //                                                                %i\n",count);
                                                } else {
                                                        if (output)
                                                                pclog("Stack %04X\n", SP);
                                                        PUSHW(old_ss);
                                                        if (output)
                                                                pclog("Write SS to %04X:%04X\n", SS, SP);
                                                        PUSHW(oldsp2);
                                                        if (cpu_state.abrt) {
                                                                pclog("ABRT PUSHW\n");
                                                                return 0;
                                                        }
                                                        if (output)
                                                                pclog("Write SP to %04X:%04X\n", SS, SP);
                                                        //                                                        if (output)
                                                        //                                                        pclog("Stack
                                                        //                                                        %04X %i
                                                        //                                                        %04X:%04X\n",SP,count,oldssbase,oldsp);
                                                        //                                                        if (output)
                                                        //                                                        pclog("PUSH %04X
                                                        //                                                        %04X %i %i now
                                                        //                                                        %04X:%08X\n",old_ss,oldsp,count,stack32,SS,ESP);
                                                        if (count) {
                                                                while (count) {
                                                                        count--;
                                                                        tempw = readmemw(
                                                                                oldssbase,
                                                                                old_stack32 ? oldsp + (count * 2)
                                                                                            : ((oldsp + (count * 2)) & 0xFFFF));
                                                                        if (output)
                                                                                pclog("PUSH %04X\n", tempw);
                                                                        PUSHW(tempw);
                                                                        if (cpu_state.abrt) {
                                                                                pclog("ABRT COPYW\n");
                                                                                return 0;
                                                                        }
                                                                }
                                                        }
                                                        //                                                        if (output)
                                                        //                                                        pclog("Stack
                                                        //                                                        %04X\n",SP); if
                                                        //                                                        (count)
                                                        //                                                        x86abort("Call
                                                        //                                                        gate with
                                                        //                                                        count\n");
                                                }
                                                cycles -= timing_call_pm_gate_inner;
                                                break;
                                        } else if (DPL > CPL) {
                                                pclog("Call gate DPL > CPL");
                                                x86gpf(NULL, seg2 & ~3);
                                                return 0;
                                        }
                                case 0x1C00:
                                case 0x1D00:
                                case 0x1E00:
                                case 0x1F00: /*Conforming*/
                                        do_cs_load(seg2, segdat, addr, CPL);
                                        cpu_state.pc = newpc;
                                        cycles -= timing_call_pm_gate;
                                        break;

                                default:
                                        pclog("Call gate bad segment type\n");
                                        x86gpf(NULL, seg2 & ~3);
                                        return 0;
                                }
                                break;

                        case 0x100: /*286 TSS*/
                        case 0x500: /*Task gate*/
                        case 0x900: /*386 TSS*/
                                cpu_state.pc = old_pc;
                                task_transfer(seg, segdat);
                                return 1;

                        default:
                                pclog("Bad CALL special descriptor %03X\n", segdat[2] & 0xF00);
                                x86gpf(NULL, seg & ~3);
                                return 0;
                                //                                dumpregs();
                                //                                exit(-1);
                        }
                }
                //                pclog("CS = %04X base=%06X limit=%04X access=%02X  %04X\n",CS,cs,_cs.limit,_cs.access,addr);
                //                dumpregs();
                //                exit(-1);
        } else {
                cpu_state.seg_cs.base = seg << 4;
                cpu_state.seg_cs.limit = 0xFFFF;
                cpu_state.seg_cs.limit_low = 0;
                cpu_state.seg_cs.limit_high = 0xffff;
                CS = seg;
                if (cpu_state.eflags & VM_FLAG)
                        cpu_state.seg_cs.access = (3 << 5) | 2;
                else
                        cpu_state.seg_cs.access = (0 << 5) | 2;
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
        }
        return 0;
}

/*A far CALL with CR0.PE set: to old_cs:old_pc it returns, with operands of
  32 bits or 16. A CALL that fails leaves the CPU as it was.*/
void pmodecall(uint16_t seg, uint32_t new_pc, uint32_t old_pc, int is32) {
        uint16_t old_cs = CS;
        seg_state_t st;
        int switched;

        seg_state_save(&st);
        cpu_state.pc = new_pc;
        optype = CALL;
        cgate16 = cgate32 = 0;
        switched = call_cs(seg, old_pc);
        optype = 0;
        if (switched) /*what failed in the new task stays there*/
                return;
        if (!cpu_state.abrt) {
                if (cgate32 || (is32 && !cgate16)) {
                        PUSHL(old_cs);
                        if (!cpu_state.abrt)
                                PUSHL(old_pc);
                } else {
                        PUSHW(old_cs);
                        if (!cpu_state.abrt)
                                PUSHW(old_pc);
                }
        }
        if (cpu_state.abrt) {
                cgate16 = cgate32 = 0;
                seg_state_restore(&st);
        }
}

static void retf_cs(int is32, uint16_t off) {
        uint32_t newpc;
        uint32_t newsp;
        uint32_t addr, oaddr;
        uint16_t segdat[4], segdat2[4], seg, newss;
        uint32_t oldsp = ESP;
        if (output)
                pclog("RETF %i %04X:%04X  %08X %04X\n", is32, CS, cpu_state.pc, cr0, cpu_state.eflags);
        if (is32) {
                newpc = POPL();
                seg = POPL();
                if (cpu_state.abrt)
                        return;
        } else {
                if (output)
                        pclog("PC read from %04X:%04X\n", SS, SP);
                newpc = POPW();
                if (output)
                        pclog("CS read from %04X:%04X\n", SS, SP);
                seg = POPW();
                if (cpu_state.abrt)
                        return;
        }
        if (output)
                pclog("Return to %04X:%08X\n", seg, newpc);
        if ((seg & 3) < CPL) {
                pclog("RETF RPL<CPL %04X %i %i %04X:%08X\n", seg, CPL, ins, CS, cpu_state.pc);
                //                output=3;
                //                timetolive=100;
                //                dumpregs();
                //                exit(-1);
                ESP = oldsp;
                x86gpf(NULL, seg & ~3);
                return;
        }
        if (!(seg & ~3)) {
                pclog("Trying to load CS with NULL selector! retf\n");
                //                dumpregs();
                //                exit(-1);
                x86gpf(NULL, 0);
                return;
        }
        addr = seg & ~7;
        if (seg & 4) {
                if (addr >= ldt.limit) {
                        pclog("Bigger than LDT limit %04X %04X RETF\n", seg, ldt.limit);
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                addr += ldt.base;
        } else {
                if (addr >= gdt.limit) {
                        pclog("Bigger than GDT limit %04X %04X RETF\n", seg, gdt.limit);
                        x86gpf(NULL, seg & ~3);
                        //                        dumpregs();
                        //                        exit(-1);
                        return;
                }
                addr += gdt.base;
        }
        cpl_override = 1;
        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(0, addr + 2);
        segdat[2] = readmemw(0, addr + 4);
        segdat[3] = readmemw(0, addr + 6);
        cpl_override = 0;
        if (cpu_state.abrt) {
                ESP = oldsp;
                return;
        }
        oaddr = addr;

        if (output)
                pclog("CPL %i RPL %i %i\n", CPL, seg & 3, is32);

        if (stack32)
                ESP += off;
        else
                SP += off;

        if (CPL == (seg & 3)) {
                if (output)
                        pclog("RETF CPL = RPL  %04X\n", segdat[2]);
                switch (segdat[2] & 0x1F00) {
                case 0x1800:
                case 0x1900:
                case 0x1A00:
                case 0x1B00: /*Non-conforming*/
                        if (CPL != DPL) {
                                pclog("RETF non-conforming CPL != DPL\n");
                                ESP = oldsp;
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        break;
                case 0x1C00:
                case 0x1D00:
                case 0x1E00:
                case 0x1F00: /*Conforming*/
                        if (CPL < DPL) {
                                pclog("RETF non-conforming CPL < DPL\n");
                                ESP = oldsp;
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        break;
                default:
                        pclog("RETF CS not code segment\n");
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                if (!(segdat[2] & 0x8000)) {
                        pclog("RETF CS not present %i  %04X %04X %04X\n", ins, segdat[0], segdat[1], segdat[2]);
                        ESP = oldsp;
                        x86np("RETF CS not present\n", seg & 0xfffc);
                        return;
                }

#ifdef CS_ACCESSED
                cpl_override = 1;
                writememw(0, addr + 4, segdat[2] | 0x100); /*Set accessed bit*/
                cpl_override = 0;
#endif

                cpu_state.pc = newpc;
                if (segdat[2] & 0x400)
                        segdat[2] = (segdat[2] & ~(3 << (5 + 8))) | ((seg & 3) << (5 + 8));
                CS = seg;
                do_seg_load(&cpu_state.seg_cs, segdat);
                cpu_state.seg_cs.access = (cpu_state.seg_cs.access & ~(3 << 5)) | ((CS & 3) << 5);
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
                set_use32(segdat[3] & 0x40);

                //                pclog("CPL=RPL return to %04X:%08X\n",CS,pc);
                cycles -= timing_retf_pm;
        } else {
                switch (segdat[2] & 0x1F00) {
                case 0x1800:
                case 0x1900:
                case 0x1A00:
                case 0x1B00: /*Non-conforming*/
                        if ((seg & 3) != DPL) {
                                pclog("RETF non-conforming RPL != DPL\n");
                                ESP = oldsp;
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        if (output)
                                pclog("RETF non-conforming, %i %i\n", seg & 3, DPL);
                        break;
                case 0x1C00:
                case 0x1D00:
                case 0x1E00:
                case 0x1F00: /*Conforming*/
                        if ((seg & 3) < DPL) {
                                pclog("RETF non-conforming RPL < DPL\n");
                                ESP = oldsp;
                                x86gpf(NULL, seg & ~3);
                                return;
                        }
                        if (output)
                                pclog("RETF conforming, %i %i\n", seg & 3, DPL);
                        break;
                default:
                        pclog("RETF CS not code segment\n");
                        ESP = oldsp;
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                if (!(segdat[2] & 0x8000)) {
                        pclog("RETF CS not present! %i  %04X %04X %04X\n", ins, segdat[0], segdat[1], segdat[2]);

                        ESP = oldsp;
                        x86np("RETF CS not present\n", seg & 0xfffc);
                        return;
                }
                if (is32) {
                        newsp = POPL();
                        newss = POPL();
                        if (cpu_state.abrt)
                                return;
                        //                        pclog("is32 new stack %04X:%04X\n",newss,newsp);
                } else {
                        if (output)
                                pclog("SP read from %04X:%04X\n", SS, SP);
                        newsp = POPW();
                        if (output)
                                pclog("SS read from %04X:%04X\n", SS, SP);
                        newss = POPW();
                        if (cpu_state.abrt)
                                return;
                        //                        pclog("!is32 new stack %04X:%04X\n",newss,newsp);
                }
                if (output)
                        pclog("Read new stack : %04X:%04X (%08X)\n", newss, newsp, ldt.base);
                if (!(newss & ~3)) {
                        pclog("RETF loading null SS\n");
                        ESP = oldsp;
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                addr = newss & ~7;
                if (newss & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X RETF SS\n", newss, gdt.limit);
                                ESP = oldsp;
                                x86gpf(NULL, newss & ~3);
                                return;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X RETF SS\n", newss, gdt.limit);
                                ESP = oldsp;
                                x86gpf(NULL, newss & ~3);
                                return;
                        }
                        addr += gdt.base;
                }
                cpl_override = 1;
                segdat2[0] = readmemw(0, addr);
                segdat2[1] = readmemw(0, addr + 2);
                segdat2[2] = readmemw(0, addr + 4);
                segdat2[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt) {
                        ESP = oldsp;
                        return;
                }
                if (output)
                        pclog("Segment data %04X %04X %04X %04X\n", segdat2[0], segdat2[1], segdat2[2], segdat2[3]);
                //                if (((newss & 3) != DPL) || (DPL2 != DPL))
                if ((newss & 3) != (seg & 3)) {
                        pclog("RETF loading SS with wrong permissions %i %i  %04X %04X\n", newss & 3, seg & 3, newss, seg);
                        ESP = oldsp;
                        //                        output = 3;
                        //                        dumpregs();
                        //                        exit(-1);
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                if ((segdat2[2] & 0x1A00) != 0x1200) {
                        pclog("RETF loading SS wrong type\n");
                        ESP = oldsp;
                        //                        dumpregs();
                        //                        exit(-1);
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                if (!(segdat2[2] & 0x8000)) {
                        pclog("RETF loading SS not present\n");
                        ESP = oldsp;
                        x86ss("RETF loading SS not present\n", newss & 0xfffc);
                        return;
                }
                if (DPL2 != (seg & 3)) {
                        pclog("RETF loading SS with wrong permissions2 %i %i  %04X %04X\n", DPL2, seg & 3, newss, seg);
                        ESP = oldsp;
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                SS = newss;
                set_stack32((segdat2[3] & 0x40) ? 1 : 0);
                if (stack32)
                        ESP = newsp;
                else
                        SP = newsp;
                do_seg_load(&cpu_state.seg_ss, segdat2);

#ifdef SEL_ACCESSED
                cpl_override = 1;
                writememw(0, addr + 4, segdat2[2] | 0x100); /*Set accessed bit*/

#ifdef CS_ACCESSED
                writememw(0, oaddr + 4, segdat[2] | 0x100); /*Set accessed bit*/
#endif
                cpl_override = 0;
#endif
                /*Conforming segments don't change CPL, so CPL = RPL*/
                if (segdat[2] & 0x400)
                        segdat[2] = (segdat[2] & ~(3 << (5 + 8))) | ((seg & 3) << (5 + 8));

                cpu_state.pc = newpc;
                CS = seg;
                do_seg_load(&cpu_state.seg_cs, segdat);
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
                set_use32(segdat[3] & 0x40);

                if (stack32)
                        ESP += off;
                else
                        SP += off;

                check_seg_valid(&cpu_state.seg_ds);
                check_seg_valid(&cpu_state.seg_es);
                check_seg_valid(&cpu_state.seg_fs);
                check_seg_valid(&cpu_state.seg_gs);
                //                pclog("CPL<RPL return to %04X:%08X %04X:%08X\n",CS,pc,SS,ESP);
                cycles -= timing_retf_pm_outer;
        }
}

void pmoderetf(int is32, uint16_t off) {
        uint32_t oldsp = ESP;

        retf_cs(is32, off);
        if (cpu_state.abrt)
                ESP = oldsp;
}

void pmodeint(int num, int soft) {
        uint16_t segdat[4], segdat2[4], segdat3[4];
        uint32_t addr, oaddr;
        uint16_t newss;
        uint32_t old_ss, oldsp;
        int type;
        uint32_t newsp;
        uint16_t seg = 0;
        int new_cpl;
        int ext = soft ? 0 : 1; /*EXT, in the error codes: not raised by an INT instruction*/
        seg_state_t st;

        //        if (!num) pclog("Pmode int 0 at %04X(%06X):%08X\n",CS,cs,pc);
        //        pclog("Pmode int %02X %i %04X:%08X %04X:%08X %i\n",num,soft,CS,pc, SS, ESP, abrt);
        /*V86 mode: the INT instruction has checked IOPL (INT3 and INTO do not)*/
        addr = (num << 3);
        if (addr >= idt.limit) {
                pclog("INT %02X out of range\n", num);
                x86gpf(NULL, (num * 8) + 2 + ext);
                return;
        }
        addr += idt.base;
        cpl_override = 1;
        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(2, addr);
        segdat[2] = readmemw(4, addr);
        segdat[3] = readmemw(6, addr);
        cpl_override = 0;
        if (cpu_state.abrt) {
                pclog("Abrt reading from %08X\n", addr);
                return;
        }
        oaddr = addr;

        if (output)
                pclog("Addr %08X seg %04X %04X %04X %04X\n", addr, segdat[0], segdat[1], segdat[2], segdat[3]);
        if (!(segdat[2] & 0x1F00)) {
                //                pclog("No seg\n");
                if (cpu_state.eflags &
                    VM_FLAG) /*This fires on all V86 interrupts in EMM386. Mark as expected to prevent code churn*/
                        x86gpf_expected(NULL, (num * 8) + 2 + ext);
                else
                        x86gpf(NULL, (num * 8) + 2 + ext);
                return;
        }
        if (DPL < CPL && soft) {
                // pclog("INT : DPL<CPL  %04X:%08X  %i %i %04X\n",CS,pc,DPL,CPL,segdat[2]);
                x86gpf(NULL, (num * 8) + 2 + ext);
                return;
        }
        type = segdat[2] & 0x1F00;
        //        if (output) pclog("Gate type %04X\n",type);
        switch (type) {
        case 0x600:
        case 0x700:
        case 0xE00:
        case 0xF00: /*Interrupt and trap gates*/
                intgatesize = (type >= 0x800) ? 32 : 16;
                //                        if (output) pclog("Int gate %04X %i oldpc %04X pc %04X\n",type,intgatesize,oldpc,pc);
                if (!(segdat[2] & 0x8000)) {
                        pclog("Int gate not present\n");
                        x86np("Int gate not present\n", (num << 3) | 2 | ext);
                        return;
                }
                seg = segdat[1];
                //                        pclog("Interrupt gate : %04X:%04X%04X\n",seg,segdat[3],segdat[0]);

                addr = seg & ~7;
                if (seg & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X INT\n", seg, gdt.limit);
                                x86gpf(NULL, (seg & ~3) | ext);
                                return;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X INT %i\n", seg, gdt.limit, ins);
                                x86gpf(NULL, (seg & ~3) | ext);
                                return;
                        }
                        addr += gdt.base;
                }
                /*                        if ((seg&3) < CPL)
                                        {
                                                pclog("INT to higher level\n");
                                                x86gpf(NULL,seg&~3);
                                                return;
                                        }*/
                cpl_override = 1;
                segdat2[0] = readmemw(0, addr);
                segdat2[1] = readmemw(0, addr + 2);
                segdat2[2] = readmemw(0, addr + 4);
                segdat2[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt)
                        return;
                oaddr = addr;

                if (DPL2 > CPL) {
                        pclog("INT to higher level 2\n");
                        x86gpf(NULL, (seg & ~3) | ext);
                        return;
                }
                if ((segdat2[2] & 0x1800) == 0x1800 && (cpu_state.eflags & VM_FLAG) && (DPL2 || (segdat2[2] & 0x400))) {
                        pclog("V86 calling int gate, not to ring 0\n");
                        x86gpf(NULL, (seg & ~3) | ext);
                        return;
                }
                seg_state_save(&st);
                // pclog("Type %04X\n",segdat2[2]);
                switch (segdat2[2] & 0x1F00) {
                case 0x1800:
                case 0x1900:
                case 0x1A00:
                case 0x1B00: /*Non-conforming*/
                        if (DPL2 < CPL) {
                                if (!(segdat2[2] & 0x8000)) {
                                        pclog("Int gate CS not present\n");
                                        x86np("Int gate CS not present\n", (segdat[1] & 0xfffc) | ext);
                                        return;
                                }
                                /*Load new stack*/
                                old_ss = SS;
                                oldsp = ESP;
                                cpl_override = 1;
                                if (stack_past_tss(DPL2)) {
                                        cpl_override = 0;
                                        x86ts(NULL, (tr.seg & ~3) | ext);
                                        return;
                                }
                                if (tr.access & 8) {
                                        addr = 4 + tr.base + (DPL2 * 8);
                                        newss = readmemw(0, addr + 4);
                                        newsp = readmeml(0, addr);
                                } else {
                                        addr = 2 + tr.base + (DPL2 * 4);
                                        newss = readmemw(0, addr + 2);
                                        newsp = readmemw(0, addr);
                                }
                                cpl_override = 0;
                                if (cpu_state.abrt)
                                        return;
                                if (!(newss & ~3)) {
                                        pclog("Int gate loading null SS\n");
                                        x86ts(NULL, (newss & ~3) | ext);
                                        return;
                                }
                                addr = newss & ~7;
                                if (newss & 4) {
                                        if (addr >= ldt.limit) {
                                                pclog("Bigger than LDT limit %04X %04X PMODEINT SS\n", newss, gdt.limit);
                                                x86ts(NULL, (newss & ~3) | ext);
                                                return;
                                        }
                                        addr += ldt.base;
                                } else {
                                        if (addr >= gdt.limit) {
                                                pclog("Bigger than GDT limit %04X %04X CSC\n", newss, gdt.limit);
                                                x86ts(NULL, (newss & ~3) | ext);
                                                return;
                                        }
                                        addr += gdt.base;
                                }
                                cpl_override = 1;
                                segdat3[0] = readmemw(0, addr);
                                segdat3[1] = readmemw(0, addr + 2);
                                segdat3[2] = readmemw(0, addr + 4);
                                segdat3[3] = readmemw(0, addr + 6);
                                cpl_override = 0;
                                if (cpu_state.abrt)
                                        return;
                                if (((newss & 3) != DPL2) || (DPL3 != DPL2)) {
                                        pclog("Int gate loading SS with wrong permissions\n");
                                        x86ts(NULL, (newss & ~3) | ext);
                                        return;
                                }
                                if ((segdat3[2] & 0x1A00) != 0x1200) {
                                        pclog("Int gate loading SS wrong type\n");
                                        x86ts(NULL, (newss & ~3) | ext);
                                        return;
                                }
                                if (!(segdat3[2] & 0x8000)) {
                                        pclog("Int gate loading SS not present\n");
                                        x86ss("Int gate loading SS not present\n", (newss & 0xfffc) | ext);
                                        return;
                                }
                                SS = newss;
                                set_stack32((segdat3[3] & 0x40) ? 1 : 0);
                                if (stack32)
                                        ESP = newsp;
                                else
                                        SP = newsp;
                                do_seg_load(&cpu_state.seg_ss, segdat3);

#ifdef CS_ACCESSED
                                cpl_override = 1;
                                writememw(0, addr + 4, segdat3[2] | 0x100); /*Set accessed bit*/
                                cpl_override = 0;
#endif

                                if (output)
                                        pclog("New stack %04X:%08X\n", SS, ESP);
                                cpl_override = 1;
                                oldcpl = new_cpl = DPL2;
                                cpu_state.seg_cs.access = DPL2 << 5; /*the pushes are the new ring's*/
                                if (type >= 0x800) {
                                        //                                                if (output) pclog("Push 32
                                        //                                                %i\n",eflags&VM_FLAG);
                                        if (cpu_state.eflags & VM_FLAG) {
                                                PUSHL(GS);
                                                PUSHL(FS);
                                                PUSHL(DS);
                                                PUSHL(ES);
                                                if (cpu_state.abrt)
                                                        goto push_failed;
                                                loadseg(0, &cpu_state.seg_ds);
                                                loadseg(0, &cpu_state.seg_es);
                                                loadseg(0, &cpu_state.seg_fs);
                                                loadseg(0, &cpu_state.seg_gs);
                                                cpl_override = 1; /*loadseg() clears it*/
                                        }
                                        PUSHL(old_ss);
                                        PUSHL(oldsp);
                                        PUSHL(cpu_state.flags | (cpu_state.eflags << 16));
                                        //                                                if (soft) pclog("Pushl CS %08X\n", CS);
                                        PUSHL(CS);
                                        //                                                if (soft) pclog("Pushl PC %08X\n", pc);
                                        PUSHL(cpu_state.pc);
                                        if (cpu_state.abrt)
                                                goto push_failed;
                                        //                                                if (output) pclog("32Stack
                                        //                                                %04X:%08X\n",SS,ESP);
                                } else {
                                        //                                                if (output) pclog("Push 16\n");
                                        PUSHW(old_ss);
                                        PUSHW(oldsp);
                                        PUSHW(cpu_state.flags);
                                        //                                                if (soft) pclog("Pushw CS %04X\n", CS);
                                        PUSHW(CS);
                                        //                                                if (soft) pclog("Pushw pc %04X\n", pc);
                                        PUSHW(cpu_state.pc);
                                        if (cpu_state.abrt)
                                                goto push_failed;
                                        //                                                if (output) pclog("16Stack
                                        //                                                %04X:%08X\n",SS,ESP);
                                }
                                cpl_override = 0;
                                cycles -= timing_int_pm_outer - timing_int_pm;
                                //                                        pclog("Non-confirming int gate, CS = %04X\n");
                                break;
                        } else if (DPL2 != CPL) {
                                pclog("Non-conforming int gate DPL != CPL\n");
                                x86gpf(NULL, (seg & ~3) | ext);
                                return;
                        }
                case 0x1C00:
                case 0x1D00:
                case 0x1E00:
                case 0x1F00: /*Conforming*/
                        if (!(segdat2[2] & 0x8000)) {
                                pclog("Int gate CS not present\n");
                                x86np("Int gate CS not present\n", (segdat[1] & 0xfffc) | ext);
                                return;
                        }
                        //                                if (!stack_changed && ssegs) restore_stack();
                        if (type > 0x800) {
                                PUSHL(cpu_state.flags | (cpu_state.eflags << 16));
                                //                                        if (soft) pclog("Pushlc CS %08X\n", CS);
                                PUSHL(CS);
                                //                                        if (soft) pclog("Pushlc PC %08X\n", pc);
                                PUSHL(cpu_state.pc);
                                if (cpu_state.abrt)
                                        goto push_failed;
                        } else {
                                PUSHW(cpu_state.flags);
                                //                                        if (soft) pclog("Pushwc CS %04X\n", CS);
                                PUSHW(CS);
                                //                                        if (soft) pclog("Pushwc PC %04X\n", pc);
                                PUSHW(cpu_state.pc);
                                if (cpu_state.abrt)
                                        goto push_failed;
                        }
                        new_cpl = CS & 3;
                        break;
                default:
                        pclog("Int gate CS not code segment - %04X %04X %04X %04X\n", segdat2[0], segdat2[1], segdat2[2],
                              segdat2[3]);
                        x86gpf(NULL, (seg & ~3) | ext);
                        return;
                }
                do_cs_load(seg, segdat2, oaddr, new_cpl);
                //                pclog("New CS = %04X\n",CS);
                if (type > 0x800)
                        cpu_state.pc = segdat[0] | (segdat[3] << 16);
                else
                        cpu_state.pc = segdat[0];

                cpu_state.eflags &= ~VM_FLAG;
                cpu_cur_status &= ~CPU_STATUS_V86;
                if (!(type & 0x100)) {
                        cpu_state.flags &= ~I_FLAG;
                        //                        pclog("INT %02X disabling interrupts %i\n",num,soft);
                }
                cpu_state.flags &= ~(T_FLAG | NT_FLAG);
                //                if (output) pclog("Final Stack %04X:%08X\n",SS,ESP);
                cycles -= timing_int_pm;
                break;

        case 0x500: /*Task gate*/
                if (!(segdat[2] & 0x8000)) {
                        pclog("Int task gate not present\n");
                        x86np("Int task gate not present\n", (num << 3) | 2 | ext);
                        return;
                }
                seg = segdat[1];
                if (read_tss(seg, segdat2, 0, x86gpf, ext))
                        return;
                optype = OPTYPE_INT;
                taskswitch(seg, segdat2, ext);
                optype = 0;
                break;

        default:
                pclog("Bad int gate type %04X   %04X %04X %04X %04X\n", segdat[2] & 0x1F00, segdat[0], segdat[1], segdat[2],
                      segdat[3]);
                x86gpf(NULL, (num * 8) + 2 + ext);
                return;
        }
        return;

push_failed:
        seg_state_restore(&st);
}

void pmodeiret(int is32) {
        uint32_t newsp;
        uint16_t newss;
        uint32_t tempflags, flagmask;
        uint16_t eflagmask;
        uint32_t newpc;
        uint16_t segdat[4], segdat2[4];
        uint16_t segs[4];
        uint16_t seg = 0;
        uint32_t addr, oaddr;
        uint32_t oldsp = ESP;
        if (is386 && (cpu_state.eflags & VM_FLAG)) {
                //                if (output) pclog("V86 IRET\n");
                if (IOPL != 3) {
                        pclog("V86 IRET! IOPL!=3\n");
                        x86gpf(NULL, 0);
                        return;
                }
                if (is32) {
                        newpc = POPL();
                        seg = POPL();
                        tempflags = POPL();
                        if (cpu_state.abrt) {
                                ESP = oldsp;
                                return;
                        }
                } else {
                        newpc = POPW();
                        seg = POPW();
                        tempflags = POPW();
                        if (cpu_state.abrt) {
                                ESP = oldsp;
                                return;
                        }
                }
                cpu_state.pc = newpc;
                cpu_state.seg_cs.base = seg << 4;
                cpu_state.seg_cs.limit = 0xFFFF;
                cpu_state.seg_cs.limit_low = 0;
                cpu_state.seg_cs.limit_high = 0xffff;
                CS = seg;
                cpu_state.flags = (cpu_state.flags & 0x3000) | (tempflags & 0xCFD5) | 2;
                cycles -= timing_iret_rm;
                return;
        }

        //        pclog("IRET %i\n",is32);
        // flushmmucache();
        //        if (output) pclog("Pmode IRET %04X:%04X ",CS,pc);

        if (cpu_state.flags & NT_FLAG) {
                //                pclog("NT IRET\n");
                cpl_override = 1;
                seg = readmemw(tr.base, 0);
                cpl_override = 0;
                if (cpu_state.abrt || read_tss(seg, segdat, 1, x86ts, 0))
                        return;
                taskswitch(seg, segdat, 0);
                return;
        }
        flagmask = 0xFFFF;
        eflagmask = 0xFFFF & ~VM_FLAG; /*V86 mode comes back below, and only at ring 0*/
        if (CPL) {
                flagmask &= ~0x3000;
                eflagmask &= ~(VIF_FLAG | VIP_FLAG);
        }
        if (IOPL < CPL)
                flagmask &= ~0x200;
        //        if (output) pclog("IRET %i %i %04X %i\n",CPL,IOPL,flagmask,is32);
        if (is32) {
                //                pclog("POP\n");
                newpc = POPL();
                seg = POPL();
                tempflags = POPL();
                if (cpu_state.abrt) {
                        ESP = oldsp;
                        return;
                }
                //                if (output) pclog("IRETD pop %08X %08X %08X\n",newpc,seg,tempflags);
                if (is386 && !CPL && ((tempflags >> 16) & VM_FLAG)) {
                        //                        pclog("IRETD to V86\n");

                        newsp = POPL();
                        newss = POPL();
                        segs[0] = POPL();
                        segs[1] = POPL();
                        segs[2] = POPL();
                        segs[3] = POPL();
                        if (cpu_state.abrt) {
                                ESP = oldsp;
                                return;
                        }
                        //                        pclog("Pop stack %04X:%04X\n",newss,newsp);
                        cpu_state.eflags = tempflags >> 16;
                        cpu_cur_status |= CPU_STATUS_V86;
                        loadseg(segs[0], &cpu_state.seg_es);
                        do_seg_v86_init(&cpu_state.seg_es);
                        loadseg(segs[1], &cpu_state.seg_ds);
                        do_seg_v86_init(&cpu_state.seg_ds);
                        cpu_cur_status |= CPU_STATUS_NOTFLATDS;
                        loadseg(segs[2], &cpu_state.seg_fs);
                        do_seg_v86_init(&cpu_state.seg_fs);
                        loadseg(segs[3], &cpu_state.seg_gs);
                        do_seg_v86_init(&cpu_state.seg_gs);

                        //                        pclog("V86 IRET %04X:%08X\n",SS,ESP);
                        //                        output=3;

                        cpu_state.pc = newpc & 0xffff;
                        cpu_state.seg_cs.base = seg << 4;
                        cpu_state.seg_cs.limit = 0xFFFF;
                        cpu_state.seg_cs.limit_low = 0;
                        cpu_state.seg_cs.limit_high = 0xffff;
                        CS = seg;
                        cpu_state.seg_cs.access = (3 << 5) | 2;
                        if (CPL == 3 && oldcpl != 3)
                                flushmmucache_cr3();
                        oldcpl = CPL;

                        ESP = newsp;
                        loadseg(newss, &cpu_state.seg_ss);
                        do_seg_v86_init(&cpu_state.seg_ss);
                        cpu_cur_status |= CPU_STATUS_NOTFLATSS;
                        use32 = 0;
                        cpu_cur_status &= ~CPU_STATUS_USE32;
                        cpu_state.flags = (tempflags & 0xFFD5) | 2;
                        cycles -= timing_iret_v86;
                        //                        pclog("V86 IRET to %04X:%04X  %04X:%04X  %04X %04X %04X %04X
                        //                        %i\n",CS,pc,SS,SP,DS,ES,FS,GS,abrt);
                        //                      if (CS==0xFFFF && pc==0xFFFFFFFF) timetolive=12;
                        /*                        {
                                                        dumpregs();
                                                        exit(-1);
                                                }*/
                        return;
                }
        } else {
                newpc = POPW();
                seg = POPW();
                tempflags = POPW();
                if (cpu_state.abrt) {
                        ESP = oldsp;
                        return;
                }
        }
        //        if (!is386) tempflags&=0xFFF;
        //        pclog("Returned to %04X:%08X %04X %04X %i\n",seg,newpc,flags,tempflags, ins);
        if (!(seg & ~3)) {
                pclog("IRET CS=0\n");
                ESP = oldsp;
                //                dumpregs();
                //                exit(-1);
                x86gpf(NULL, 0);
                return;
        }

        //        if (output) pclog("IRET %04X:%08X\n",seg,newpc);
        addr = seg & ~7;
        if (seg & 4) {
                if (addr >= ldt.limit) {
                        pclog("Bigger than LDT limit %04X %04X IRET\n", seg, gdt.limit);
                        ESP = oldsp;
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                addr += ldt.base;
        } else {
                if (addr >= gdt.limit) {
                        pclog("Bigger than GDT limit %04X %04X IRET\n", seg, gdt.limit);
                        ESP = oldsp;
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                addr += gdt.base;
        }
        if ((seg & 3) < CPL) {
                pclog("IRET to lower level\n");
                ESP = oldsp;
                x86gpf(NULL, seg & ~3);
                return;
        }
        cpl_override = 1;
        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(0, addr + 2);
        segdat[2] = readmemw(0, addr + 4);
        segdat[3] = readmemw(0, addr + 6);
        cpl_override = 0;
        if (cpu_state.abrt) {
                ESP = oldsp;
                return;
        }
        //        pclog("Seg type %04X %04X\n",segdat[2]&0x1F00,segdat[2]);

        switch (segdat[2] & 0x1F00) {
        case 0x1800:
        case 0x1900:
        case 0x1A00:
        case 0x1B00: /*Non-conforming code*/
                if ((seg & 3) != DPL) {
                        pclog("IRET NC DPL  %04X   %04X %04X %04X %04X\n", seg, segdat[0], segdat[1], segdat[2], segdat[3]);
                        ESP = oldsp;
                        //                        dumpregs();
                        //                        exit(-1);
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                break;
        case 0x1C00:
        case 0x1D00:
        case 0x1E00:
        case 0x1F00: /*Conforming code*/
                if ((seg & 3) < DPL) {
                        pclog("IRET C DPL\n");
                        ESP = oldsp;
                        x86gpf(NULL, seg & ~3);
                        return;
                }
                break;
        default:
                pclog("IRET CS != code seg\n");
                ESP = oldsp;
                x86gpf(NULL, seg & ~3);
                //                dumpregs();
                //                exit(-1);
                return;
        }
        if (!(segdat[2] & 0x8000)) {
                pclog("IRET CS not present %i  %04X %04X %04X\n", ins, segdat[0], segdat[1], segdat[2]);
                ESP = oldsp;
                x86np("IRET CS not present\n", seg & 0xfffc);
                return;
        }
        //        pclog("Seg %04X CPL %04X\n",seg,CPL);
        if ((seg & 3) == CPL) {
                //                pclog("Same level\n");
                CS = seg;
                do_seg_load(&cpu_state.seg_cs, segdat);
                cpu_state.seg_cs.access = (cpu_state.seg_cs.access & ~(3 << 5)) | ((CS & 3) << 5);
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
                set_use32(segdat[3] & 0x40);

#ifdef CS_ACCESSED
                cpl_override = 1;
                writememw(0, addr + 4, segdat[2] | 0x100); /*Set accessed bit*/
                cpl_override = 0;
#endif
                cycles -= timing_iret_pm;
        } else /*Return to outer level*/
        {
                oaddr = addr;
                if (output)
                        pclog("Outer level\n");
                if (is32) {
                        newsp = POPL();
                        newss = POPL();
                        if (cpu_state.abrt) {
                                ESP = oldsp;
                                return;
                        }
                } else {
                        newsp = POPW();
                        newss = POPW();
                        if (cpu_state.abrt) {
                                ESP = oldsp;
                                return;
                        }
                }

                if (output)
                        pclog("IRET load stack %04X:%04X\n", newss, newsp);

                if (!(newss & ~3)) {
                        pclog("IRET loading null SS\n");
                        ESP = oldsp;
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                addr = newss & ~7;
                if (newss & 4) {
                        if (addr >= ldt.limit) {
                                pclog("Bigger than LDT limit %04X %04X PMODEIRET SS\n", newss, gdt.limit);
                                ESP = oldsp;
                                x86gpf(NULL, newss & ~3);
                                return;
                        }
                        addr += ldt.base;
                } else {
                        if (addr >= gdt.limit) {
                                pclog("Bigger than GDT limit %04X %04X PMODEIRET\n", newss, gdt.limit);
                                ESP = oldsp;
                                x86gpf(NULL, newss & ~3);
                                return;
                        }
                        addr += gdt.base;
                }
                cpl_override = 1;
                segdat2[0] = readmemw(0, addr);
                segdat2[1] = readmemw(0, addr + 2);
                segdat2[2] = readmemw(0, addr + 4);
                segdat2[3] = readmemw(0, addr + 6);
                cpl_override = 0;
                if (cpu_state.abrt) {
                        ESP = oldsp;
                        return;
                }
                //                pclog("IRET SS sd2 %04X\n",segdat2[2]);
                //                if (((newss & 3) != DPL) || (DPL2 != DPL))
                if ((newss & 3) != (seg & 3)) {
                        pclog("IRET loading SS with wrong permissions  %04X %04X\n", newss, seg);
                        ESP = oldsp;
                        //                        dumpregs();
                        //                        exit(-1);
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                if ((segdat2[2] & 0x1A00) != 0x1200) {
                        pclog("IRET loading SS wrong type\n");
                        ESP = oldsp;
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                if (DPL2 != (seg & 3)) {
                        pclog("IRET loading SS with wrong permissions2 %i %i  %04X %04X\n", DPL2, seg & 3, newss, seg);
                        ESP = oldsp;
                        x86gpf(NULL, newss & ~3);
                        return;
                }
                if (!(segdat2[2] & 0x8000)) {
                        pclog("IRET loading SS not present\n");
                        ESP = oldsp;
                        x86ss("IRET loading SS not present\n", newss & 0xfffc);
                        return;
                }
                SS = newss;
                set_stack32((segdat2[3] & 0x40) ? 1 : 0);
                if (stack32)
                        ESP = newsp;
                else
                        SP = newsp;
                do_seg_load(&cpu_state.seg_ss, segdat2);

#ifdef SEL_ACCESSED
                cpl_override = 1;
                writememw(0, addr + 4, segdat2[2] | 0x100); /*Set accessed bit*/

#ifdef CS_ACCESSED
                writememw(0, oaddr + 4, segdat[2] | 0x100); /*Set accessed bit*/
#endif
                cpl_override = 0;
#endif
                /*Conforming segments don't change CPL, so CPL = RPL*/
                if (segdat[2] & 0x400)
                        segdat[2] = (segdat[2] & ~(3 << (5 + 8))) | ((seg & 3) << (5 + 8));

                CS = seg;
                do_seg_load(&cpu_state.seg_cs, segdat);
                cpu_state.seg_cs.access = (cpu_state.seg_cs.access & ~(3 << 5)) | ((CS & 3) << 5);
                if (CPL == 3 && oldcpl != 3)
                        flushmmucache_cr3();
                oldcpl = CPL;
                set_use32(segdat[3] & 0x40);

                check_seg_valid(&cpu_state.seg_ds);
                check_seg_valid(&cpu_state.seg_es);
                check_seg_valid(&cpu_state.seg_fs);
                check_seg_valid(&cpu_state.seg_gs);
                cycles -= timing_iret_pm_outer;
        }
        cpu_state.pc = newpc;
        cpu_state.flags = (cpu_state.flags & ~flagmask) | (tempflags & flagmask & 0xFFD5) | 2;
        if (is32)
                cpu_state.eflags = (cpu_state.eflags & ~eflagmask) | ((tempflags >> 16) & eflagmask);
        //        pclog("done\n");
}

/*Load a data segment, or SS, of a new task: what is wrong with its descriptor
  is an invalid TSS (#TS), not a #GP.*/
static void load_task_seg(uint16_t seg, x86seg *s, int ext) {
        if (cpu_state.abrt)
                return;
        loadseg(seg, s);
        if ((cpu_state.abrt & ABRT_MASK) == ABRT_GPF)
                x86ts(NULL, (seg & ~3) | ext);
        else if (cpu_state.abrt && (cpu_state.abrt & ABRT_MASK) != ABRT_PF)
                abrt_error |= ext;
}

/*Load the LDT of a new task; returns 1 if it cannot be*/
static int load_task_ldt(uint16_t seg, int ext) {
        uint16_t segdat[4];
        uint32_t addr = seg & ~7;

        ldt.seg = seg;
        ldt.base = 0;
        ldt.limit = 0;
        if (!(seg & ~3)) /*none: every selector of the LDT is past its limit*/
                return 0;
        if ((seg & 4) || addr >= gdt.limit) {
                x86ts(NULL, (seg & ~3) | ext);
                return 1;
        }
        addr += gdt.base;
        cpl_override = 1;
        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(0, addr + 2);
        segdat[2] = readmemw(0, addr + 4);
        segdat[3] = readmemw(0, addr + 6);
        cpl_override = 0;
        if (cpu_state.abrt)
                return 1;
        if ((segdat[2] & 0x9F00) != 0x8200) {
                pclog("TS LDT %04X is not a present LDT %04X\n", seg, segdat[2]);
                x86ts(NULL, (seg & ~3) | ext);
                return 1;
        }
        do_seg_load(&ldt, segdat);
        return 0;
}

/*Load CS of a new task (not a V86 one); returns 1 if it cannot be*/
static int load_task_cs(uint16_t seg, int ext) {
        uint16_t segdat[4];
        uint32_t addr = seg & ~7;

        if (!(seg & ~3)) {
                pclog("TS loading null CS\n");
                x86ts(NULL, ext);
                return 1;
        }
        if (addr >= ((seg & 4) ? ldt.limit : gdt.limit)) {
                pclog("TS CS %04X past its table\n", seg);
                x86ts(NULL, (seg & ~3) | ext);
                return 1;
        }
        addr += (seg & 4) ? ldt.base : gdt.base;
        cpl_override = 1;
        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(0, addr + 2);
        segdat[2] = readmemw(0, addr + 4);
        segdat[3] = readmemw(0, addr + 6);
        cpl_override = 0;
        if (cpu_state.abrt)
                return 1;
        if ((segdat[2] & 0x1800) != 0x1800 || ((segdat[2] & 0x400) ? (seg & 3) < DPL : (seg & 3) != DPL)) {
                pclog("TS CS %04X not code, or of another ring %04X\n", seg, segdat[2]);
                x86ts(NULL, (seg & ~3) | ext);
                return 1;
        }
        if (!(segdat[2] & 0x8000)) {
                x86np("TS loading CS not present\n", (seg & ~3) | ext);
                return 1;
        }
        do_cs_load(seg, segdat, addr, seg & 3);
        return 0;
}

/*Set or clear the busy bit of the TSS seg*/
static void set_tss_busy(uint16_t seg, int busy) {
        uint32_t addr = gdt.base + (seg & ~7) + 4;
        uint16_t access = readmemw(0, addr);

        if (!cpu_state.abrt)
                writememw(0, addr, busy ? (access | 0x200) : (access & ~0x200));
}

/*Switch to the task of the TSS seg, whose descriptor (checked by read_tss())
  is segdat, for a JMP, CALL, interrupt or IRET (optype). ext is the EXT bit
  of the error codes. Until the new task's state is in the registers an
  exception is the old task's, and then the new one's.*/
static void taskswitch(uint16_t seg, uint16_t *segdat, int ext) {
        static const int seg_offset32[6] = {0x48, 0x4C, 0x50, 0x54, 0x58, 0x5C}; /*ES, CS, SS, DS, FS, GS*/
        x86seg *const segs[6] = {&cpu_state.seg_es, &cpu_state.seg_cs, &cpu_state.seg_ss,
                                 &cpu_state.seg_ds, &cpu_state.seg_fs, &cpu_state.seg_gs};
        const int is32 = segdat[2] & 0x800;
        const int link = (optype == CALL || optype == OPTYPE_INT);
        uint32_t base, limit;
        uint32_t new_regs[8], new_cr3 = 0, new_pc, new_flags, old_flags;
        uint16_t new_segs[6], new_ldt;
        int c;

        base = segdat[1] | ((segdat[2] & 0xFF) << 16);
        limit = segdat[0];
        if (is386) {
                base |= (segdat[3] >> 8) << 24;
                limit |= (segdat[3] & 0xF) << 16;
                if (segdat[3] & 0x80)
                        limit = (limit << 12) | 0xFFF;
        }
        if (limit < (is32 ? 103 : 43)) {
                pclog("TSS %04X limit %X too low\n", seg, limit);
                x86ts(NULL, (seg & ~3) | ext);
                return;
        }

        cpu_386_flags_rebuild();
        old_flags = cpu_state.flags | (cpu_state.eflags << 16);
        if (optype == IRET)
                old_flags &= ~NT_FLAG;

        /*The old task's state, in its own TSS's format. The other fields (CR3,
          the LDT, the stacks) the CPU only reads.*/
        cpl_override = 1;
        if (tr.access & 8) {
                writememl(tr.base, 0x20, cpu_state.pc);
                writememl(tr.base, 0x24, old_flags);
                for (c = 0; c < 8; c++)
                        writememl(tr.base, 0x28 + c * 4, cpu_state.regs[c].l);
                for (c = 0; c < 6; c++)
                        writememl(tr.base, seg_offset32[c], segs[c]->seg);
        } else {
                writememw(tr.base, 0x0E, cpu_state.pc);
                writememw(tr.base, 0x10, old_flags);
                for (c = 0; c < 8; c++)
                        writememw(tr.base, 0x12 + c * 2, cpu_state.regs[c].w);
                for (c = 0; c < 4; c++)
                        writememw(tr.base, 0x22 + c * 2, segs[c]->seg);
        }

        if (is32) {
                new_cr3 = readmeml(base, 0x1C);
                new_pc = readmeml(base, 0x20);
                new_flags = readmeml(base, 0x24);
                for (c = 0; c < 8; c++)
                        new_regs[c] = readmeml(base, 0x28 + c * 4);
                for (c = 0; c < 6; c++)
                        new_segs[c] = readmemw(base, seg_offset32[c]);
                new_ldt = readmemw(base, 0x60);
        } else {
                new_pc = readmemw(base, 0x0E);
                new_flags = readmemw(base, 0x10);
                for (c = 0; c < 8; c++)
                        new_regs[c] = readmemw(base, 0x12 + c * 2) | 0xFFFF0000;
                for (c = 0; c < 4; c++)
                        new_segs[c] = readmemw(base, 0x22 + c * 2);
                new_segs[4] = new_segs[5] = 0;
                new_ldt = readmemw(base, 0x2A);
        }

        if (!cpu_state.abrt && !link)
                set_tss_busy(tr.seg, 0);
        if (!cpu_state.abrt && optype != IRET)
                set_tss_busy(seg, 1);
        if (!cpu_state.abrt && link)
                writememw(base, 0, tr.seg);
        cpl_override = 0;
        if (cpu_state.abrt)
                return;

        /*The new task from here on*/
        if (link)
                new_flags |= NT_FLAG;
        cr0 |= 8;
        tr.seg = seg;
        tr.base = base;
        tr.limit = limit;
        tr.access = (segdat[2] >> 8) | 2;
        intgatesize = is32 ? 32 : 16; /*of the error code, for an exception*/
        if (is32 && (cr0 >> 31)) {
                cr3 = new_cr3;
                flushmmucache();
        }
        cpu_state.pc = cpu_state.oldpc = new_pc;
        cpu_state.flags = (new_flags & 0xFFD5) | 2;
        cpu_state.eflags = is32 ? (new_flags >> 16) : (cpu_state.eflags & ~VM_FLAG);
        cpu_386_flags_extract();
        for (c = 0; c < 8; c++)
                cpu_state.regs[c].l = new_regs[c];
        /*The selectors are all there, not valid until each is loaded*/
        for (c = 0; c < 6; c++) {
                segs[c]->seg = new_segs[c];
                if (c != 1) {
                        segs[c]->base = -1;
                        segs[c]->access = 0;
                }
        }
        cpu_cur_status |= CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTFLATSS;

        if (load_task_ldt(new_ldt, ext))
                return;

        if (cpu_state.eflags & VM_FLAG) {
                cpu_cur_status |= CPU_STATUS_V86;
                loadcs(new_segs[1]);
                set_use32(0);
                for (c = 0; c < 6; c++) {
                        if (c != 1) {
                                loadseg(new_segs[c], segs[c]);
                                do_seg_v86_init(segs[c]);
                        }
                }
                cpu_cur_status |= CPU_STATUS_NOTFLATDS | CPU_STATUS_NOTFLATSS;
                return;
        }
        cpu_cur_status &= ~CPU_STATUS_V86;
        if (load_task_cs(new_segs[1], ext))
                return;
        load_task_seg(new_segs[2], &cpu_state.seg_ss, ext);
        load_task_seg(new_segs[3], &cpu_state.seg_ds, ext);
        load_task_seg(new_segs[0], &cpu_state.seg_es, ext);
        if (is386) {
                load_task_seg(new_segs[4], &cpu_state.seg_fs, ext);
                load_task_seg(new_segs[5], &cpu_state.seg_gs, ext);
        }
}

void sysenter(void) {
        cpu_state.eflags &= ~VM_FLAG;
        cpu_state.flags &= ~I_FLAG;

        ESP = sysenter_esp;
        cpu_state.pc = sysenter_eip;

        cpu_state.seg_cs.seg = sysenter_cs & 0xfffc;
        cpu_state.seg_cs.base = 0;
        cpu_state.seg_cs.limit_low = 0;
        cpu_state.seg_cs.limit = 0xffffffff;
        cpu_state.seg_cs.limit_high = 0xffffffff;
        cpu_state.seg_cs.access = 0x1b;
        cpu_state.seg_cs.checked = 1;
        oldcpl = 0;

        cpu_state.seg_ss.seg = (sysenter_cs & 0xfffc) + 8;
        cpu_state.seg_ss.base = 0;
        cpu_state.seg_ss.limit_low = 0;
        cpu_state.seg_ss.limit = 0xffffffff;
        cpu_state.seg_ss.limit_high = 0xffffffff;
        cpu_state.seg_ss.access = 0x13;
        cpu_state.seg_ss.checked = 1;

        cpu_cur_status &= ~(CPU_STATUS_NOTFLATSS | CPU_STATUS_V86);
        cpu_cur_status |= (CPU_STATUS_USE32 | CPU_STATUS_STACK32 | CPU_STATUS_PMODE);
        set_use32(1);
        set_stack32(1);

        //        pclog("syscall to %04x:%08x %04x:%08x\n", CS, cpu_state.pc, SS, ESP);
}

void sysexit(void) {
        ESP = ECX;
        cpu_state.pc = EDX;

        cpu_state.seg_cs.seg = (sysenter_cs | 3) + 16;
        cpu_state.seg_cs.base = 0;
        cpu_state.seg_cs.limit_low = 0;
        cpu_state.seg_cs.limit = 0xffffffff;
        cpu_state.seg_cs.limit_high = 0xffffffff;
        cpu_state.seg_cs.access = 0x7b;
        cpu_state.seg_cs.checked = 1;
        oldcpl = 3;

        cpu_state.seg_ss.seg = (sysenter_cs | 3) + 24;
        cpu_state.seg_ss.base = 0;
        cpu_state.seg_ss.limit_low = 0;
        cpu_state.seg_ss.limit = 0xffffffff;
        cpu_state.seg_ss.limit_high = 0xffffffff;
        cpu_state.seg_ss.access = 0x73;
        cpu_state.seg_ss.checked = 1;

        cpu_cur_status &= ~(CPU_STATUS_NOTFLATSS | CPU_STATUS_V86);
        cpu_cur_status |= (CPU_STATUS_USE32 | CPU_STATUS_STACK32 | CPU_STATUS_PMODE);
        flushmmucache_cr3();
        set_use32(1);
        set_stack32(1);

        //        pclog("sysexit to %04x:%08x %04x:%08x\n", CS, cpu_state.pc, SS, ESP);
}

void x86_smi_trigger(void) { cpu_state.smi_pending = 1; }

static void smi_write_descriptor_cache(uint32_t addr, x86seg *seg) {
        writememl(0, addr + 8, seg->seg | (seg->access << 16) | (seg->access2 << 24));
        writememl(0, addr + 4, seg->base);
        writememl(0, addr, seg->limit);
}
static void smi_load_descriptor_cache(uint32_t addr, x86seg *seg) {
        uint32_t temp;

        temp = readmeml(0, addr + 8);
        seg->base = readmeml(0, addr + 4);
        seg->limit = readmeml(0, addr);
        seg->seg = temp & 0xffff;
        seg->access = temp >> 16;
        seg->access2 = temp >> 24;
        if ((seg->access & 0x18) != 0x10 || !(seg->access & (1 << 2))) /*expand-down*/
        {
                seg->limit_high = seg->limit;
                seg->limit_low = 0;
        } else {
                seg->limit_high = (seg->access2 & 0x40) ? 0xffffffff : 0xffff;
                seg->limit_low = seg->limit + 1;
        }
}

static void smi_load_smi_selector(x86seg *seg) {
        seg->seg = 0;
        seg->base = 0;
        seg->limit = 0xffffffff;
        seg->limit_low = 0;
        seg->limit_high = 0xffffffff;
        seg->access = (3 << 5) | 2;
        seg->access2 = 0;
}

void cyrix_write_seg_descriptor(uint32_t addr, x86seg *seg) {
        writememl(0, addr, (seg->limit_raw & 0xffff) | (seg->base << 16));
        writememl(0, addr + 4,
                  ((seg->base >> 16) & 0xff) | (seg->access << 8) | (seg->limit_raw & 0xf0000) | (seg->access2 << 16) |
                          (seg->base & 0xff000000));
}

void cyrix_load_seg_descriptor(uint32_t addr, x86seg *seg) {
        uint16_t segdat[4], selector;

        segdat[0] = readmemw(0, addr);
        segdat[1] = readmemw(0, addr + 2);
        segdat[2] = readmemw(0, addr + 4);
        segdat[3] = readmemw(0, addr + 6);
        selector = readmemw(0, addr + 8);

        if (!cpu_state.abrt) {
                do_seg_load(seg, segdat);
                seg->seg = selector;
                seg->checked = 0;
                if (seg == &cpu_state.seg_ds) {
                        if (seg->base == 0 && seg->limit_low == 0 && seg->limit_high == 0xffffffff)
                                cpu_cur_status &= ~CPU_STATUS_NOTFLATDS;
                        else
                                cpu_cur_status |= CPU_STATUS_NOTFLATDS;
                        codegen_flat_ds = 0;
                }
                if (seg == &cpu_state.seg_ss) {
                        if (seg->base == 0 && seg->limit_low == 0 && seg->limit_high == 0xffffffff)
                                cpu_cur_status &= ~CPU_STATUS_NOTFLATSS;
                        else
                                cpu_cur_status |= CPU_STATUS_NOTFLATSS;
                        set_stack32((segdat[3] & 0x40) ? 1 : 0);
                        codegen_flat_ss = 0;
                }
        }
}

void x86_smi_enter(void) {
        uint32_t old_cr0 = cr0;

        if (smram_enable)
                smram_enable();
        flushmmucache();

        cpu_386_flags_rebuild();
        cpl_override = 1;
        cr0 = 0; /*Disable MMU*/

        if (cpu_iscyrix) {
                uint32_t base;

                if (!(cyrix.smhr & SMHR_VALID))
                        cyrix.smhr = (cyrix.arr[3].base + cyrix.arr[3].size) | SMHR_VALID;
                base = cyrix.smhr & SMHR_ADDR_MASK;

                writememl(0, base - 4, dr[7]);
                writememl(0, base - 8, cpu_state.flags | (cpu_state.eflags << 16));
                writememl(0, base - 0xc, old_cr0);
                writememl(0, base - 0x10, cpu_state.oldpc);
                writememl(0, base - 0x14, cpu_state.pc);
                writememl(0, base - 0x18, CS | (CPL << 21));
                cyrix_write_seg_descriptor(base - 0x20, &cpu_state.seg_cs);
                writememl(0, base - 0x24, 0);

                cpl_override = 0;

                cpu_cur_status = CPU_STATUS_SMM;
                cpu_state.flags = 2;
                cpu_state.eflags = 0;
                cpu_state.pc = 0;
                cr0 &= ~((1 << 0) | (1 << 2) | (1 << 3) | (1 << 31));
                dr[7] = 0x400;
                cpu_state.seg_cs.seg = cyrix.arr[3].base >> 4; /*Guess*/
                cpu_state.seg_cs.base = cyrix.arr[3].base;
                cpu_state.seg_cs.limit = 0xffffffff;
                cpu_state.seg_cs.limit_low = 0;
                cpu_state.seg_cs.limit_high = 0xffffffff;
                cpu_state.seg_cs.access = (0 << 5) | 2;

                use32 = 0;
                stack32 = 0;
        } else {
                writememl(0, cpu_state.smbase + 0x8000 + 0x7ffc, old_cr0);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7ff8, cr3);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7ff4, cpu_state.flags | (cpu_state.eflags << 16));
                writememl(0, cpu_state.smbase + 0x8000 + 0x7ff0, cpu_state.pc);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fec, EDI);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fe8, ESI);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fe4, EBP);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fe0, ESP);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fdc, EBX);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fd8, EDX);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fd4, ECX);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fd0, EAX);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fcc, dr[6]);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fc8, dr[7]);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fc4, tr.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fc0, ldt.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fbc, cpu_state.seg_gs.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fb8, cpu_state.seg_fs.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fb4, cpu_state.seg_ds.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fb0, cpu_state.seg_ss.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fac, cpu_state.seg_cs.seg);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7fa8, cpu_state.seg_es.seg);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f9c, &tr);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f90, &idt);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f84, &gdt);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f78, &ldt);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f6c, &cpu_state.seg_gs);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f60, &cpu_state.seg_fs);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f54, &cpu_state.seg_ds);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f48, &cpu_state.seg_ss);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f3c, &cpu_state.seg_cs);
                smi_write_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f30, &cpu_state.seg_es);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7f28, cr4);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7ef8, cpu_state.smbase);
                writememl(0, cpu_state.smbase + 0x8000 + 0x7efc, 0x00020000);
                cpl_override = 0;

                cpu_cur_status = CPU_STATUS_SMM;
                cpu_state.flags = 2;
                cpu_state.eflags = 0;
                cpu_state.pc = 0x8000;
                cr0 &= ~((1 << 0) | (1 << 2) | (1 << 3) | (1 << 31));
                dr[7] = 0x400;
                smi_load_smi_selector(&cpu_state.seg_ds);
                smi_load_smi_selector(&cpu_state.seg_es);
                smi_load_smi_selector(&cpu_state.seg_fs);
                smi_load_smi_selector(&cpu_state.seg_gs);
                smi_load_smi_selector(&cpu_state.seg_ss);
                cpu_state.seg_cs.seg = 0x3000;
                cpu_state.seg_cs.base = cpu_state.smbase;
                cpu_state.seg_cs.limit = 0xffffffff;
                cpu_state.seg_cs.limit_low = 0;
                cpu_state.seg_cs.limit_high = 0xffffffff;
                cpu_state.seg_cs.access = (0 << 5) | 2;

                use32 = 0;
                stack32 = 0;
        }

        oldcpl = 0;

        //        pclog("x86_smi_enter\n");
}

void x86_smi_leave(void) {
        uint32_t temp;
        uint32_t new_cr0;

        if (cpu_iscyrix) {
                uint32_t base = cyrix.smhr & SMHR_ADDR_MASK;

                cpl_override = 1;
                dr[7] = readmeml(0, base - 4);
                temp = readmeml(0, base - 8);
                cpu_state.flags = temp & 0xffff;
                cpu_state.eflags = temp >> 16;
                new_cr0 = readmeml(0, base - 0xc);
                cpu_state.pc = readmeml(0, base - 0x14);
                cyrix_load_seg_descriptor(base - 0x20, &cpu_state.seg_cs);
                cpl_override = 0;

                cr0 = new_cr0;
        } else {
                cpl_override = 1;
                new_cr0 = readmeml(0, cpu_state.smbase + 0x8000 + 0x7ffc);
                cr3 = readmeml(0, cpu_state.smbase + 0x8000 + 0x7ff8);
                temp = readmeml(0, cpu_state.smbase + 0x8000 + 0x7ff4);
                cpu_state.flags = temp & 0xffff;
                cpu_state.eflags = temp >> 16;
                cpu_state.pc = readmeml(0, cpu_state.smbase + 0x8000 + 0x7ff0);
                EDI = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fec);
                ESI = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fe8);
                EBP = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fe4);
                ESP = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fe0);
                EBX = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fdc);
                EDX = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fd8);
                ECX = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fd4);
                EAX = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fd0);
                dr[6] = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fcc);
                dr[7] = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fc8);
                tr.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fc4);
                ldt.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fc0);
                cpu_state.seg_gs.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fbc);
                cpu_state.seg_fs.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fb8);
                cpu_state.seg_ds.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fb4);
                cpu_state.seg_ss.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fb0);
                cpu_state.seg_cs.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fac);
                cpu_state.seg_es.seg = readmeml(0, cpu_state.smbase + 0x8000 + 0x7fa8);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f9c, &tr);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f90, &idt);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f84, &gdt);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f78, &ldt);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f6c, &cpu_state.seg_gs);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f60, &cpu_state.seg_fs);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f54, &cpu_state.seg_ds);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f48, &cpu_state.seg_ss);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f3c, &cpu_state.seg_cs);
                smi_load_descriptor_cache(cpu_state.smbase + 0x8000 + 0x7f30, &cpu_state.seg_es);
                cr4 = readmeml(0, cpu_state.smbase + 0x8000 + 0x7f28);
                cpu_state.smbase = readmeml(0, cpu_state.smbase + 0x8000 + 0x7ef8);
                cpl_override = 0;

                cr0 = new_cr0;
        }

        cpu_386_flags_extract();
        cpu_cur_status = 0;
        use32 = stack32 = 0;
        if (cr0 & 1) {
                cpu_cur_status |= CPU_STATUS_PMODE;
                if (cpu_state.eflags & VM_FLAG)
                        cpu_cur_status |= CPU_STATUS_V86;
                else {
                        if (cpu_state.seg_cs.access2 & 0x40) {
                                cpu_cur_status |= CPU_STATUS_USE32;
                                use32 = 0x300;
                        }
                        if (cpu_state.seg_ss.access2 & 0x40) {
                                cpu_cur_status |= CPU_STATUS_STACK32;
                                stack32 = 1;
                        }
                }
        }
        if (!(cpu_state.seg_ds.base == 0 && cpu_state.seg_ds.limit_low == 0 && cpu_state.seg_ds.limit_high == 0xffffffff))
                cpu_cur_status |= CPU_STATUS_NOTFLATDS;
        if (!(cpu_state.seg_ss.base == 0 && cpu_state.seg_ss.limit_low == 0 && cpu_state.seg_ss.limit_high == 0xffffffff))
                cpu_cur_status |= CPU_STATUS_NOTFLATSS;

        if (smram_disable)
                smram_disable();
        flushmmucache();

        oldcpl = CPL;

        //        pclog("x86_smi_leave\n");
}
