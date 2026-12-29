#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Host unit tests of YEXP_LOADSCREEN's logic (runtime/src/yexp/yexp_loadscreen.h), synthetic data.
# Usage: tools/swhdbase/test_loadscreen.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_loadscreen.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -ffp-contract=off -fsanitize=address,undefined \
  -I"$root/runtime/src/yexp" "$here/test_loadscreen.cpp" -o "$out" "$@"
"$out"
