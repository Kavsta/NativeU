#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base gspack) MPL-2.0. Host unit tests of tools/switch/dksh_cache/gs_programs.h (dksh_cache --gs), synthetic
# data. Usage: tools/swhdbase/test_gs_programs.sh [extra compiler flags]   (CXX=g++ to use gcc;
# GS_PROGRAMS_INCLUDE=<dir>: another gs_programs.h, for the mutation check)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=${TMPDIR:-/tmp}/swhdbase_test_gs_programs.$$
trap 'rm -f "$out"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"${GS_PROGRAMS_INCLUDE:-$root/tools/switch/dksh_cache}" -I"$root/runtime/src" "$here/test_gs_programs.cpp" -o "$out" "$@"
"$out"
