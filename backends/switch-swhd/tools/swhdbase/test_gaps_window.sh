#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base gx2vis) Host test (ASan+UBSan) of the stats windows' raw gap counts and the final partial window
# (runtime/src/yexp/yexp_stats.cpp); --mutate: the mutants below must fail it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gapswin.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() {  # $1 stats source, $2 output
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src" \
    -I"$root/runtime/src/yexp" -I"$root/runtime/include" "$here/test_gaps_window.cpp" "$1" -o "$2"
}
runall() { "$1" && "$1" noswap; }
build "$root/runtime/src/yexp/yexp_stats.cpp" "$tmp/t"; runall "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='^' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -I -c 'import sys; s=open(sys.argv[1]).read(); assert s.count(sys.argv[2].replace("\\n","\n"))==1, "STALE"; open(sys.argv[3],"w").write(s.replace(sys.argv[2].replace("\\n","\n"), sys.argv[4].replace("\\n","\n")))' \
    "$root/runtime/src/yexp/yexp_stats.cpp" "$old" "$tmp/m/yexp_stats.cpp" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m/yexp_stats.cpp" "$tmp/mt" 2>/dev/null && runall "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
no raw line^if (!gaps.empty()) log_msg^if (false) log_msg
raw on every counter^v != g_ext[i].last && is_gap_counter(g_ext[i].name)^v != g_ext[i].last
raw when zero^v != g_ext[i].last && is_gap_counter^is_gap_counter
raw is the total^(unsigned long long)(v - g_ext[i].last));\n                    gaps += b;^(unsigned long long)v);\n                    gaps += b;
shader class missing^"gx2_skip_shader", ^
unsup class missing^"gx2_skip_unsup", ^
reuse class missing^"rect_refused",     "so_cpu_reuse_vdiff"^"rect_refused"
unimpl class missing^"unimpl_imports", ^
boot gaps lost^if (!is_gap_counter(g_ext[i].name)) g_ext[i].last^g_ext[i].last
final raw on every counter^v == g_ext[i].last || !is_gap_counter(g_ext[i].name)^v == g_ext[i].last
final raw is the total^(unsigned long long)(v - g_ext[i].last));\n        gaps += b;\n    }\n    log_msg("[yexp] gaps (final)^(unsigned long long)v);\n        gaps += b;\n    }\n    log_msg("[yexp] gaps (final)
flush repeats^    if (g_flushed) return;\n    g_flushed = true;^    g_flushed = true;
swaps after flush^void on_swap() {\n    std::lock_guard<std::mutex> win(g_win_mu);\n    if (g_flushed) return;^void on_swap() {\n    std::lock_guard<std::mutex> win(g_win_mu);
M
echo "mutants: $killed of $total killed"; [ $killed = $total ]
