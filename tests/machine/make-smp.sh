#!/bin/sh
# Assemble smp.S into smp.bin (committed; loaded by
# smp_machines.py). Needs GNU as and objcopy for x86.
#   tests/machine/make-smp.sh [AS] [OBJCOPY]
set -e
cd "$(dirname "$0")"
AS=${1:-as}
OBJCOPY=${2:-objcopy}
tmp=$(mktemp -d)
"$AS" --32 -o "$tmp/smp.o" smp.S
"$OBJCOPY" -O binary -j .text "$tmp/smp.o" smp.bin
rm -rf "$tmp"
