/*
  Part of the C library headers of the C plugin SDK (MetaPC). On Linux and
  macOS, C plugins are compiled against these instead of the system's, which
  a machine without development tools lacks. They declare only what MetaPC
  gives plugins (src/cplugin, includes/private/cplugin/c-exports.h), so
  anything else a plugin calls fails to compile rather than to link.

  Copyright (C) 2026 Pedro A. Pelaez
  Licensed under the GNU General Public License, version 2 (see COPYING).
*/
#ifndef METAPC_LIBC_MATH_H
#define METAPC_LIBC_MATH_H

double atan2(double y, double x);
double ceil(double x);
double cos(double x);
double floor(double x);
double fmod(double x, double y);
double log(double x);
double pow(double x, double y);
double sin(double x);
double sqrt(double x);
double tan(double x);
double fabs(double x);

#endif
