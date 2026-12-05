#!/bin/sh
# Assemble testbios.S into metapc-test-bios.bin (the 64 KB image that is
# committed and installed with MetaPC). Needs GNU as and objcopy for x86.
#   src/testbios/make-testbios.sh [AS] [OBJCOPY]
set -e
cd "$(dirname "$0")"
AS=${1:-as}
OBJCOPY=${2:-objcopy}
tmp=$(mktemp -d)
"$AS" --32 -o "$tmp/testbios.o" testbios.S
"$OBJCOPY" -O binary -j .text "$tmp/testbios.o" "$tmp/testbios.bin"
size=$(wc -c < "$tmp/testbios.bin")
if [ "$size" -ne 65536 ]; then
        echo "testbios.bin is $size bytes, not 65536" >&2
        exit 1
fi
mv "$tmp/testbios.bin" metapc-test-bios.bin
rm -rf "$tmp"
