/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_STDLIB_H
#define METAPC_LIBC_STDLIB_H

#include <stddef.h>

#define RAND_MAX 2147483647

void *malloc(size_t size);
void *calloc(size_t nmemb, size_t size);
void *realloc(void *ptr, size_t size);
void free(void *ptr);
int rand(void);
void srand(unsigned int seed);
char *getenv(const char *name);
int atoi(const char *s);
void qsort(void *base, size_t nmemb, size_t size, int (*compar)(const void *, const void *));

#endif
