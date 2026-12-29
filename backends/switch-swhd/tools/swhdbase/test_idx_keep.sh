#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p7) licence TBD by USER. Host unit tests of runtime/src/gfx/deko/idx_keep.h (YEXP_IDX_KEEP), synthetic data.
# Usage: tools/swhdbase/test_idx_keep.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_idx_keep.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$root/runtime/src/gfx/deko" "$here/test_idx_keep.cpp" -o "$out" "$@"
"$out"
