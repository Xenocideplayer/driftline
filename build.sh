#!/bin/sh
# Builds Driftline on Linux and runs the tests, printing a short summary.
#   ./build.sh             build and test
#   ./build.sh --package   also make dist/driftline_<version>_<arch>.deb (see packaging/README.md)
# Needs: g++, cmake and Qt 6.4+ (Ubuntu/Debian: sudo apt install g++ cmake make qt6-base-dev)
# Set BUILD_DIR to build somewhere else than build-linux. The full logs land in that folder.
set -u
package=no
case "${1:-}" in
    "") ;;
    --package) package=yes ;;
    *) echo "Unknown option '$1'. Use: ./build.sh [--package]"; exit 2 ;;
esac
root=$(cd "$(dirname "$0")" && pwd)
build=${BUILD_DIR:-$root/build-linux}
mkdir -p "$build" || exit 1
build=$(cd "$build" && pwd)    # so a BUILD_DIR like "out" still works after changing folder

if ! cmake -S "$root" -B "$build" -DCMAKE_BUILD_TYPE=Release > "$build/configure.log" 2>&1; then
    tail -n 30 "$build/configure.log"
    echo "CONFIGURE FAILED (full log: $build/configure.log)"
    exit 1
fi
# One compiler per processor: without a number, make starts them all at once and can run out of memory.
if ! cmake --build "$build" --parallel "$(nproc)" > "$build/build.log" 2>&1; then
    grep -E -A3 ': (fatal )?error|undefined reference|multiple definition' "$build/build.log" | head -n 60
    echo "BUILD FAILED (full log: $build/build.log)"
    exit 1
fi
echo "BUILD OK ($(grep -c 'warning:' "$build/build.log") warnings; log: $build/build.log)"

# One suite at a time, so a crash or a hang in one still lets the others report.
suites=$("$build/driftline_tests" --list)
if [ -z "$suites" ]; then
    echo "TESTS FAILED: no test suites found"
    exit 1
fi
bad=0
for suite in $suites; do
    log="$build/test-$suite.log"
    QT_QPA_PLATFORM=offscreen timeout 300 "$build/driftline_tests" "$suite" > "$log" 2>&1
    status=$?
    grep -E -A1 '^(FAIL!|XPASS|QFATAL)' "$log" | sed 's/^/  /'
    totals=$(grep '^Totals' "$log" | tail -n 1)
    if [ "$status" -eq 124 ]; then
        totals="HUNG, stopped after 300 s (log: $log)"
    elif [ -z "$totals" ]; then
        totals="crashed or printed nothing (log: $log)"
    fi
    case "$totals" in
        Totals*) [ "$status" -eq 0 ] || bad=$((bad + 1)) ;;
        *) bad=$((bad + 1)) ;;
    esac
    echo "$suite: $totals"
done
if [ "$bad" -ne 0 ]; then
    echo "TESTS FAILED in $bad suite(s)"
    exit 1
fi
echo "ALL TESTS PASSED"
echo "Done: $build/driftline"

if [ "$package" = yes ]; then
    rm -f "$build"/*.deb
    if ! (cd "$build" && cpack > "$build/package.log" 2>&1); then
        tail -n 20 "$build/package.log"
        echo "PACKAGE FAILED (full log: $build/package.log)"
        exit 1
    fi
    mkdir -p "$root/dist" && cp "$build"/*.deb "$root/dist/" || exit 1
    for deb in "$build"/*.deb; do
        echo "Done: $root/dist/$(basename "$deb")"
    done
fi
