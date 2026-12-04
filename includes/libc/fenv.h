/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_FENV_H
#define METAPC_LIBC_FENV_H

/*The rounding mode bits of the host's FPU control register (x87 control word
  and MXCSR on x86, FPCR on ARM64), as glibc and macOS define them.*/
#if defined(__x86_64__) || defined(__i386__)
#define FE_TONEAREST 0x000
#define FE_DOWNWARD 0x400
#define FE_UPWARD 0x800
#define FE_TOWARDZERO 0xc00
#elif defined(__aarch64__)
#define FE_TONEAREST 0x000000
#define FE_UPWARD 0x400000
#define FE_DOWNWARD 0x800000
#define FE_TOWARDZERO 0xc00000
#else
#error "fenv.h: unknown host"
#endif

int fesetround(int round);

#endif
