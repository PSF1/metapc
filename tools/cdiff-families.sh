#!/bin/sh
# Runs tools/cdiff-suite.sh (a C plugin against the C dynarec on random
# programs) for the CPUs of tools/cdiff-cpus.txt, JOBS at a time, each on
# the plugin that runs it (plugins/cpu/dynarec,plugins/cpu/PLUGIN). Prints each
# CPU's summary line as it ends, and the whole output of those that failed;
# exits 1 if any did. Before them, test-386 check ops on each CPU (every
# recompiled instruction against the interpreter), on both cores.
#
#   tools/cdiff-families.sh TEST386 [WHICH] [FIRST_SEED] [COUNT] [SLICES]
#
# WHICH: all (the default), a plugin (386, 486, cyrix, winchip, pentium, k6,
# p6) or one TABLE:MODEL of the list. JOBS (default: the host's processors)
# runs that many CPUs at once. FIRST_SEED, COUNT and SLICES as for
# cdiff-suite.sh (defaults 1, 200, 300), for each CPU.
#
# Copyright (C) 2026 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).
set -u

TEST386=$1
WHICH=${2:-all}
FIRST=${3:-1}
COUNT=${4:-200}
SLICES=${5:-300}
HERE=$(dirname "$0")
ROOT=$HERE/..
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2> /dev/null || sysctl -n hw.ncpu 2> /dev/null || echo 2)}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

grep -v '^#' "$HERE/cdiff-cpus.txt" | tr -d '\r' | while IFS='|' read -r plugin cpu fpu; do
        [ -n "$plugin" ] || continue
        case $WHICH in
        all | "$plugin" | "$cpu") echo "$plugin|$cpu|$fpu" ;;
        esac
done > "$WORK/list"
if [ ! -s "$WORK/list" ]; then
        echo "no CPU in tools/cdiff-cpus.txt for '$WHICH'"
        exit 2
fi

# one CPU: its suite's output in a file of its own, then its last line
one() {
        n=$1
        line=$(sed -n "${n}p" "$WORK/list")
        plugin=${line%%|*}
        rest=${line#*|}
        cpu=${rest%%|*}
        fpu=${rest#*|}
        # first the instructions one by one against the interpreter, on both cores
        for core in dynarec c; do
                if ! "$TEST386" check ops --cpu "$cpu" --fpu "$fpu" --core "$core" \
                        --cplugin "$ROOT/plugins/cpu/dynarec,$ROOT/plugins/cpu/$plugin" > "$WORK/ops.$n" 2>&1; then
                        touch "$WORK/failed.$n"
                        cat "$WORK/ops.$n" > "$WORK/out.$n"
                        echo "FAILED: $cpu, check ops on $core: $(tail -n 1 "$WORK/ops.$n")"
                        return
                fi
        done
        if CDIFF_CPU=$cpu CDIFF_FPU=$fpu sh "$HERE/cdiff-suite.sh" "$TEST386" \
                "$ROOT/plugins/cpu/dynarec,$ROOT/plugins/cpu/$plugin" "$FIRST" "$COUNT" "$SLICES" > "$WORK/out.$n" 2>&1; then
                tail -n 1 "$WORK/out.$n"
        else
                touch "$WORK/failed.$n"
                echo "FAILED: $(tail -n 1 "$WORK/out.$n")"
        fi
}

count=$(wc -l < "$WORK/list")
n=1
while [ "$n" -le "$count" ]; do
        j=0
        while [ "$j" -lt "$JOBS" ] && [ "$n" -le "$count" ]; do
                one "$n" &
                n=$((n + 1))
                j=$((j + 1))
        done
        wait
done

status=0
for f in "$WORK"/failed.*; do
        [ -e "$f" ] || continue
        status=1
        echo "=== $(sed -n "${f##*.}p" "$WORK/list")"
        cat "$WORK/out.${f##*.}"
done
exit $status
