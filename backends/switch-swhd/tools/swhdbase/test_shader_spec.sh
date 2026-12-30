#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yexpshspec) Host unit tests of runtime/src/gfx/deko/shader_spec.h (YEXP_SHADER_SPEC), synthetic data.
# Usage: tools/swhdbase/test_shader_spec.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_shader_spec.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$root/runtime/src/gfx/deko" "$here/test_shader_spec.cpp" -o "$out" "$@"
"$out"
