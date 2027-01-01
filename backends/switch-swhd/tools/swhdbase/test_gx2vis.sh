#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base gx2vis) Host test (ASan+UBSan) of gx2/yexp_pm4.h and the GX2 stub exit table; --mutate: the mutants below
# must fail it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gx2vis.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() {  # $1 source tree with gx2/, $2 output
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$1" "$here/test_gx2vis.cpp" "$1/gx2/yexp_gx2_counts.cpp" -o "$2"
}
build "$root/runtime/src" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
mkdir -p "$tmp/m/gx2" "$tmp/m/gfx/deko"
cp "$root/runtime/src/gfx/deko/latte_exact.h" "$tmp/m/gfx/deko/"  # (stubaudit) yexp_gx2_counts.cpp's census names
while IFS='^' read -r file name old new; do
  [ -z "$file" ] && continue
  total=$((total + 1))
  cp "$root"/runtime/src/gx2/yexp_pm4.h "$root"/runtime/src/gx2/yexp_gx2_counts.{h,cpp} "$tmp/m/gx2/"
  python3 -I -c 'import sys; o, n = (a.replace("\\n", "\n") for a in sys.argv[2:4]); s=open(sys.argv[1]).read(); assert s.count(o)==1, "STALE"; open(sys.argv[1],"w").write(s.replace(o, n))' \
    "$tmp/m/gx2/$file" "$old" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
yexp_pm4.h^empty is regs^count >= 2 ? kRegs : kEmpty^count >= 1 ? kRegs : kEmpty
yexp_pm4.h^regs need two values^count >= 2 ? kRegs : kEmpty^count >= 3 ? kRegs : kEmpty
yexp_pm4.h^empty is unhandled^: kEmpty) :^: kOther) :
yexp_pm4.h^nop unknown^opcode == 0x10 ? kNop : kOther^kOther
yexp_pm4.h^count off by one^& 0x3FFF) + 1;^& 0x3FFF);
yexp_pm4.h^fit ignores header^count <= words - i - 1;^count <= words - i;
yexp_pm4.h^past end not checked^i < words && count^count
yexp_pm4.h^filler length^return {kFiller, 1,^return {kFiller, 2,
yexp_pm4.h^raw when not fitting^if (type == 0 && fits)^if (type == 0)
yexp_pm4.h^type 1 accepted^if (type != 3 || !fits)^if (!fits)
yexp_pm4.h^context base^return 0xA000;  // IT_SET_CONTEXT_REG^return 0xA001;  // IT_SET_CONTEXT_REG
yexp_pm4.h^resource base^return 0xE000;^return 0xE001;
yexp_pm4.h^ctl base missing^    case 0x6F: return 0xF3FC;  // IT_SET_CTL_CONST^
yexp_gx2_counts.cpp^zero rows printed^if (const uint64_t v = g_yexp_gx2_stub[i].load(std::memory_order_relaxed))^if (const uint64_t v = g_yexp_gx2_stub[i].load(std::memory_order_relaxed); true)
yexp_gx2_counts.cpp^header counts all^.load(std::memory_order_relaxed) != 0;^.load(std::memory_order_relaxed) >= 0;
yexp_gx2_counts.cpp^msaa name^"GX2SetAAMode(MSAA)"^"GX2SetAAMode"
yexp_gx2_counts.cpp^names swapped^"GX2SetAAMode",          "GX2SetHiStencilInfo"^"GX2SetHiStencilInfo",          "GX2SetAAMode"
yexp_gx2_counts.cpp^count is name index^g_yexp_gx2_stub_names[i], (unsigned long long)v);^g_yexp_gx2_stub_names[i], (unsigned long long)(v - 1));
yexp_gx2_counts.cpp^empty counter not registered^{"gx2_pm4_empty", &g_yexp_gx2_pm4_empty},^
yexp_gx2_counts.cpp^empty registered as unhandled^{"gx2_pm4_empty", &g_yexp_gx2_pm4_empty},^{"gx2_pm4_empty", &g_yexp_gx2_pm4_unhandled},
yexp_gx2_counts.h^empty scissor is a gap^&reason == &s.noTarget || &reason == &s.scissorEmpty^&reason == &s.noTarget
yexp_gx2_counts.h^no target is a gap^&reason == &s.noTarget || &reason == &s.scissorEmpty^&reason == &s.scissorEmpty
yexp_gx2_counts.h^stream full benign^&reason == &s.scissorEmpty) return^&reason == &s.scissorEmpty || &reason == &s.streamFull) return
yexp_gx2_counts.h^pending not shader^&reason == &s.shaderPending || ^
yexp_gx2_counts.h^unsupported is other^return g_yexp_gx2_draws_skip_unsupported;^return g_yexp_gx2_draws_skip_other;
yexp_gx2_counts.cpp^benign not registered^{"gx2_skip_benign", &g_yexp_gx2_draws_skip_benign},^
yexp_gx2_counts.h^total not counted^    g_yexp_gx2_stub_total.fetch_add(1, std::memory_order_relaxed);^
yexp_gx2_counts.cpp^census without draws^if (g_yexp_state_census[gfxdk::latte_exact::kCensusDraws]) {^if (true) {
yexp_gx2_counts.cpp^census zero rows skipped^        for (uint32_t i = 0; i < gfxdk::latte_exact::kCensusCount; i++)\n            log_msg("[gx2-state-census]^        for (uint32_t i = 0; i < gfxdk::latte_exact::kCensusCount; i++)\n            if (g_yexp_state_census[i]) log_msg("[gx2-state-census]
M
echo "mutants: $killed of $total killed"; [ $killed = $total ]
