#!/bin/sh
# Assemble mmio32.S into mmio32.bin (committed; loaded by
# agp_machines.py). Needs GNU as and objcopy for x86.
#   tests/machine/make-mmio32.sh [AS] [OBJCOPY]
set -e
cd "$(dirname "$0")"
AS=${1:-as}
OBJCOPY=${2:-objcopy}
tmp=$(mktemp -d)
"$AS" --32 -o "$tmp/mmio32.o" mmio32.S
"$OBJCOPY" -O binary -j .text "$tmp/mmio32.o" mmio32.bin
rm -rf "$tmp"
