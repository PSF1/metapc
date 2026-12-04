/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_PTHREAD_H
#define METAPC_LIBC_PTHREAD_H

#if defined(__APPLE__) && defined(__aarch64__)
/*Switches this thread's view of MAP_JIT memory between writable and
  executable.*/
void pthread_jit_write_protect_np(int enabled);
#endif

#endif
