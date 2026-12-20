/*
  A CPU core of a C plugin (src/cplugin) against the C dynarec, on random
  programs (test_gen.c).

  The K6-2 C plugin (plugins/cpu/k6) is a copy of the C dynarec, compiled by
  TinyCC when it loads. So it must do exactly what the C dynarec does, down to
  the cycle: what this test checks is that the copy, the way MetaPC links it
  (its variables, functions and opcode tables) and TinyCC's code behave as
  the C dynarec built by gcc.

  "cdiff-run SEED FILE" runs one program on one core (--core dynarec, or
  --core c with --cplugin DIR) in slices of emulated time of random lengths
  (from 2000 cycles, which runs a single block, to 2 million) and writes to
  FILE the state after each slice: the whole cpu_state (registers, flags,
  segments, FPU and MMX state, the cycle count), the control and debug
  registers, the time stamp counter, the descriptor tables, a hash of the
  port accesses so far and the 4 KB under the stack top; then the whole RAM.
  After some slices it raises an interrupt request or writes a random byte
  near EIP as DMA would (mem_writeb_phys()), chosen from the seed, so both
  cores get the same ones as long as they behave the same.
  "cdiff-compare FILE1 FILE2" compares two such runs, FILE1 the reference
  (the C dynarec): 0 if they match, 1 if they differ, 3 if the reference
  crashed where the other run went on (see below).

  Each run is a process of its own: the C cores keep state between runs in
  static variables (the K6 timing model's pipeline timestamps, the
  interpreter's prefetch state), which changes the cycle counts of the next
  run, so two runs in one process do not start alike.

  Crashes: random code can crash the C core itself (a NULL opcode slot, a
  division the host traps on), with a signal or in fatal(). A run that crashes writes what it has, with the
  slice it crashed in; two runs that crash in the same slice after matching
  up to there are a match. Whether a C core crashes on such a program can
  depend on the host's addresses (a broken block pointer the C dynarec
  writes through, in exec_recompiler(), faults or not): when the
  reference crashes, after matching up to there, and the other run goes
  on (to crash later or not at all), the reference has no result for the
  rest to be compared with, so that is "undefined" (3), not a difference.
  When the second run crashes first, that is a difference.
  A run that spends TEST_CDIFF_HANG seconds (default 10; a whole run takes
  about a second) in one slice hangs, and counts as a crash in that slice
  ("hang" in place of the signal). On ARM a division by zero in the C core
  does not trap (x86 raises SIGFPE), so random code that crashes the C core
  on x86 can loop for ever there.

  Left out, as the C dynarec's result is not defined there:
  - 16-bit SHLD/SHRD m16,imm8 (the generator makes them the CL form, see
    test_gen.c): the C dynarec stores what a host register held.
  - NaNs: when the first difference is an x87 or MMX register holding a NaN
    in both runs, the comparison stops there. 3DNow! with NaN operands is
    undefined on the K6-2, and in C which NaN an operation on two gives can
    depend on the compiler. FADD, FMUL, PFADD, PFMUL and PFACC, whose
    operands gcc and TinyCC put in different orders, choose theirs
    explicitly (issue #5): there the compiler's choice had made other,
    non-NaN results differ in the same slice, which this rule cannot catch.

  For finding where two runs part: TEST_CDIFF_FINE=N runs single blocks
  from slice N on; TEST_CDIFF_WATCH=ADDR snapshots the RAM page at ADDR in
  place of the stack.
*/
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#ifndef _WIN32
#include <fcntl.h>
#endif
#ifdef _WIN32
#include <windows.h>
#endif

#include "ibm.h"
#include "cpu.h"
#include "x86.h"
#include "mem.h"
#include "codegen.h"

#include "test_386.h"
#include "c-plugins.h"

void exec386(int cycs);
extern uint32_t timer_target;
void exec386_dynarec(int cycs);
extern int cpu_use_dynarec;

#define MAX_SLICES 4000
/* the "signal" of a run that hung */
#define HANG_SIGNAL 1000
#define NO_DMA 0xffffffffu

/* What is compared after each slice. */
typedef struct snap_t {
        cpu_state_t cpu;
        /*named apart from the CPU's variables, which are macros (cpu_ctx.h)*/
        uint32_t s_cr2, s_cr3, s_cr4, s_dr[8];
        uint64_t s_tsc;
        x86seg s_gdt, s_ldt, s_idt, s_tr;
        uint32_t cur_status;
        uint64_t io;
        uint8_t stack[0x1000];
        uint8_t code[16]; /* at CS:EIP, the linear address taken as physical */
        /* Not compared, only shown when two runs differ: the core's block
           counts so far (new, run recompiled, flushes, evicted), to see
           whether the two cores took the same paths (on x86 the C ops and
           the recompiled code agree even where they do not on ARM, as the
           generic C x87 compare, which does not see unordered). */
        int blocks[4];
} snap_t;

#define SNAP_COMPARED offsetof(snap_t, blocks)

static const struct {
        const char *name;
        size_t off, size;
} snap_parts[] = {
        {"cpu_state", offsetof(snap_t, cpu), sizeof(cpu_state_t)},
        {"cr2", offsetof(snap_t, s_cr2), 4},
        {"cr3", offsetof(snap_t, s_cr3), 4},
        {"cr4", offsetof(snap_t, s_cr4), 4},
        {"dr", offsetof(snap_t, s_dr), 32},
        {"tsc", offsetof(snap_t, s_tsc), 8},
        {"gdt", offsetof(snap_t, s_gdt), sizeof(x86seg)},
        {"ldt", offsetof(snap_t, s_ldt), sizeof(x86seg)},
        {"idt", offsetof(snap_t, s_idt), sizeof(x86seg)},
        {"tr", offsetof(snap_t, s_tr), sizeof(x86seg)},
        {"cpu_cur_status", offsetof(snap_t, cur_status), 4},
        {"port accesses", offsetof(snap_t, io), 8},
        {"stack", offsetof(snap_t, stack), 0x1000},
        {"code at CS:EIP", offsetof(snap_t, code), 16},
};

/* The file: this header, the slices' snapshots, then the RAM (if the run
   finished). */
typedef struct run_header_t {
        uint32_t magic;
        uint32_t seed;
        int32_t slices;  /* snapshots in the file */
        int32_t crashed; /* the slice the run crashed in, or -1 */
        int32_t signal;
        uint32_t ram_size;
} run_header_t;

#define RUN_MAGIC 0x43444946

static snap_t *snaps;
static run_header_t header;
static const char *out_name;
static volatile int current_slice;
static uint32_t rng;

static uint32_t rng_next(void) {
        rng ^= rng << 13;
        rng ^= rng >> 17;
        rng ^= rng << 5;
        return rng;
}

static void take(snap_t *s) {
        int i;

        memset(s, 0, sizeof(*s));
        s->cpu = cpu_state;
        /* The host's MXCSR as the dynarec saved it: its exception flags (bits
           0-5) are sticky and say what the host's own code did (TinyCC's code
           is not gcc's), not what the emulated CPU did. */
        s->cpu.old_fp_control &= ~0x3f;
        s->cpu.new_fp_control &= ~0x3f;
#if defined i386 || defined __i386 || defined __i386__ || defined _X86_ || defined __amd64__
        s->cpu.trunc_fp_control &= ~0x3f;
#endif
        /* ea_seg is a host pointer, mostly to one of cpu_state's segments.
           Each run is a process of its own, and with ASLR cpu_state is at
           another address in each one (on Linux, not on Windows, where
           the executable loads at the same address until a reboot): keep
           its offset into cpu_state, or 1 for anywhere else. */
        if (cpu_state.ea_seg) {
                uintptr_t at = (uintptr_t)cpu_state.ea_seg - (uintptr_t)&cpu_state;

                s->cpu.ea_seg = (x86seg *)(at < sizeof(cpu_state) ? at : 1);
        }
        s->s_cr2 = cr2;
        s->s_cr3 = cr3;
        s->s_cr4 = cr4;
        memcpy(s->s_dr, dr, sizeof(s->s_dr));
        s->s_tsc = tsc;
        s->s_gdt = gdt;
        s->s_ldt = ldt;
        s->s_idt = idt;
        s->s_tr = tr;
        s->cur_status = cpu_cur_status;
        s->io = test_io_hash();
        memcpy(s->stack, &ram[0x9e000 - 0x1000], 0x1000);
        for (i = 0; i < 16; i++)
                s->code[i] = ram[(cpu_state.seg_cs.base + cpu_state.pc + i) % (mem_size * 1024)];
        s->blocks[0] = cpu_new_blocks;
        s->blocks[1] = cpu_recomp_blocks;
        s->blocks[2] = cpu_recomp_flushes;
        s->blocks[3] = cpu_recomp_evicted;
        /* TEST_CDIFF_WATCH=ADDR (hex): the 4 KB page at ADDR instead of the
           stack, to find the slice that writes what differs in RAM */
        if (getenv("TEST_CDIFF_WATCH"))
                memcpy(s->stack, &ram[strtoul(getenv("TEST_CDIFF_WATCH"), NULL, 16) & ~0xfff], 0x1000);
}

/* exec386_dynarec() runs a slice in periods of cycs / 2000 cycles, each
   period at least one block: 2000 cycles is a single block, as short as a
   slice can be (under 2000 the period would be 0, and it would never end). */
static int slice_length(void) {
        switch (rng_next() % 4) {
        case 0:
                return 2000;
        case 1:
                return 2000 * (1 + rng_next() % 8);
        case 2:
                return 2000 * (1 + rng_next() % 100);
        default:
                return 2000 * (1 + rng_next() % 1000);
        }
}

/* The system's own calls, no stdio: this runs in the crash handler too,
   where the C core may have broken the heap. */
#ifdef _WIN32
typedef HANDLE out_file_t;

static out_file_t out_open(void) {
        HANDLE h = CreateFileA(out_name, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);

        if (h == INVALID_HANDLE_VALUE)
                _exit(2);
        return h;
}

static int out_write(out_file_t f, const void *p, unsigned n) {
        DWORD w;

        return WriteFile(f, p, n, &w, NULL) ? (int)w : -1;
}

static void out_close(out_file_t f) { CloseHandle(f); }
#else
typedef int out_file_t;

static out_file_t out_open(void) {
        int fd = open(out_name, O_WRONLY | O_CREAT | O_TRUNC, 0644);

        if (fd < 0)
                _exit(2);
        return fd;
}

static int out_write(out_file_t f, const void *p, unsigned n) { return write(f, p, n); }
static void out_close(out_file_t f) { close(f); }
#endif

static void write_all(out_file_t f, const void *p, size_t n) {
        const char *b = p;

        while (n) {
                int w = out_write(f, b, n > 0x40000000 ? 0x40000000 : (unsigned)n);

                if (w <= 0)
                        _exit(2);
                b += w;
                n -= w;
        }
}

static void write_run(int with_ram) {
        out_file_t f = out_open();

        header.ram_size = with_ram ? mem_size * 1024 : 0;
        write_all(f, &header, sizeof(header));
        write_all(f, snaps, sizeof(snap_t) * header.slices);
        if (with_ram)
                write_all(f, ram, header.ram_size);
        out_close(f);
}

static void crash_handler(int sig) {
        header.slices = current_slice;
        header.crashed = current_slice;
        header.signal = sig;
        write_run(0);
        _exit(3);
}

/* fatal() in the core (a block list it finds broken, ...): random code that
   crashes the C dynarec can end in fatal() or in a signal, depending on the
   host's addresses, so it counts as a crash too (signal 0). */
static void fatal_crash(void) { crash_handler(0); }

/* The hang watchdog: once a second, whether the run is still in the same
   slice; after hang_limit seconds in one, the run hung. */
static int hang_limit;
static int watched_slice = -1;
static int watched_seconds;

static void watch_tick(void) {
        if (current_slice != watched_slice) {
                watched_slice = current_slice;
                watched_seconds = 0;
        } else if (++watched_seconds >= hang_limit)
                crash_handler(HANG_SIGNAL);
}

#ifdef _WIN32
static DWORD WINAPI watchdog(LPVOID unused) {
        (void)unused;
        for (;;) {
                Sleep(1000);
                watch_tick();
        }
        return 0;
}

static void start_watchdog(void) { CreateThread(NULL, 0, watchdog, NULL, 0, NULL); }
static void stop_watchdog(void) { hang_limit = 1 << 30; }
#else
static void watchdog(int sig) {
        (void)sig;
        watch_tick();
        alarm(1);
}

static void start_watchdog(void) {
        struct sigaction sa;

        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = watchdog;
        sa.sa_flags = SA_ONSTACK | SA_RESTART;
        sigemptyset(&sa.sa_mask);
        sigaction(SIGALRM, &sa, NULL);
        alarm(1);
}
static void stop_watchdog(void) { alarm(0); }
#endif

#ifdef _WIN32
static LONG WINAPI crash_veh(EXCEPTION_POINTERS *e) {
        switch (e->ExceptionRecord->ExceptionCode) {
        case EXCEPTION_ACCESS_VIOLATION:
        case EXCEPTION_STACK_OVERFLOW:
        /* on arm64 a jump to an address that is not a multiple of 4 */
        case EXCEPTION_DATATYPE_MISALIGNMENT:
        case EXCEPTION_IN_PAGE_ERROR:
        case EXCEPTION_ARRAY_BOUNDS_EXCEEDED:
        case EXCEPTION_NONCONTINUABLE_EXCEPTION:
        case EXCEPTION_INVALID_DISPOSITION:
                crash_handler(SIGSEGV);
                break;
        case EXCEPTION_INT_DIVIDE_BY_ZERO:
        case EXCEPTION_INT_OVERFLOW:
        case EXCEPTION_FLT_INVALID_OPERATION:
        case EXCEPTION_FLT_DIVIDE_BY_ZERO:
        case EXCEPTION_FLT_OVERFLOW:
        case EXCEPTION_FLT_UNDERFLOW:
        case EXCEPTION_FLT_INEXACT_RESULT:
        case EXCEPTION_FLT_DENORMAL_OPERAND:
        case EXCEPTION_FLT_STACK_CHECK:
                crash_handler(SIGFPE);
                break;
        case EXCEPTION_ILLEGAL_INSTRUCTION:
        case EXCEPTION_PRIV_INSTRUCTION:
                crash_handler(SIGILL);
                break;
        default:
                /* any other error, with its code in place of the signal */
                if ((e->ExceptionRecord->ExceptionCode & 0xf0000000) == 0xc0000000)
                        crash_handler((int)e->ExceptionRecord->ExceptionCode);
        }
        return EXCEPTION_CONTINUE_SEARCH;
}
#endif

/* A crash can be a stack overflow: the handler then needs a stack of its
   own, or the run dies before it writes anything (exit code 139 on Linux
   and macOS, 127 from the MSYS2 shell on Windows). */
static void catch_crashes(void) {
#ifdef _WIN32
        ULONG guarantee = 1 << 16;

        SetThreadStackGuarantee(&guarantee);
        signal(SIGSEGV, crash_handler);
        signal(SIGFPE, crash_handler);
        signal(SIGILL, crash_handler);
        AddVectoredExceptionHandler(1, crash_veh);
#else
        /* SIGBUS: macOS reports some bad accesses with it; SIGABRT: abort() */
        static const int sigs[] = {SIGSEGV, SIGFPE, SIGILL, SIGBUS, SIGABRT};
        static char alt[1 << 16];
        stack_t alt_stack;
        struct sigaction sa;
        size_t i;

        alt_stack.ss_sp = alt;
        alt_stack.ss_size = sizeof(alt);
        alt_stack.ss_flags = 0;
        sigaltstack(&alt_stack, NULL);
        memset(&sa, 0, sizeof(sa));
        sa.sa_handler = crash_handler;
        sa.sa_flags = SA_ONSTACK;
        sigemptyset(&sa.sa_mask);
        for (i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
                sigaction(sigs[i], &sa, NULL);
#endif
}

int test_cdiff_run(uint32_t seed, int slices, int on_plugin, int interp, const char *out) {
        int c;

        /* as in the emulator for a CPU with a dynarec: REP instructions then run
           in passes of the dynarec's length; interp: the "Dynamic recompiler"
           box off, the plugin then interprets too */
        cpu_use_dynarec = !interp;
        if (slices > MAX_SLICES)
                slices = MAX_SLICES;
        out_name = out;
        snaps = malloc(slices * sizeof(snap_t));
        header.magic = RUN_MAGIC;
        header.seed = seed;
        header.crashed = -1;

        cpu_end_block_after_ins = 0;
        test_irq_vector = test_irq_taken = -1;
        test_irq_refuse = NULL;
        pic_intpending = 0;
        if (test_gen_real_mode(seed))
                test_boot_real();
        else if (test_gen_v86(seed) || test_gen_pm16(seed))
                test_boot_v86();
        else
                test_boot(TEST_PROGRAM_ENTRY);
        test_gen_program(ram, seed, 200);
        if (on_plugin && !c_cpu_ready()) {
                printf("no C plugin core runs this CPU\n");
                return 2;
        }
        rng = seed * 2654435761u + 12345;
        if (!rng)
                rng = 1;

        catch_crashes();
        test_fatal_hook = fatal_crash;
        hang_limit = getenv("TEST_CDIFF_HANG") ? atoi(getenv("TEST_CDIFF_HANG")) : 10;
        if (hang_limit < 1)
                hang_limit = 1;
        start_watchdog();
        for (c = 0; c < slices; c++) {
                /* TEST_CDIFF_FINE=N: from slice N on, single blocks and no
                   interrupts or DMA, to find the block where two runs part */
                const char *fine = getenv("TEST_CDIFF_FINE");
                int len = slice_length();

                if (fine && c >= atoi(fine)) {
                        /* one period of one cycle: a single block */
                        len = 2000;
                        cycles_main = 1 - len;
                }
                current_slice = c;
                /* the interpreter runs until a timer is due (the tests have
                   none, timer_process() puts the next one far away): one at
                   the end of the slice, as the PIT gives in MetaPC */
                if (interp)
                        timer_target = (uint32_t)tsc + len;
                if (on_plugin)
                        c_cpu_exec(len);
                else if (interp)
                        exec386(len);
                else
                        exec386_dynarec(len);
                take(&snaps[c]);
                header.slices = c + 1;
                if (fine && c >= atoi(fine))
                        continue;
                if (test_irq_vector < 0 && rng_next() % 8 == 0) {
                        test_irq_vector = rng_next() % 0xff; /* 0xff from picinterrupt() means none */
                        pic_intpending = 1;
                }
                if (rng_next() % 30 == 0) {
                        uint32_t addr = (cs + cpu_state.pc + rng_next() % 256) & 0xffffff;
                        mem_writeb_phys(addr, rng_next() & 0xff);
                }
        }
        stop_watchdog();
        write_run(1);
        return 0;
}

static void *read_run(const char *name, run_header_t *h, snap_t **s, uint8_t **r) {
        FILE *f = fopen(name, "rb");

        if (!f || fread(h, sizeof(*h), 1, f) != 1 || h->magic != RUN_MAGIC) {
                printf("cannot read %s\n", name);
                exit(2);
        }
        *s = malloc((h->slices + 1) * sizeof(snap_t));
        *r = h->ram_size ? malloc(h->ram_size) : NULL;
        if (fread(*s, sizeof(snap_t), h->slices, f) != (size_t)h->slices ||
            (h->ram_size && fread(*r, 1, h->ram_size, f) != h->ram_size)) {
                printf("%s is cut short\n", name);
                exit(2);
        }
        fclose(f);
        return *s;
}

static int is_nan32(uint32_t v) { return (v & 0x7f800000) == 0x7f800000 && (v & 0x007fffff); }
static int is_nan64(uint64_t v) {
        return (v & 0x7ff0000000000000ull) == 0x7ff0000000000000ull && (v & 0x000fffffffffffffull);
}

/* Whether two snapshots differ only in NaNs: an x87 or MMX register that
   holds a NaN in both. Which NaN an operation on two NaNs gives is the
   host's choice: SSE gives the first operand's, and gcc and TinyCC put the
   operands of a commutative operation (a *= b, ...) in different orders.
   On the K6-2 itself, 3DNow! results with NaN operands are undefined. */
static int differ_in_nans_only(const snap_t *a, const snap_t *b) {
        snap_t t = *b;
        int c, l;

        for (c = 0; c < 8; c++) {
                uint64_t sa, sb;

                memcpy(&sa, &a->cpu.ST[c], 8);
                memcpy(&sb, &t.cpu.ST[c], 8);
                if (sa != sb && is_nan64(sa) && is_nan64(sb))
                        t.cpu.ST[c] = a->cpu.ST[c];
                for (l = 0; l < 2; l++)
                        if (a->cpu.MM[c].l[l] != t.cpu.MM[c].l[l] && is_nan32(a->cpu.MM[c].l[l]) &&
                            is_nan32(t.cpu.MM[c].l[l]))
                                t.cpu.MM[c].l[l] = a->cpu.MM[c].l[l];
        }
        return !memcmp(a, &t, SNAP_COMPARED);
}

/* How a run crashed, for the messages: its signal, or "hang". */
static const char *how(int sig, char *buf) {
        if (sig == HANG_SIGNAL)
                return "hang";
        if ((unsigned)sig >= 0xc0000000u)
                sprintf(buf, "exception %08x", (unsigned)sig);
        else
                sprintf(buf, "signal %d", sig);
        return buf;
}

/* Returns 0 if the runs match, 1 if not. */
int test_cdiff_compare(const char *name_a, const char *name_b) {
        run_header_t ha, hb;
        snap_t *sa, *sb;
        uint8_t *ra, *rb;
        int c, n;
        size_t p, o;
        char buf_a[24], buf_b[24];

        read_run(name_a, &ha, &sa, &ra);
        read_run(name_b, &hb, &sb, &rb);
        n = ha.slices < hb.slices ? ha.slices : hb.slices;
        for (c = 0; c < n; c++) {
                if (!memcmp(&sa[c], &sb[c], SNAP_COMPARED))
                        continue;
                if (differ_in_nans_only(&sa[c], &sb[c])) {
                        /* what follows may depend on the NaN's bits */
                        printf("seed %u: %d slices match, then a NaN differs (undefined): not compared further\n", ha.seed, c);
                        return 0;
                }
                printf("seed %u: differs after slice %d\n", ha.seed, c);
                if (c > 0)
                        printf("  before it: CS base %08x EIP %08x, %d-bit\n", sa[c - 1].cpu.seg_cs.base, sa[c - 1].cpu.pc,
                               (sa[c - 1].cur_status & CPU_STATUS_USE32) ? 32 : 16);
                if (c > 0) {
                        printf("  code there:");
                        for (o = 0; o < 16; o++)
                                printf(" %02x", sa[c - 1].code[o]);
                        printf("\n");
                }
                printf("  first: CS:EIP=%04x:%08x EAX=%08x ESP=%08x FLAGS=%04x tsc=%llu\n", sa[c].cpu.seg_cs.seg,
                       sa[c].cpu.pc, sa[c].cpu.regs[0].l, sa[c].cpu.regs[4].l, sa[c].cpu.flags,
                       (unsigned long long)sa[c].s_tsc);
                printf("  second: CS:EIP=%04x:%08x EAX=%08x ESP=%08x FLAGS=%04x tsc=%llu\n", sb[c].cpu.seg_cs.seg,
                       sb[c].cpu.pc, sb[c].cpu.regs[0].l, sb[c].cpu.regs[4].l, sb[c].cpu.flags,
                       (unsigned long long)sb[c].s_tsc);
                printf("  blocks so far (new, run recompiled, flushes, evicted): first %d %d %d %d, second %d %d %d %d\n",
                       sa[c].blocks[0], sa[c].blocks[1], sa[c].blocks[2], sa[c].blocks[3], sb[c].blocks[0],
                       sb[c].blocks[1], sb[c].blocks[2], sb[c].blocks[3]);
                {
                        const uint8_t *a = (const uint8_t *)&sa[c], *b = (const uint8_t *)&sb[c];
                        int shown = 0;

                        for (p = 0; p < sizeof(snap_parts) / sizeof(snap_parts[0]); p++)
                                for (o = 0; o < snap_parts[p].size && shown < 12; o++)
                                        if (a[snap_parts[p].off + o] != b[snap_parts[p].off + o]) {
                                                printf("  %s + 0x%x: %02x, %02x\n", snap_parts[p].name, (unsigned)o,
                                                       a[snap_parts[p].off + o], b[snap_parts[p].off + o]);
                                                shown++;
                                        }
                }
                return 1;
        }
        if (ha.crashed >= 0 && (hb.crashed < 0 || hb.crashed > ha.crashed)) {
                printf("seed %u: %d slices match, then the reference crashes (%s) and the other run goes on: "
                       "the reference has no result there, not compared further\n",
                       ha.seed, n, how(ha.signal, buf_a));
                return 3;
        }
        if (ha.crashed != hb.crashed) {
                printf("seed %u: the first run %s, the second %s\n", ha.seed, ha.crashed >= 0 ? "crashed" : "did not crash",
                       hb.crashed >= 0 ? "crashed" : "did not crash");
                if (ha.crashed >= 0)
                        printf("  first: in slice %d (%s)\n", ha.crashed, how(ha.signal, buf_a));
                if (hb.crashed >= 0)
                        printf("  second: in slice %d (%s)\n", hb.crashed, how(hb.signal, buf_b));
                return 1;
        }
        if (ha.crashed >= 0) {
                /* Not the signal: when random code crashes the C dynarec, how
                   it crashes can change from run to run of the C dynarec
                   itself (SIGFPE in one, SIGSEGV in the next), or one hangs
                   where the other crashes. */
                printf("seed %u: %d slices match, then both crash in the same slice (%s, %s)\n", ha.seed, n,
                       how(ha.signal, buf_a), how(hb.signal, buf_b));
                return 0;
        }
        if (ha.ram_size != hb.ram_size) {
                printf("seed %u: the runs had different RAM sizes\n", ha.seed);
                return 1;
        }
        for (o = 0; o < ha.ram_size; o++) {
                if (ra[o] != rb[o]) {
                        printf("seed %u: RAM differs at %06x (%02x, %02x)\n", ha.seed, (unsigned)o, ra[o], rb[o]);
                        return 1;
                }
        }
        printf("seed %u: %d slices match\n", ha.seed, n);
        return 0;
}
