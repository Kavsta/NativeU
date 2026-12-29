#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p7) licence TBD by USER. Host test of the stats hitch line (runtime/src/yexp/yexp_stats.cpp), ASan+UBSan;
# --mutate: the listed mutants of the hitch code must fail it. (Not listed, equivalent: dropping g_fs_ok from the
# print test; the first swap has interval 0 and stores the first snapshot.)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/hitchline.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() {  # $1 stats source, $2 output
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src" \
    -I"$root/runtime/src/yexp" -I"$root/runtime/include" "$here/test_hitch_line.cpp" "$1" -o "$2"
}
runall() { "$1" on && "$1" off && "$1" cap; }
build "$root/runtime/src/yexp/yexp_stats.cpp" "$tmp/t"; runall "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='^' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -I -c 'import sys; s=open(sys.argv[1]).read(); assert s.count(sys.argv[2])==1, "STALE"; open(sys.argv[3],"w").write(s.replace(sys.argv[2], sys.argv[4]))' \
    "$root/runtime/src/yexp/yexp_stats.cpp" "$old" "$tmp/m/yexp_stats.cpp" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m/yexp_stats.cpp" "$tmp/mt" 2>/dev/null && runall "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
limit ge^ms > lim && g_hitch_lines^ms >= 0 && g_hitch_lines
off ignored^    if (lim <= 0) return;^    if (lim < 0) return;
snap not kept^    g_fs = cur;^    (void)cur;
cap off by one^if (g_hitch_lines++ == hitch_max()) {^if (g_hitch_lines++ == hitch_max() + 1) {
ext all^                if (cur.ext[i] == g_fs.ext[i]) continue;^                if (false) continue;
ext late^const int n = std::min(cur.ext_n, g_fs.ext_n);^const int n = cur.ext_n;
wait delta^const double d = tick_ms(cur.wait_t[i] - g_fs.wait_t[i]);^const double d = tick_ms(cur.wait_t[i]);
rop all^                if (cur.rop[i] == g_fs.rop[i]) continue;^                if (false) continue;
swap number^(unsigned long long)g_swaps, ms,^(unsigned long long)(g_swaps - 1), ms,
M
echo "mutants: $killed of $total killed"; [ $killed = $total ]
