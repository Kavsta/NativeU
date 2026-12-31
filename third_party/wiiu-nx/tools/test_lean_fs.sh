#!/bin/bash
# tools/test_lean_fs.cpp built and run with Mesa's software renderer: bash tools/test_lean_fs.sh <directory of .glsl>
set -e
OUT=${TMPDIR:-/tmp}/test_lean_fs
g++ -std=c++20 -O2 -w "$(dirname "$0")/test_lean_fs.cpp" -o $OUT -lEGL -lGL
LIBGL_ALWAYS_SOFTWARE=1 $OUT "$1"
