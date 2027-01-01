/*
  The host's own CPU as one more core for test-386 (--core hardware): it runs
  the same programs, from the same state, in a virtual machine of the Windows
  Hypervisor Platform. With it the tests themselves are checked against a real
  chip, and "x87-capture" writes down what it does.

  Only on x86-64 Windows with that feature turned on; the DLL is looked for
  when it is asked for, so test-386 starts without it. It is a tool for who
  writes tests, not part of the test run: ctest does not use it.

  Nearly everything runs on the chip itself, but not what the hypervisor does
  in its place: task switches (Intel's VMX has the hypervisor do them), CPUID,
  MSRs and port accesses. And the chip is a current one: what an older one does
  otherwise, or what the manuals leave undefined, it does not tell.

  Copyright (C) 2027 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "x86_flags.h"
#include "x87.h"
#include "mem.h"

#include "test_386.h"
#include "test_hardware.h"

#ifdef TEST_WITH_HARDWARE

/* windows.h has its own ideas about these names */
#undef cs
#undef ds
#undef es
#undef ss
#undef gs
#undef CS
#undef DS
#undef ES
#undef SS
#undef FS
#undef GS
#undef cr0
#undef cycles
#undef CPL
#undef IOPL
#include <windows.h>
#include <winhvplatform.h>

#define GUEST_BYTES 0x400000 /* the tests use the first 4 MB */

static __typeof__(WHvCreatePartition) *create_partition;
static __typeof__(WHvSetPartitionProperty) *set_property;
static __typeof__(WHvSetupPartition) *setup_partition;
static __typeof__(WHvMapGpaRange) *map_range;
static __typeof__(WHvCreateVirtualProcessor) *create_cpu;
static __typeof__(WHvDeleteVirtualProcessor) *delete_cpu;
static __typeof__(WHvRunVirtualProcessor) *run_cpu;
static __typeof__(WHvCancelRunVirtualProcessor) *cancel_cpu;
static __typeof__(WHvGetVirtualProcessorRegisters) *get_registers;
static __typeof__(WHvSetVirtualProcessorRegisters) *set_registers;

static WHV_PARTITION_HANDLE partition;
static uint8_t *guest;

uint32_t hw_stop_at, hw_halts;
uint32_t hw_copy = GUEST_BYTES;
hw_fpu_t hw_fpu;
int hw_fpu_set, hw_mmx, hw_shutdown, hw_unsupported;

/* ---- A limit to the time a run takes: most end at a JMP to itself ---- */

static HANDLE run_started;
static volatile LONG running;

static DWORD WINAPI watchdog(LPVOID p) {
        LARGE_INTEGER hz, t;
        long long end;

        QueryPerformanceFrequency(&hz);
        for (;;) {
                WaitForSingleObject(run_started, INFINITE);
                QueryPerformanceCounter(&t);
                end = t.QuadPart + hz.QuadPart / 1000;
                while (running && t.QuadPart < end)
                        QueryPerformanceCounter(&t);
                while (running) {
                        cancel_cpu(partition, 0, 0);
                        Sleep(0);
                }
        }
        return 0;
}

static void check(HRESULT r, const char *what) {
        if (FAILED(r)) {
                fprintf(stderr, "Windows Hypervisor Platform: %s failed (%08lx)\n", what, (unsigned long)r);
                exit(77);
        }
}

int hw_init(void) {
        HMODULE dll = LoadLibraryA("WinHvPlatform.dll");
        WHV_PARTITION_PROPERTY prop;
        WHV_EXTENDED_VM_EXITS exits;

        if (!dll) {
                fprintf(stderr, "no Windows Hypervisor Platform here\n");
                return 1;
        }
#define GET(var, name) var = (__typeof__(var))(void *)GetProcAddress(dll, #name)
        GET(create_partition, WHvCreatePartition);
        GET(set_property, WHvSetPartitionProperty);
        GET(setup_partition, WHvSetupPartition);
        GET(map_range, WHvMapGpaRange);
        GET(create_cpu, WHvCreateVirtualProcessor);
        GET(delete_cpu, WHvDeleteVirtualProcessor);
        GET(run_cpu, WHvRunVirtualProcessor);
        GET(cancel_cpu, WHvCancelRunVirtualProcessor);
        GET(get_registers, WHvGetVirtualProcessorRegisters);
        GET(set_registers, WHvSetVirtualProcessorRegisters);
        check(create_partition(&partition), "creating a partition");
        memset(&prop, 0, sizeof(prop));
        prop.ProcessorCount = 1;
        check(set_property(partition, WHvPartitionPropertyCodeProcessorCount, &prop, sizeof(prop)), "one CPU");
        memset(&exits, 0, sizeof(exits));
        exits.ExceptionExit = 1;
        memset(&prop, 0, sizeof(prop));
        prop.ExtendedVmExits = exits;
        check(set_property(partition, WHvPartitionPropertyCodeExtendedVmExits, &prop, sizeof(prop)), "exits");
        memset(&prop, 0, sizeof(prop));
        prop.ExceptionExitBitmap = 1 << 1; /* #DB: hw_stop_at */
        check(set_property(partition, WHvPartitionPropertyCodeExceptionExitBitmap, &prop, sizeof(prop)), "the exit on #DB");
        check(setup_partition(partition), "setting up the partition");
        guest = VirtualAlloc(NULL, GUEST_BYTES, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        check(map_range(partition, guest, 0, GUEST_BYTES,
                        WHvMapGpaRangeFlagRead | WHvMapGpaRangeFlagWrite | WHvMapGpaRangeFlagExecute),
              "mapping the memory");
        check(create_cpu(partition, 0, 0), "creating the CPU");
        run_started = CreateSemaphore(NULL, 0, 1000, NULL);
        CreateThread(NULL, 0, watchdog, NULL, 0, NULL);
        return 0;
}

/* ---- Registers ---- */

enum { R_GPR, R_RIP = 8, R_FLAGS, R_ES, R_CS, R_SS, R_DS, R_FS, R_GS, R_LDTR, R_TR, R_IDTR, R_GDTR, R_CR0, R_CR2, R_CR3, R_CR4,
       R_DR0, R_DR6, R_DR7, R_FP, R_FPCS = R_FP + 8, R_COUNT };
static const WHV_REGISTER_NAME names[R_COUNT] = {
        WHvX64RegisterRax, WHvX64RegisterRcx, WHvX64RegisterRdx, WHvX64RegisterRbx, WHvX64RegisterRsp, WHvX64RegisterRbp,
        WHvX64RegisterRsi, WHvX64RegisterRdi, WHvX64RegisterRip, WHvX64RegisterRflags, WHvX64RegisterEs, WHvX64RegisterCs,
        WHvX64RegisterSs, WHvX64RegisterDs, WHvX64RegisterFs, WHvX64RegisterGs, WHvX64RegisterLdtr, WHvX64RegisterTr,
        WHvX64RegisterIdtr, WHvX64RegisterGdtr, WHvX64RegisterCr0, WHvX64RegisterCr2, WHvX64RegisterCr3, WHvX64RegisterCr4,
        WHvX64RegisterDr0, WHvX64RegisterDr6, WHvX64RegisterDr7, WHvX64RegisterFpMmx0, WHvX64RegisterFpMmx1,
        WHvX64RegisterFpMmx2, WHvX64RegisterFpMmx3, WHvX64RegisterFpMmx4, WHvX64RegisterFpMmx5, WHvX64RegisterFpMmx6,
        WHvX64RegisterFpMmx7, WHvX64RegisterFpControlStatus};
static WHV_REGISTER_VALUE v[R_COUNT];

static x86seg *const *segments(void) {
        static x86seg *s[6];

        s[0] = &cpu_state.seg_es;
        s[1] = &cpu_state.seg_cs;
        s[2] = &cpu_state.seg_ss;
        s[3] = &cpu_state.seg_ds;
        s[4] = &cpu_state.seg_fs;
        s[5] = &cpu_state.seg_gs;
        return s;
}

/* MetaPC does not keep a segment's limit and size as its descriptor has them: they come from the table */
static void to_hw(int r, const x86seg *s, int mode) { /* mode: 0 protected, 1 V86, 2 real */
        WHV_X64_SEGMENT_REGISTER *h = &v[r].Segment;

        memset(h, 0, sizeof(*h));
        h->Base = s->base;
        h->Selector = s->seg;
        if (mode) {
                h->Limit = 0xffff;
                h->Attributes = mode == 1 ? 0xf3 : 0x93;
        } else if (s->seg & ~3) {
                const uint8_t *d = &ram[((s->seg & 4) ? ldt.base : gdt.base) + (s->seg & ~7)];

                h->Limit = d[0] | d[1] << 8 | (d[6] & 15) << 16;
                if (d[6] & 0x80)
                        h->Limit = h->Limit << 12 | 0xfff;
                h->Attributes = s->access | 1 | (d[6] & 0xf0) << 8;
        }
}
static void from_hw(int r, x86seg *s) {
        const WHV_X64_SEGMENT_REGISTER *h = &v[r].Segment;

        s->base = h->Base;
        s->seg = h->Selector;
        s->access = h->Attributes & 0xff;
        s->limit = s->limit_raw = h->Limit;
        s->limit_low = 0;
        s->limit_high = h->Limit;
        if ((h->Attributes & 0x1c) == 0x14) { /* expand-down */
                s->limit_low = h->Limit + 1;
                s->limit_high = h->Default ? 0xffffffff : 0xffff;
        }
        s->checked = 0;
}

static void load_state(void) {
        const x86seg *s;
        int c, mode;

        memset(v, 0, sizeof(v));
        mode = !(cpu_state.CR0.l & 1) ? 2 : (cpu_state.eflags & VM_FLAG) ? 1 : 0;
        flags_rebuild();
        for (c = 0; c < 8; c++)
                v[R_GPR + c].Reg64 = cpu_state.regs[c].l;
        v[R_RIP].Reg64 = cpu_state.pc;
        v[R_FLAGS].Reg64 = ((uint32_t)cpu_state.eflags << 16 | cpu_state.flags | 2) & 0x3f7fd7;
        for (c = 0; c < 6; c++) {
                s = segments()[c];
                to_hw(R_ES + c, s, mode);
                if (mode == 2 && c == 1)
                        v[R_ES + c].Segment.Attributes = 0x9b;
        }
        if (ldt.seg & ~3) {
                v[R_LDTR].Segment.Base = ldt.base;
                v[R_LDTR].Segment.Limit = ldt.limit;
                v[R_LDTR].Segment.Selector = ldt.seg;
                v[R_LDTR].Segment.Attributes = 0x82;
        }
        v[R_TR].Segment.Base = tr.base;
        v[R_TR].Segment.Limit = tr.limit;
        v[R_TR].Segment.Selector = tr.seg;
        v[R_TR].Segment.Attributes = 0x8b;
        v[R_IDTR].Table.Base = idt.base;
        v[R_IDTR].Table.Limit = idt.limit;
        v[R_GDTR].Table.Base = gdt.base;
        v[R_GDTR].Table.Limit = gdt.limit;
        v[R_CR0].Reg64 = (cpu_state.CR0.l & ~0x60000000) | 0x10;
        v[R_CR2].Reg64 = cr2;
        v[R_CR3].Reg64 = cr3;
        v[R_CR4].Reg64 = cr4 & 0x5f;
        v[R_DR6].Reg64 = 0xffff0ff0;
        v[R_DR7].Reg64 = 0x400;
        if (hw_stop_at) {
                v[R_DR0].Reg64 = hw_stop_at;
                v[R_DR7].Reg64 |= 2;
        }
        if (hw_fpu_set) {
                for (c = 0; c < 8; c++) {
                        v[R_FP + c].Fp.AsUINT128.Low64 = hw_fpu.st[c].man;
                        v[R_FP + c].Fp.AsUINT128.High64 = hw_fpu.st[c].se;
                }
                v[R_FPCS].FpControlStatus.FpControl = hw_fpu.cw;
                v[R_FPCS].FpControlStatus.FpStatus = hw_fpu.sw;
                v[R_FPCS].FpControlStatus.FpTag = hw_fpu.full;
        } else {
                v[R_FPCS].FpControlStatus.FpControl = (cpu_state.npxc & ~0x300) | 0x200; /* doubles, as MetaPC's */
                v[R_FPCS].FpControlStatus.FpStatus = (cpu_state.npxs & ~0x3800) | (cpu_state.TOP & 7) << 11;
                for (c = 0; c < 8; c++) {
                        /* in the order of the stack */
                        int r = (cpu_state.TOP + c) & 7;
                        long double x = cpu_state.ST[r];

                        memcpy(&v[R_FP + c], &x, 10);
                        if (hw_mmx) {
                                v[R_FP + c].Fp.AsUINT128.Low64 = cpu_state.MM[r].q;
                                v[R_FP + c].Fp.AsUINT128.High64 = 0xffff;
                        }
                        if (cpu_state.tag[r] & TAG_VALID)
                                v[R_FPCS].FpControlStatus.FpTag |= 1 << r;
                }
        }
}

static void save_state(void) {
        uint32_t flags = v[R_FLAGS].Reg32;
        int c;

        for (c = 0; c < 8; c++)
                cpu_state.regs[c].l = v[R_GPR + c].Reg32;
        cpu_state.pc = v[R_RIP].Reg32;
        cpu_state.flags = flags;
        cpu_state.eflags = flags >> 16;
        flags_extract();
        for (c = 0; c < 6; c++)
                from_hw(R_ES + c, segments()[c]);
        /* MetaPC keeps the CPL as CS's DPL, which is not so for conforming code */
        cpu_state.seg_cs.access = (cpu_state.seg_cs.access & ~0x60) | (cpu_state.seg_ss.access & 0x60);
        from_hw(R_LDTR, &ldt);
        from_hw(R_TR, &tr);
        idt.base = v[R_IDTR].Table.Base;
        idt.limit = v[R_IDTR].Table.Limit;
        gdt.base = v[R_GDTR].Table.Base;
        gdt.limit = v[R_GDTR].Table.Limit;
        cpu_state.CR0.l = v[R_CR0].Reg32;
        cr2 = v[R_CR2].Reg32;
        cr3 = v[R_CR3].Reg32;
        cr4 = v[R_CR4].Reg32;
        dr[6] = v[R_DR6].Reg32;
        use32 = v[R_CS].Segment.Default ? 0x300 : 0;
        stack32 = v[R_SS].Segment.Default;
        for (c = 0; c < 8; c++) {
                hw_fpu.st[c].man = v[R_FP + c].Fp.AsUINT128.Low64;
                hw_fpu.st[c].se = v[R_FP + c].Fp.AsUINT128.High64;
        }
        hw_fpu.cw = v[R_FPCS].FpControlStatus.FpControl;
        hw_fpu.sw = v[R_FPCS].FpControlStatus.FpStatus;
        hw_fpu.full = v[R_FPCS].FpControlStatus.FpTag;
        cpu_state.npxc = hw_fpu.cw;
        cpu_state.npxs = hw_fpu.sw & ~0x3800;
        cpu_state.TOP = (hw_fpu.sw >> 11) & 7;
        for (c = 0; c < 8; c++) {
                int r = (cpu_state.TOP + c) & 7;
                long double x;

                memcpy(&x, &hw_fpu.st[c], 10);
                if (hw_mmx)
                        cpu_state.MM[r].q = hw_fpu.st[c].man;
                else
                        cpu_state.ST[r] = x;
                cpu_state.tag[r] = (hw_fpu.full >> r) & 1 ? TAG_VALID : TAG_EMPTY;
        }
        cpu_state.ismmx = hw_mmx && hw_fpu.full == 0xff;
}

/* Runs until a JMP to itself, a HLT, hw_stop_at or a shutdown; cycs is not used */
void hw_exec(int cycs) {
        int c, ended = 0, tries;

        memcpy(guest, ram, hw_copy);
        for (c = 0; c < 256 && hw_halts; c++) /* a HLT ends the run at once */
                guest[hw_halts + c * 16] = 0xf4;
        load_state();
        check(set_registers(partition, 0, names, R_COUNT, v), "setting the registers");
        hw_shutdown = hw_unsupported = 0;
        for (tries = 0; tries < 200 && !ended; tries++) {
                WHV_RUN_VP_EXIT_CONTEXT x;

                running = 1;
                ReleaseSemaphore(run_started, 1, NULL);
                check(run_cpu(partition, 0, &x, sizeof(x)), "running");
                running = 0;
                switch (x.ExitReason) {
                case WHvRunVpExitReasonX64IoPortAccess: {
                        static const WHV_REGISTER_NAME next[2] = {WHvX64RegisterRip, WHvX64RegisterRax};
                        WHV_REGISTER_VALUE n[2];
                        int size = x.IoPortAccess.AccessInfo.AccessSize;

                        memset(n, 0, sizeof(n));
                        n[0].Reg64 = x.VpContext.Rip + x.VpContext.InstructionLength;
                        n[1].Reg64 = x.IoPortAccess.Rax;
                        if (!x.IoPortAccess.AccessInfo.IsWrite)
                                n[1].Reg64 |= size == 4 ? 0xffffffff : size == 2 ? 0xffff : 0xff;
                        check(set_registers(partition, 0, next, 2, n), "after a port access");
                        break;
                }
                case WHvRunVpExitReasonUnrecoverableException:
                        hw_shutdown = 1;
                        ended = 1;
                        break;
                case WHvRunVpExitReasonUnsupportedFeature:
                        /* and the CPU is of no use any more */
                        check(get_registers(partition, 0, names, R_COUNT, v), "reading the registers");
                        check(delete_cpu(partition, 0), "deleting the CPU");
                        check(create_cpu(partition, 0, 0), "creating the CPU again");
                        hw_unsupported = 1;
                        ended = 1;
                        break;
                case WHvRunVpExitReasonException:
                        if (!hw_stop_at) { /* a debug exception of the program's own: it gets it */
                                static const WHV_REGISTER_NAME next[3] = {WHvRegisterPendingInterruption, WHvX64RegisterRip,
                                                                          WHvX64RegisterDr6};
                                WHV_REGISTER_VALUE n[3];

                                memset(n, 0, sizeof(n));
                                n[0].PendingInterruption.InterruptionPending = 1;
                                n[0].PendingInterruption.InterruptionType = WHvX64PendingException;
                                n[0].PendingInterruption.InterruptionVector = x.VpException.ExceptionType;
                                n[1].Reg64 = x.VpContext.Rip;
                                if (x.VpException.InstructionByteCount && x.VpException.InstructionBytes[0] == 0xf1)
                                        n[1].Reg64++; /* ICEBP: a trap */
                                n[2].Reg64 = 0xffff0ff0 | x.VpException.ExceptionParameter;
                                check(set_registers(partition, 0, next, 3, n), "raising an exception");
                                continue;
                        }
                        ended = 1;
                        break;
                case WHvRunVpExitReasonX64Halt:
                case WHvRunVpExitReasonCanceled:
                        ended = 1;
                        break;
                default:
                        fprintf(stderr, "exit %x at %llx\n", x.ExitReason, (unsigned long long)x.VpContext.Rip);
                        exit(2);
                }
                if (!hw_unsupported)
                        check(get_registers(partition, 0, names, R_COUNT, v), "reading the registers");
                if (x.ExitReason == WHvRunVpExitReasonX64Halt) {
                        uint64_t at = v[R_CS].Segment.Base + v[R_RIP].Reg64;

                        /* some versions leave RIP after the HLT */
                        if (at - 1 >= hw_halts && at - 1 < hw_halts + 0x1000 && ((at - 1 - hw_halts) & 15) == 0)
                                v[R_RIP].Reg64--;
                }
        }
        for (c = 0; c < 256 && hw_halts; c++)
                guest[hw_halts + c * 16] = ram[hw_halts + c * 16];
        memcpy(ram, guest, hw_copy);
        save_state();
}
#endif /* TEST_WITH_HARDWARE */
