/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_INTTYPES_H
#define METAPC_LIBC_INTTYPES_H

#include <stdint.h>

#if __SIZEOF_LONG__ == 8
#define __METAPC_PRI64 "l"
#else
#define __METAPC_PRI64 "ll"
#endif
#define PRId64 __METAPC_PRI64 "d"
#define PRIi64 __METAPC_PRI64 "i"
#define PRIu64 __METAPC_PRI64 "u"
#define PRIx64 __METAPC_PRI64 "x"
#define PRIX64 __METAPC_PRI64 "X"
#define PRId32 "d"
#define PRIi32 "i"
#define PRIu32 "u"
#define PRIx32 "x"
#define PRIX32 "X"

#endif
