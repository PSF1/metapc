#!/bin/sh
# Assemble boot-disks.S into boot-disks.bin (committed; written to the disks
# of boot_disks.py). Needs GNU as and objcopy for x86.
#   tests/machine/make-boot-disks.sh [AS] [OBJCOPY]
set -e
cd "$(dirname "$0")"
AS=${1:-as}
OBJCOPY=${2:-objcopy}
tmp=$(mktemp -d)
"$AS" --32 -o "$tmp/boot-disks.o" boot-disks.S
"$OBJCOPY" -O binary -j .text "$tmp/boot-disks.o" boot-disks.bin
rm -rf "$tmp"
