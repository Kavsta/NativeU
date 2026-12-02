#!/usr/bin/env bash
set -euo pipefail

repo_root=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
build_dir=${1:-"$repo_root/build/audio-tests"}
build_type=${CMAKE_BUILD_TYPE:-Release}

# Disabling SDL discovery keeps this check independent of graphical runners.
cmake -S "$repo_root" -B "$build_dir" \
    -DCMAKE_BUILD_TYPE="$build_type" \
    -DNWIIU_BUILD_STUDIO=OFF \
    -DCMAKE_DISABLE_FIND_PACKAGE_SDL3=ON
cmake --build "$build_dir" --target cafe_runtime_test machine_test \
    --parallel "${CMAKE_BUILD_PARALLEL_LEVEL:-2}"
ctest --test-dir "$build_dir" -L '^audio$' --output-on-failure --no-tests=error
