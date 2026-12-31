#!/bin/sh
# Measures how much of MetaPC's code the tests run (issue #7): builds MetaPC
# and its unit tests with gcov instrumentation (-DPCEM_COVERAGE=ON, Debug,
# no optimisation, no LTO) in a directory of their own, installs that build,
# runs ctest and the whole-machine tests on it (tests/machine/*.py and
# tests/mcp/boot_test.py, MetaPC's own test BIOS and the free Bochs BIOS:
# no ROM we may not ship), then reports with gcovr:
#
#   BUILD/coverage/index.html     line by line, file by file
#   BUILD/coverage/summary.txt    one line per file
#   BUILD/coverage/areas.md       per area (CPU cores, dynarec, chipsets...)
#
#   tools/coverage.sh [BUILD] [-- CMAKE_ARGS...]
#
# BUILD defaults to build-coverage. The arguments after -- go to cmake the
# first time it configures BUILD (for example -DTINYCC_ROOT=... and, in
# MSYS2, -DMSYS=TRUE). Environment:
#   PYTHON       the Python that runs the machine tests (default python3, else python)
#   RUN_GUI      a prefix for the commands that open MetaPC's window, such as
#                "xvfb-run -a -s '-screen 0 1280x1024x24'" on a Linux without a display
#   COVERAGE_SKIP_MACHINES=1   only ctest
#   COVERAGE_JOBS=N            ctest tests run at once (default: the processors;
#                gcov locks each .gcda file while it merges its counters)
#   COVERAGE_REPORT_ONLY=1     no build and no tests: the report of the counters already there
#
# A test that fails does not stop the measurement: the summary says which
# failed and the exit status is 1.
#
# What gcov does not see: the C plugins (plugins/cpu, plugins/chipset, plugins/card), which TinyCC compiles at
# run time, the code the dynarec generates (only its generator is measured),
# and code that only runs with ROMs MetaPC cannot ship.
#
# Copyright (C) 2026 Pedro A. Pelaez
# Licensed under the GNU General Public License, version 2 (see COPYING).
set -u

SRC=$(cd "$(dirname "$0")/.." && pwd)
BUILD=build-coverage
if [ $# -gt 0 ] && [ "$1" != "--" ]; then
        BUILD=$1
        shift
fi
[ $# -gt 0 ] && [ "$1" = "--" ] && shift
case $BUILD in
/*|?:*) ;;
*) BUILD="$SRC/$BUILD" ;;
esac

if [ -z "${PYTHON:-}" ]; then
        if command -v python3 > /dev/null 2>&1; then PYTHON=python3; else PYTHON=python; fi
fi
RUN_GUI=${RUN_GUI:-}

FAILED=""
if [ "${COVERAGE_REPORT_ONLY:-0}" != 1 ]; then
        if [ ! -f "$BUILD/CMakeCache.txt" ]; then
                cmake -S "$SRC" -B "$BUILD" -G Ninja \
                        -DCMAKE_BUILD_TYPE=Debug \
                        -DPCEM_COVERAGE=ON \
                        -DPCEM_TINYCC=ON \
                        -DCMAKE_INSTALL_PREFIX="$BUILD/dist" \
                        "$@" || exit 1
        fi
        ninja -C "$BUILD" install > "$BUILD/coverage-build.log" 2>&1 || {
                tail -40 "$BUILD/coverage-build.log"
                echo "coverage: the build failed (see $BUILD/coverage-build.log)"
                exit 1
        }

        # Counters from earlier runs out, so the report is this run's.
        find "$BUILD" -name '*.gcda' -delete
        rm -rf "$BUILD/coverage-work"
        mkdir -p "$BUILD/coverage-work"

        # In parallel: the CPU family tests alone take about half an hour
        # one after another at -O0 with gcov.
        ctest --test-dir "$BUILD" --output-on-failure \
                -j "${COVERAGE_JOBS:-$(nproc 2>/dev/null || echo 2)}" || FAILED="$FAILED ctest"

        if [ "${COVERAGE_SKIP_MACHINES:-0}" != 1 ]; then
                PCEM="$BUILD/dist/bin/pcem"
                [ -f "$PCEM.exe" ] && PCEM="$PCEM.exe"
                # The installed pcem has no RPATH: on Linux it finds
                # libpcem-plugin-api.so in dist/lib through the loader's path
                # (on Windows the DLL sits next to pcem.exe).
                LD_LIBRARY_PATH="$BUILD/dist/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
                export LD_LIBRARY_PATH
                WORK="$BUILD/coverage-work"
                for t in machine/cplugin_machines machine/audio_inputs machine/board_ports machine/machine_paths machine/agp_machines machine/boot_disks mcp/boot_test; do
                        name=$(basename $t)
                        echo "coverage: $t"
                        eval "$RUN_GUI" '"$PYTHON" "$SRC/tests/$t.py" "$PCEM" --work "$WORK/$name"' \
                                || FAILED="$FAILED $name"
                done
        fi
fi
rm -rf "$BUILD/coverage"
mkdir -p "$BUILD/coverage"

# gcov runs from the build directory; the sources are reported relative to
# the source tree. The tests' own files and the reference code they compare
# with (tests/chipset/86box) are not MetaPC's and stay out. A source built
# into several programs with different macros (808x.c in the CPU tests and
# in MetaPC) has its functions merged by line.
OUT="$BUILD/coverage"
gcovr --root "$SRC" --object-directory "$BUILD" \
        --gcov-executable "sh $SRC/tools/gcov-text.sh" \
        --gcov-suspicious-hits-threshold 0 \
        --filter "$SRC/src/" --filter "$SRC/includes/" \
        --exclude-unreachable-branches \
        --merge-mode-functions=separate \
        --gcov-ignore-parse-errors=negative_hits.warn_once_per_file \
        --gcov-ignore-errors=no_working_dir_found \
        -j 4 \
        --html-details "$OUT/index.html" --html-title "MetaPC test coverage" \
        --txt "$OUT/summary.txt" --txt-summary \
        --json-summary "$OUT/summary.json" --json-summary-pretty \
        > "$OUT/gcovr.log" 2>&1 || {
        tail -40 "$OUT/gcovr.log"
        echo "coverage: gcovr failed (see $OUT/gcovr.log)"
        exit 1
}
"$PYTHON" "$SRC/tools/coverage_areas.py" "$OUT/summary.json" > "$OUT/areas.md" || exit 1
cat "$OUT/areas.md"
tail -4 "$OUT/gcovr.log"
echo "coverage: report in $OUT/index.html"

if [ -n "$FAILED" ]; then
        echo "coverage: failed:$FAILED"
        exit 1
fi
exit 0
