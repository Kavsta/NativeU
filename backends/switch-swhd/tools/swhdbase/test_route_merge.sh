#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (asa-touch-ack) host test of runtime/src/yexp/route_merge.h + its mutation check (--mutate). ASan + UBSan, no game data.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); R=$(cd "$here/../../runtime/src" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/routemerge.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() { ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$1" -I"$R" "$here/test_route_merge.cpp" -o "$2"; }
build "$R" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='@' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m/yexp" "$tmp/m/scbl" "$tmp/m/hle"
  cp "$R/scbl/pad.h" "$tmp/m/scbl/"; cp "$R/hle/vpad_touch.h" "$tmp/m/hle/"
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$R/yexp/route_merge.h" "$old" "$tmp/m/yexp/route_merge.h" "$new" || { echo "STALE $name"; continue; }
  if ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$tmp/m" "$here/test_route_merge.cpp" -o "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
route replaces (old bug)@    if (!latch.live.load(std::memory_order_relaxed)) return route;@    return route;
live always@    if (!latch.live.load(std::memory_order_relaxed)) return route;@
no latch store@ && !latch.live.exchange(true) && first) *first = true;@ && first) *first = true;
first never@ && first) *first = true;@ && first) *first = false;
latch not sticky@    if (!latch.live.load(std::memory_order_relaxed)) return route;@    if (!live_active(live)) return route;
touch does not latch@return s.buttons != 0 || s.touch;@return s.buttons != 0;
buttons do not latch@return s.buttons != 0 || s.touch;@return s.touch;
sticks latch@return s.buttons != 0 || s.touch;@return s.buttons != 0 || s.touch || s.lx != 0 || s.ry != 0;
route buttons replace@    o.buttons |= route.buttons;@    o.buttons = route.buttons;
route buttons dropped@    o.buttons |= route.buttons;@
route lx dropped@    if (route.lx != 0) o.lx = route.lx;@
route ly dropped@    if (route.ly != 0) o.ly = route.ly;@
route rx dropped@    if (route.rx != 0) o.rx = route.rx;@
route ry dropped@    if (route.ry != 0) o.ry = route.ry;@
route lx always@    if (route.lx != 0) o.lx = route.lx;@    o.lx = route.lx;
route ry always@    if (route.ry != 0) o.ry = route.ry;@    o.ry = route.ry;
route touch dropped@    if (route.touch) o.touch = true, o.tx = route.tx, o.ty = route.ty;\n@\n
route touch xy kept live@o.tx = route.tx, o.ty = route.ty;@o.tx = o.tx, o.ty = o.ty;
route touch always@    if (route.touch) o.touch = true,@    if (true) o.touch = route.touch,
live touch dropped@    pad::State o = live;@    pad::State o = live; o.touch = false;
M
# (equivalent, not listed: dropping the exchange's result keeps one log line single-threaded; it only matters when two
#  guest threads take over in the same instant)
echo "$killed of $total mutations killed"; [ $killed = $total ]
