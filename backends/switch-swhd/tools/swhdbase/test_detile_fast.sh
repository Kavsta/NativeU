#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (yoshi-hitchfix-1231) Builds runtime/tools/detile_fast_test.cpp with the vendored address library sources (host,
# ASan + UBSan) and runs it. DETILE_TEST / DETILE_INC (a directory with src/gfx/deko/detile_fast.h, for mutants) override.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
C="$ROOT/runtime/third_party/cemu"
TEST="${DETILE_TEST:-$ROOT/runtime/tools/detile_fast_test.cpp}"
OUT="$(mktemp -d "${TMPDIR:-/tmp}/detile_fast.XXXXXX")"
trap 'rm -rf "$OUT"' EXIT
"${CXX:-clang++}" -std=c++20 -O1 -w -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -include "$C/cemu_shim.h" -I"$C" -I"$C/Cafe" -I"$ROOT/runtime/third_party/fmt/include" \
    "$TEST" "$C/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib_Coord.cpp" "$C/Cafe/HW/Latte/LatteAddrLib/LatteAddrLib.cpp" \
    -o "$OUT/t"
"$OUT/t"
