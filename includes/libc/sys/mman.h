/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_SYS_MMAN_H
#define METAPC_LIBC_SYS_MMAN_H

#include <stddef.h>

#define PROT_NONE 0
#define PROT_READ 1
#define PROT_WRITE 2
#define PROT_EXEC 4

#define MAP_SHARED 1
#define MAP_PRIVATE 2
#if defined(__APPLE__)
#define MAP_ANON 0x1000
#define MAP_JIT 0x800
#else
#define MAP_ANON 0x20
#endif
#define MAP_ANONYMOUS MAP_ANON
#define MAP_FAILED ((void *)-1)

void *mmap(void *addr, size_t length, int prot, int flags, int fd, __INT64_TYPE__ offset);
int munmap(void *addr, size_t length);
int mprotect(void *addr, size_t len, int prot);

#endif
