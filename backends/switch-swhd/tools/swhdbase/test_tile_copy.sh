#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yoshihub) MPL-2.0. Host tests of runtime/src/gfx/surface_tile_copy.h (YEXP_CPU_COPY_TILES), synthetic
# data. Usage: tools/swhdbase/test_tile_copy.sh [extra compiler flags]   (CXX=g++ to use gcc;
# TILE_COPY_HEADER_DIR=<dir with gfx/surface_tile_copy.h> tests another copy of the header: mutate_tile_copy.py)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
cemu="$root/runtime/third_party/cemu"
hdr=${TILE_COPY_HEADER_DIR:-$root/runtime/src}
out=${TMPDIR:-/tmp}/swhdbase_test_tilecopy.$$
mkdir -p "$out"
trap 'rm -rf "$out"' EXIT
cxx=${CXX:-clang++}
common=(-std=c++20 -O1 -g -fsanitize=address,undefined -DFMT_HEADER_ONLY -include "$cemu/cemu_shim.h"
        -isystem "$root/runtime/third_party/fmt/include" -isystem "$cemu")
"$cxx" "${common[@]}" -w -c "$cemu/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.cpp" -o "$out/a.o"
"$cxx" "${common[@]}" -w -c "$cemu/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib_Coord.cpp" -o "$out/b.o"
"$cxx" "${common[@]}" -Wall -Wextra -Werror -Wno-unused-parameter -I"$hdr" "$here/test_tile_copy.cpp" "$out/a.o" "$out/b.o" -o "$out/t" "$@"
"$out/t"
