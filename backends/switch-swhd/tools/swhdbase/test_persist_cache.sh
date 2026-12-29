#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base drawcpu) licence TBD by USER. Host unit tests of runtime/src/gfx/deko/persist_cache.h, synthetic data.
# Usage: tools/swhdbase/test_persist_cache.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_persist.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$root/runtime/src/gfx/deko" "$here/test_persist_cache.cpp" -o "$out" "$@"
"$out"
