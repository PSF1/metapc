#!/bin/sh
# Assemble audio-drivers.S into audio-drivers.bin (committed; loaded by
# audio_inputs.py). Needs GNU as and objcopy for x86.
#   tests/machine/make-audio-drivers.sh [AS] [OBJCOPY]
set -e
cd "$(dirname "$0")"
AS=${1:-as}
OBJCOPY=${2:-objcopy}
tmp=$(mktemp -d)
"$AS" --32 -o "$tmp/audio-drivers.o" audio-drivers.S
"$OBJCOPY" -O binary -j .text "$tmp/audio-drivers.o" audio-drivers.bin
rm -rf "$tmp"
