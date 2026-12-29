#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Builds and runs the compiled-ahead stream-out kernel generator (gen_so_aot.cpp).
# Usage: tools/swhdbase/gen_so_aot.sh OUT.cpp PROGRAM.bin...   (game data in and out: keep both out of the repository;
# the build uses local/so_aot/so_aot_kernels.cpp when it exists)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_gen_so_aot.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -I"$root/runtime/src/yexp" "$here/gen_so_aot.cpp" "$root/runtime/src/yexp/yexp_so_cpu.cpp" \
  "$root/runtime/src/yexp/yexp_so_aot_stub.cpp" -o "$out"
"$out" "$@"
