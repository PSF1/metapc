#!/bin/sh
# gcov for gcovr (tools/coverage.sh), in its text format. gcov's JSON
# format writes counts as 32-bit numbers: the CPU tests run some lines more
# than 2^31 times (6.6 thousand million calls of prefetch_flush in
# 386_dynarec.c) and gcovr refuses the negative counts it reads then. gcovr
# takes the JSON format when gcov's --version names its version: this hides
# that line, so gcovr reads the text format, whose counts are right.
#
# Copyright (C) 2026 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).
for a in "$@"; do
        if [ "$a" = "--version" ]; then
                "${GCOV:-gcov}" "$@" | grep -v "JSON format version"
                exit 0
        fi
done
exec "${GCOV:-gcov}" "$@"
