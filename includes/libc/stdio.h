/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_STDIO_H
#define METAPC_LIBC_STDIO_H

#include <stddef.h>
#include <stdarg.h>

/*Only as a pointer: plugins do no file I/O of their own.*/
typedef struct __metapc_FILE FILE;

int snprintf(char *s, size_t n, const char *format, ...);
int vsnprintf(char *s, size_t n, const char *format, va_list ap);

#endif
