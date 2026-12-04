#!/bin/sh
# Runs the K6-2 C plugin against the C dynarec on many random programs:
# for each seed, test-386 cdiff-run once on each core (a process per run,
# see tests/cpu386/test_cdiff.c), then cdiff-compare. Prints one line per
# seed and a summary; exits 1 if any seed differs or a run could not be
# compared. A seed where only the C dynarec (the reference) crashes, after
# matching up to there, is counted apart and is not a failure (see
# tests/cpu386/test_cdiff.c). A seed that differs is run again in single
# blocks from the slice that differs (TEST_CDIFF_FINE), to name the block.
#
#   tools/cdiff-suite.sh TEST386 PLUGIN_DIR [FIRST_SEED] [COUNT] [SLICES]
#
# TEST386 is the test-386 program (built with -DPCEM_TINYCC=ON), PLUGIN_DIR
# the plugin (plugins/c/k6). Defaults: seeds 1-200, 300 slices.
#
# A run that hangs in a slice ends itself after 10 s (TEST_CDIFF_HANG, see
# tests/cpu386/test_cdiff.c) and counts as a crash. In case that fails, a run
# gets CDIFF_TIMEOUT seconds (default 120; one takes about a second): a run
# that goes over is reported with its seed and core, and the suite goes on.
#
# Copyright (C) 2026 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).
set -u

TEST386=$1
PLUGIN=$2
FIRST=${3:-1}
COUNT=${4:-200}
SLICES=${5:-300}

TIMEOUT=${CDIFF_TIMEOUT:-120}

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

# Runs a command with the time limit: timeout(1) where there is one (Linux,
# MSYS2), Perl's alarm on macOS. Exit code 124 when the time runs out.
limited() {
        if command -v timeout > /dev/null 2>&1; then
                timeout "$TIMEOUT" "$@"
        else
                perl -e 'alarm shift; exec @ARGV or exit 127' "$TIMEOUT" "$@"
                rc=$?
                # killed by SIGALRM
                [ "$rc" -eq 142 ] && return 124
                return "$rc"
        fi
}

# One run; says how it ended when that was not normal (0) or a crash (3).
run() {
        core=$1
        shift
        limited "$TEST386" cdiff-run "$seed" "$@" --slices "$SLICES" >> "$WORK/log" 2>&1
        rc=$?
        case $rc in
        0 | 3) ;;
        124) echo "seed $seed: the $core run did not end in ${TIMEOUT} s" >> "$WORK/log" ;;
        *) echo "seed $seed: the $core run ended with exit code $rc" >> "$WORK/log" ;;
        esac
}

match=0
undefined=0
differ=0
failed=0
seed=$FIRST
last=$((FIRST + COUNT - 1))
while [ "$seed" -le "$last" ]; do
        rm -f "$WORK/dynarec" "$WORK/plugin"
        # A run that crashes writes what it has and is compared all the same.
        : > "$WORK/log"
        run "C dynarec" "$WORK/dynarec" --core dynarec
        run plugin "$WORK/plugin" --core c --cplugin "$PLUGIN"
        if [ ! -s "$WORK/dynarec" ] || [ ! -s "$WORK/plugin" ]; then
                echo "seed $seed: a run wrote nothing"
                sed 's/^/  /' "$WORK/log"
                failed=$((failed + 1))
        else
                "$TEST386" cdiff-compare "$WORK/dynarec" "$WORK/plugin" > "$WORK/cmp"
                rc=$?
                cat "$WORK/cmp"
                case $rc in
                0) match=$((match + 1)) ;;
                1)
                        differ=$((differ + 1))
                        # again in single blocks from that slice on, to find
                        # the block where the runs part
                        slice=$(sed -n 's/.*differs after slice \([0-9]*\).*/\1/p' "$WORK/cmp")
                        if [ -n "$slice" ]; then
                                rm -f "$WORK/dynarec" "$WORK/plugin"
                                export TEST_CDIFF_FINE=$slice
                                run "C dynarec" "$WORK/dynarec" --core dynarec
                                run plugin "$WORK/plugin" --core c --cplugin "$PLUGIN"
                                unset TEST_CDIFF_FINE
                                echo "  in single blocks from slice $slice:"
                                "$TEST386" cdiff-compare "$WORK/dynarec" "$WORK/plugin" 2>&1 | sed 's/^/    /'
                        fi
                        ;;
                3) undefined=$((undefined + 1)) ;;
                *) failed=$((failed + 1)) ;;
                esac
        fi
        seed=$((seed + 1))
done

echo "seeds $FIRST-$last, $SLICES slices: $match match, $differ differ, $failed could not be compared, $undefined only the reference crashed"
[ "$differ" -eq 0 ] && [ "$failed" -eq 0 ]
