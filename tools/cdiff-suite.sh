#!/bin/sh
# Runs the K6-2 C plugin against the C dynarec on many random programs:
# for each seed, test-386 cdiff-run once on each core (a process per run,
# see tests/cpu386/test_cdiff.c), then cdiff-compare. Prints one line per
# seed and a summary; exits 1 if any seed differs or a run could not be
# compared. A seed where only the C dynarec (the reference) crashes, after
# matching up to there, is counted apart and is not a failure (see
# tests/cpu386/test_cdiff.c).
#
#   tools/cdiff-suite.sh TEST386 PLUGIN_DIR [FIRST_SEED] [COUNT] [SLICES]
#
# TEST386 is the test-386 program (built with -DPCEM_TINYCC=ON), PLUGIN_DIR
# the plugin (plugins/c/k6). Defaults: seeds 1-200, 300 slices.
#
# Copyright (C) 2026 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).
set -u

TEST386=$1
PLUGIN=$2
FIRST=${3:-1}
COUNT=${4:-200}
SLICES=${5:-300}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

match=0
undefined=0
differ=0
failed=0
seed=$FIRST
last=$((FIRST + COUNT - 1))
while [ "$seed" -le "$last" ]; do
        rm -f "$WORK/dynarec" "$WORK/plugin"
        # A run that crashes writes what it has and is compared all the same.
        "$TEST386" cdiff-run "$seed" "$WORK/dynarec" --core dynarec --slices "$SLICES" > "$WORK/log" 2>&1
        "$TEST386" cdiff-run "$seed" "$WORK/plugin" --core c --cplugin "$PLUGIN" --slices "$SLICES" >> "$WORK/log" 2>&1
        if [ ! -s "$WORK/dynarec" ] || [ ! -s "$WORK/plugin" ]; then
                echo "seed $seed: a run wrote nothing"
                sed 's/^/  /' "$WORK/log"
                failed=$((failed + 1))
        else
                "$TEST386" cdiff-compare "$WORK/dynarec" "$WORK/plugin"
                case $? in
                0) match=$((match + 1)) ;;
                1) differ=$((differ + 1)) ;;
                3) undefined=$((undefined + 1)) ;;
                *) failed=$((failed + 1)) ;;
                esac
        fi
        seed=$((seed + 1))
done

echo "seeds $FIRST-$last, $SLICES slices: $match match, $differ differ, $failed could not be compared, $undefined only the reference crashed"
[ "$differ" -eq 0 ] && [ "$failed" -eq 0 ]
