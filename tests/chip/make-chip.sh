#!/bin/sh
# Compile chip.S and chip.c into chip.bin (committed; chip.py puts it in the
# floppy image). Needs GCC and binutils for x86, such as MSYS2's.
#   tests/chip/make-chip.sh [GCC] [LD] [OBJCOPY]
set -e
cd "$(dirname "$0")"
GCC=${1:-gcc}
LD=${2:-ld}
OBJCOPY=${3:-objcopy}
tmp=$(mktemp -d)
# a 486SX runs it: no x87 but in the x87's tests
"$GCC" -m32 -march=i486 -O2 -ffreestanding -fno-builtin -fno-pic -fno-leading-underscore -fno-asynchronous-unwind-tables \
        -fno-stack-protector -fno-strict-aliasing -fno-tree-loop-distribute-patterns -mno-stack-arg-probe \
        --param=min-pagesize=0 -Wall -Wno-unused-function -Wno-unused-variable -c chip.c -o "$tmp/c.o"
"$GCC" -m32 -c chip.S -o "$tmp/s.o"
"$LD" -m i386pe --image-base 0 -T chip.ld -o "$tmp/chip.exe" "$tmp/s.o" "$tmp/c.o"
"$OBJCOPY" -O binary -j .text "$tmp/chip.exe" chip.bin
rm -rf "$tmp"
size=$(wc -c < chip.bin)
echo "chip.bin: $size bytes of 55296"
[ "$size" -le 55296 ]
