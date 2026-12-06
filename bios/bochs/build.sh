#!/bin/sh
# Builds bochs-legacy-2.8-metapc.bin from the sources here (Bochs 2.8 rombios.c with
# rombios-metapc.patch applied), the way Bochs's bios/Makefile builds BIOS-bochs-legacy.
#
# Needs gcc (only as the C preprocessor) and dev86's bcc-cc1 and as86. Set BCC_CC1 and AS86
# if they are not on the PATH (Linux distributions put bcc-cc1 in /usr/lib/bcc).
set -e
BCC_CC1=${BCC_CC1:-bcc-cc1}
AS86=${AS86:-as86}
HERE=$(cd "$(dirname "$0")" && pwd)
W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT

mkdir "$W/bios"
cp "$HERE"/rombios.c "$HERE"/rombios.h "$HERE"/apmbios.S "$HERE"/biossums.c "$W/bios/"
# rombios.h includes ../bxversion.h, which Bochs's configure writes
printf '#define VERSION       "2.8"\n#define VER_DEVFLAG   0\n#define REL_STRING    ""\n#define REL_TIMESTAMP ""\n' \
        > "$W/bxversion.h"
cd "$W/bios"
gcc -O2 -o biossums biossums.c
# LF only: bcc-cc1 built for Windows reads its input in text mode
gcc -m32 -march=i386 -fno-stack-protector '-DBIOS_BUILD_DATE="12/06/26"' -DLEGACY -E -P -x c rombios.c \
        | tr -d '\r' > _rombiosl_.c
"$BCC_CC1" -0 -c -D__i86__ < _rombiosl_.c > rombiosl.s
if grep -q '^fail' rombiosl.s; then grep '^fail' rombiosl.s; exit 1; fi
sed -e 's/^\.text//' -e 's/^\.data//' rombiosl.s > _rombiosl_.s
"$AS86" _rombiosl_.s -b bios.bin -u- -w- -g -0 -j -O -l rombiosl.txt
./biossums bios.bin > /dev/null
cp bios.bin "$HERE/bochs-legacy-2.8-metapc.bin"
echo "built $HERE/bochs-legacy-2.8-metapc.bin"
