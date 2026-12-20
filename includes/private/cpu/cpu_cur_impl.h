/*The definition of cpu_cur (cpu_ctx_time.h), for one file of each program (MetaPC, Copyright 2026
  Pedro A. Pelaez, GPL v2): that file defines CPU_CUR_FIRST, the CPU every thread starts on (a
  constant address), then includes this.*/

#ifndef CPU_CUR_FIRST
#error "define CPU_CUR_FIRST before including cpu_cur_impl.h"
#endif

#ifdef CPU_CUR_TLS_SLOT
/*What this needs of windows.h, which cannot be included after the CPU's macros*/
__declspec(dllimport) unsigned long __stdcall TlsAlloc(void);
__declspec(dllimport) int __stdcall TlsFree(unsigned long slot);
__declspec(dllimport) void __stdcall ExitProcess(unsigned int code);

/*A TLS callback: Windows calls it on the main thread when the process starts (reason 1), before
  any C code runs, and on every thread as it starts (reason 2). At the start it takes slot
  CPU_CUR_TLS_SLOT: TlsAlloc() hands out the lowest free slot, so it takes slots until it gets
  that one, then gives the others back.*/
static void __stdcall cpu_cur_thread_start(void *module, unsigned long reason, void *reserved) {
        (void)module;
        (void)reserved;
        if (reason == 1) {
                unsigned long taken[CPU_CUR_TLS_SLOT];
                unsigned long slot;
                int n = 0, c;

                while ((slot = TlsAlloc()) < CPU_CUR_TLS_SLOT)
                        taken[n++] = slot;
                for (c = 0; c < n; c++)
                        TlsFree(taken[c]);
                if (slot != CPU_CUR_TLS_SLOT)
                        ExitProcess(3);
        }
        if (reason == 1 || reason == 2)
                cpu_cur_set(CPU_CUR_FIRST);
}
__attribute__((section(".CRT$XLB"), used)) void(__stdcall *const cpu_cur_tls_callback)(void *, unsigned long,
                                                                                       void *) = cpu_cur_thread_start;
/*The CRT's TLS directory, which lists the callbacks: linked only when something names it*/
extern const char _tls_used[];
__attribute__((used)) static const void *const cpu_cur_tls_directory = _tls_used;
#else
__thread struct cpu_ctx_t *cpu_cur_tls = CPU_CUR_FIRST;
#endif
