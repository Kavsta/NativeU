#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (yexpshbench) Host unit tests of the shader capture format (runtime/src/gfx/deko/shcap.h) and the bench's pure parts
# (tools/swhdbase/shbench/shbench.h), synthetic data. Usage: tools/swhdbase/test_shcap.sh [extra compiler flags]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_shcap.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$here" "$here/test_shcap.cpp" -o "$out" "$@"
"$out"
