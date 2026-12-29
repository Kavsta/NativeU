#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Host unit tests of the CPU stream-out (synthetic programs only).
# Two builds: the first links the empty compiled-ahead table and writes the kernels of every program the suites compile
# (SO_AOT_EMIT); the second links that generated file and runs every suite again with them attached (SO_AOT=1).
# Usage: tools/swhdbase/test_so_cpu.sh [extra compiler flags]   (CXX=g++ to use gcc; SAN=... sanitizers)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_so_cpu.$$
trap 'rm -f "$out" "$out.aot" "$out.aot.cpp" "$out.tsan"' EXIT
build() {  # $1 output, $2 table source, rest: extra flags
  local o=$1 table=$2; shift 2
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -ffp-contract=off ${SAN:--fsanitize=address,undefined} \
    -I"$root/runtime/src/yexp" "$here/test_so_cpu.cpp" "$root/runtime/src/yexp/yexp_so_cpu.cpp" \
    "$root/runtime/src/yexp/yexp_so_split.cpp" "$root/runtime/src/yexp/yexp_so_reuse.cpp" "$table" -o "$o" "$@"
}
build "$out" "$root/runtime/src/yexp/yexp_so_aot_stub.cpp" "$@"
SO_AOT_EMIT="$out.aot.cpp" "$out"
build "$out.aot" "$out.aot.cpp" "$@"
SO_AOT=1 "$out.aot"
SO_AOT=1 SO_WHOLE=1 "$out.aot"
# (base/p8) the helper (plain and spinning) with the whole-program kernels under TSan
if [ -z "${SAN:-}" ]; then
  SAN=-fsanitize=thread build "$out.tsan" "$out.aot.cpp" "$@"
  TSAN_OPTIONS=halt_on_error=1 SO_AOT=1 SO_WHOLE=1 "$out.tsan"
fi
