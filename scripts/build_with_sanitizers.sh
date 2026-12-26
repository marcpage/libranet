#!/usr/bin/env bash
# Configures and builds the CMake project in the current directory for
# Debug, with the CMake options given, which name the sanitizers, through
# ccache. It uses the Debug build's Conan files, which must be there
# already. The ccache entries this build did not use are dropped once it
# passes.
#
# Usage: build_with_sanitizers.sh <build directory> <cmake option>...

set -eu

build=$1
shift

ccache --zero-stats
cmake -S . -B "$build" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
    --toolchain "$PWD/build/Debug/generators/conan_toolchain.cmake" \
    "$@"
cmake --build "$build"
ccache --evict-older-than "$((SECONDS + 60))s"
ccache --show-stats
