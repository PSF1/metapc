#!/bin/sh
# Builds TinyCC (libtcc) for MetaPC's C plugins and installs it in a prefix,
# to pass to CMake as -DTINYCC_ROOT=<prefix> with -DPCEM_TINYCC=ON.
# TinyCC is not packaged in MSYS2, so it is built from source, at a fixed
# commit of its mob branch (the one the C plugins were tested with).
#
#   tools/build-tinycc.sh <prefix> [work dir]
#
# On Windows (MSYS2) the prefix holds libtcc.dll, libtcc/libtcc.h, include/
# and lib/; elsewhere the usual layout (include/libtcc.h, lib/libtcc.a,
# lib/tcc/).
set -e

TINYCC_URL=https://repo.or.cz/tinycc.git
TINYCC_COMMIT=79ba990

PREFIX=$1
WORK=${2:-${TMPDIR:-/tmp}/tinycc-src}
if [ -z "$PREFIX" ]; then
        echo "usage: $0 <prefix> [work dir]" >&2
        exit 1
fi

rm -rf "$WORK"
git clone "$TINYCC_URL" "$WORK"
cd "$WORK"
git checkout "$TINYCC_COMMIT"
# -fPIC: MetaPC links libtcc.a into a position-independent executable.
# MSYS2 CLANGARM64 has clang and no gcc.
CC_ARG=
command -v gcc > /dev/null 2>&1 || CC_ARG=--cc=clang
case "$(uname -s)" in
MINGW* | MSYS* | CYGWIN*) ./configure --prefix="$PREFIX" $CC_ARG ;;
*) ./configure --prefix="$PREFIX" $CC_ARG --extra-cflags="-O2 -fPIC" ;;
esac
make -j"$(nproc 2>/dev/null || echo 2)"
make install
