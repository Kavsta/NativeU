#!/bin/bash
# tools/test_shader_jit.cpp built for AArch64 and run by qemu: bash tools/test_shader_jit.sh [programs] [seed]
set -e
cd "$(dirname "$0")/.."
RT=third_party/WiiUrecomp/runtime
OUT=${TMPDIR:-/tmp}/test_shader_jit
aarch64-linux-gnu-g++ -std=c++20 -O1 -w -static -fno-strict-aliasing -I$RT -I$RT/gpu tools/test_shader_jit.cpp -o $OUT
qemu-aarch64 $OUT "$@"
