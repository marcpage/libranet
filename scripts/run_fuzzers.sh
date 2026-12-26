#!/usr/bin/env bash
# Runs every fuzzer of a CMake build for the seconds given, all at once.
# One that finds a fault stops, and saves the input that caused it in the
# build's findings directory. The end of the log of each that fails is
# shown, and then the status is 1.
#
# Usage: run_fuzzers.sh <build directory> <seconds>

set -eu

build=$1
seconds=$2

mkdir -p "$build/findings"
names=()
pids=()
for fuzzer in "$build"/src/*/*_fuzzer; do
    name=$(basename "$fuzzer")
    mkdir -p "$build/corpus/$name"
    "$fuzzer" -max_total_time="$seconds" -timeout=10 \
        -artifact_prefix="$build/findings/$name-" \
        "$build/corpus/$name" > "$build/$name.log" 2>&1 &
    names+=("$name")
    pids+=("$!")
done

failed=0
for index in "${!pids[@]}"; do
    name=${names[$index]}
    if wait "${pids[$index]}"; then
        echo "$name: no faults"
    else
        echo "::error::$name found a fault"
        tail -n 60 "$build/$name.log"
        failed=1
    fi
done
exit "$failed"
