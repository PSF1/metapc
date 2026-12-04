/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_UNISTD_H
#define METAPC_LIBC_UNISTD_H

#include <stddef.h>

#if defined(__APPLE__)
#define _SC_PAGESIZE 29
#else
#define _SC_PAGESIZE 30
#endif
#define _SC_PAGE_SIZE _SC_PAGESIZE
long sysconf(int name);

#endif
