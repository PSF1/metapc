#!/bin/sh
# Builds vgabios-metapc.bin from the sources here (LGPL VGABios 0.9a with vgabios-metapc.patch
# applied): the plain VGA build, without the VBE extension (-DVBE) and the PCI header
# (-DPCIBIOS) of VGABIOS-lgpl-latest.bin, so it fits the 32 KB a VGA card maps.
#
# Needs gcc (the C preprocessor) and dev86's bcc-cc1 and as86. Set BCC_CC1 and AS86 if they
# are not on the PATH (Linux distributions put bcc-cc1 in /usr/lib/bcc).
set -e
BCC_CC1=${BCC_CC1:-bcc-cc1}
AS86=${AS86:-as86}
HERE=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

cp "$HERE"/vgabios.c "$HERE"/vgabios.h "$HERE"/vgafonts.h "$HERE"/vgatables.h "$HERE"/vbe.h "$HERE"/biossums.c "$W/"
cd "$W"
gcc -O2 -o biossums biossums.c
# LF only: bcc-cc1 built for Windows reads its input in text mode
gcc -E -P -x c vgabios.c '-DVGABIOS_VERS="0.9a-metapc"' '-DVGABIOS_DATE="06 Dec 2026"' | tr -d '\r' > _vga_.c
"$BCC_CC1" -0 -c -D__i86__ < _vga_.c > vga.s
if grep -q '^fail' vga.s; then grep '^fail' vga.s; exit 1; fi
sed -e 's/^\.text//' -e 's/^\.data//' vga.s > _vga_.s
"$AS86" _vga_.s -b vga.bin -u -w- -g -0 -j -O -l vga.txt
./biossums vga.bin > /dev/null
cp vga.bin "$HERE/vgabios-metapc.bin"
echo "built $HERE/vgabios-metapc.bin"
