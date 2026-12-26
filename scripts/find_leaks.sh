#!/usr/bin/env bash
# Runs every GoogleTest program of a CMake build under macOS's leaks, which
# lists the memory nothing points to when the program ends, with the stack
# that allocated each block. leaks exits with status 1 when it finds any,
# and above 1 when it cannot look. Each program's report is written to the
# report directory. The status is 1 when any program leaks or could not be
# checked.
#
# Usage: find_leaks.sh <build directory> <report directory>

set -eu

build=$1
reports=$2

failed=0
for tests in "$build"/src/*/*_tests; do
    name=$(basename "$tests")
    report="$reports/$name.leaks"
    status=0
    leaks --atExit -- "$tests" > "$report" 2>&1 || status=$?
    case "$status" in
        0)
            echo "$name: no leaks"
            ;;
        1)
            echo "::error::$name leaks memory"
            awk '/^leaks Report/ { found = 1 } found && shown < 80 { print; shown++ }' "$report"
            failed=1
            ;;
        *)
            echo "::error::leaks could not check $name (status $status)"
            tail -n 20 "$report"
            failed=1
            ;;
    esac
done
exit "$failed"
