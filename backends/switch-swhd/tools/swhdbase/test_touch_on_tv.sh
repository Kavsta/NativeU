#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (game-pushmo) host test of runtime/src/platform/touch_on_tv.h + its mutation check (--mutate). ASan + UBSan, no game data.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); R=$(cd "$here/../../runtime/src" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/touchtv.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() { ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$1" "$here/test_touch_on_tv.cpp" -o "$2"; }
build "$R/platform" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='@' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$R/platform/touch_on_tv.h" "$old" "$tmp/m/touch_on_tv.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
any word on@e && e[0] == '1' && e[1] == 0@e && e[0] == '1'
empty on@return e && e[0]@return !e || e[0]
width 1920@kW = 1280.0f@kW = 1920.0f
height 1080@kH = 720.0f@kH = 1080.0f
x edge in@x < kW@x <= kW
y edge in@y < kH@y <= kH
negative x in@x >= 0.0f && y@x >= -1.0f && y
negative y in@y >= 0.0f && x@y >= -1.0f && x
nan in@!(x >= 0.0f && y >= 0.0f && x < kW && y < kH)@(x < 0.0f || y < 0.0f || x >= kW || y >= kH)
axes swapped@tx = x / kW;@tx = y / kH;
writes outside@    if (!(x >= 0.0f && y >= 0.0f && x < kW && y < kH)) return false;  // (NaN is outside)\n    tx = x / kW;\n    ty = y / kH;@    tx = x / kW;\n    ty = y / kH;\n    if (!(x >= 0.0f && y >= 0.0f && x < kW && y < kH)) return false;
route no latch@    if (l.target == Latch::kNone) l.target@    l.target
route no release@        l.target = Latch::kNone;\n        return false;@        return false;
route corner moves@        if (corner_hit) l.tx = cx, l.ty = cy;@        l.tx = cx, l.ty = cy;
route tv first@corner_hit ? Latch::kCorner : Latch::kTv@Latch::kTv
route down ignored@    if (!down) {@    if (false) {
corner no latch@    if (l.target == Latch::kNone && corner_hit) l.target@    if (corner_hit) l.target
corner tv start ok@    else if (l.target == Latch::kNone) l.target = Latch::kTv;@
corner tv taken@    if (l.target != Latch::kCorner) return false;@    ;
corner always moves@    if (corner_hit) l.tx = cx, l.ty = cy;\n    tx = l.tx, ty@    l.tx = cx, l.ty = cy;\n    tx = l.tx, ty
corner no release@return l.target = Latch::kNone, false;@return false;
corner down ignored@    if (!down) return l.target@    if (false) return l.target
corner y from x@    tx = l.tx, ty = l.ty;@    tx = l.tx, ty = l.tx;
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
