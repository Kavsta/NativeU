#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Microbench + differential of the CPU stream-out engines on given program files
# (game data: keep them outside the repository). Same flags as the Switch build of yexp_so_cpu.cpp (-O3,
# -ffp-contract=off). Usage: tools/swhdbase/bench_so_cpu.sh PROGRAM.bin...   (BENCH_VERTS, BENCH_REPS; AOT_SRC=the
# generated kernels file from gen_so_aot.sh adds the compiled-ahead arm)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_bench_so_cpu.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O3 -ffp-contract=off -I"$root/runtime/src/yexp" "$here/bench_so_cpu.cpp" \
  "$root/runtime/src/yexp/yexp_so_cpu.cpp" "$root/runtime/src/yexp/yexp_so_split.cpp" \
  "${AOT_SRC:-$root/runtime/src/yexp/yexp_so_aot_stub.cpp}" -o "$out"
"$out" "$@"
