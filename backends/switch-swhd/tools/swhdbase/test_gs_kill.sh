#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base gskill) MPL-2.0. Host test of the decompiler's KILL* instructions and geometry-shader cuts
# (runtime/tools/yexp_gs_kill_test.cpp), synthetic programs. Needs CMake, Ninja and zlib.
# Usage: tools/swhdbase/test_gs_kill.sh   (BUILD_DIR=<dir>: kept for incremental runs; JOBS=n, default 4)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
if [ -n "${BUILD_DIR:-}" ]; then
  out=$BUILD_DIR
else
  out=$(mktemp -d "${TMPDIR:-/tmp}/swhdbase_test_gs_kill.XXXXXX")
  trap 'rm -rf "$out"' EXIT
fi
cmake -S "$root/tools/switch/dksh_cache" -B "$out" -G Ninja -DCMAKE_BUILD_TYPE=Release >"$out.cmake.log" 2>&1 || {
  cat "$out.cmake.log"; rm -f "$out.cmake.log"; exit 1; }
rm -f "$out.cmake.log"
build=$(ninja -C "$out" -j "${JOBS:-4}" yexp_gs_kill_test 2>&1) || { echo "$build" | tail -30; exit 1; }
"$out/yexp_gs_kill_test"
