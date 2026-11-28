#!/bin/sh
# Regenerate golden-808x.txt from the C core.
#
#   tests/cpu808x/make-golden.sh path/to/test-808x [COUNT]
#
# Each case runs in its own process, so it starts from the state a freshly
# started emulator has, whatever build of the core the binary was made from.
# Only regenerate the file when the C core's behaviour is meant to change;
# the Lua core is checked against it.
set -e
bin="$1"
count="${2:-400}"
if [ -z "$bin" ]; then
        echo "usage: $0 path/to/test-808x [COUNT]" >&2
        exit 2
fi
out="$(dirname "$0")/golden-808x.txt"
: > "$out"
i=0
while [ "$i" -lt "$count" ]; do
        "$bin" golden "$i" 1 >> "$out"
        i=$((i + 1))
done
echo "wrote $count cases to $out"
