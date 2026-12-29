#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/steady) licence TBD by USER. Host unit tests of YEXP_DYNRES_STEADY's controller (runtime/src/gfx/deko/dynres_steady.h),
# synthetic GPU-time traces. Usage: tools/swhdbase/test_dynres_steady.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_dynres_steady.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -ffp-contract=off -fsanitize=address,undefined \
  -I"$root/runtime/src/gfx/deko" "$here/test_dynres_steady.cpp" -o "$out" "$@"
"$out"
