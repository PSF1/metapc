#!/bin/sh
# Regenerate golden-808x.txt from the C core.
#
#   tests/cpu808x/make-golden.sh path/to/test-808x [COUNT]
#
# Only do this when the C core's behaviour is meant to change: the file is
# what both the C core and its C plugin (plugins/cpu/808x) are checked against.
set -e
bin="$1"
count="${2:-400}"
if [ -z "$bin" ]; then
        echo "usage: $0 path/to/test-808x [COUNT]" >&2
        exit 2
fi
out="$(dirname "$0")/golden-808x.txt"
"$bin" golden 0 "$count" > "$out"
echo "wrote $count cases to $out"
