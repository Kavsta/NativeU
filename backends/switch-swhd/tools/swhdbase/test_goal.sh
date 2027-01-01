#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (goal stops) Host test of runtime/src/yexp/yexp_goal.h, ASan+UBSan; --mutate: the listed mutants must fail it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/goal.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() {  # $1 header folder, $2 output
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" "$here/test_goal.cpp" -o "$2"
}
build "$root/runtime/src/yexp" "$tmp/t"; "$tmp/t"
# the Switch units do not build on a host: the lines that carry the counting point and the problems into the run
need() { grep -qF -- "$2" "$root/runtime/src/$1" || { echo "FAIL: $1 lacks: $2"; exit 1; }; }
need gfx/deko/capture.cpp 'r.job.goal = yexp::goal_counting();'
need gfx/deko/capture.cpp 'if (ok && job.goal &&'
need yexp/yexp_exit_switch.cpp 'return goal::counting(part, g_exit_file_ns.load'
need yexp/yexp_exit_switch.cpp 'fresh::status_of(reason, !unchecked.empty())'
need yexp/yexp_exit_switch.cpp 'q.load(name, e, out)'
need yexp/yexp_exit_switch.cpp 'goal: shots count pictures asked for from the counting point on'
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='^' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -I -c 'import sys; s=open(sys.argv[1]).read(); o,n=(a.replace(chr(92)+"n",chr(10)) for a in (sys.argv[2],sys.argv[4])); assert s.count(o)==1, "STALE"; open(sys.argv[3],"w").write(s.replace(o,n))' \
    "$root/runtime/src/yexp/yexp_goal.h" "$old" "$tmp/m/yexp_goal.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
names not trimmed^            c.name = trim(c.text.substr(0, o));^            c.name = c.text.substr(0, o);
any name chars^for (const char ch : c.name) ok = ok && word_char(ch);^(void)0;
bad word forgotten^        bad += (bad.empty() ? "" : "; ")^        err = (bad.empty() ? "" : "; ")
unseen unreported^                if (!c.seen)\n^                if (false)\n
seen never set^            c.seen = true;^            (void)0;
unjudged reported^        if (!stepped) return out;^        (void)0;
always counting^return !after_file || !*after_file || open_ns != 0;^return (void)after_file, (void)open_ns, true;
bad clause kept^            out.clear();\n            return false;\n        }\n        out.push_back^            return false;\n        }\n        out.push_back
trailing junk ok^                ok = ok && *end == 0;^                (void)0;
ge as gt^case Op::ge: return v >= want;^case Op::ge: return v > want;
judged before point^        if (now_s < 0 || empty()) return Result::none;^        if (empty()) return Result::none;
no baseline^                v = v >= c.base ? v - c.base : 0;^                (void)0;
late from itself^c.base = first ? v : 0, c.based = true;^c.base = v, c.based = true;
missing is zero^            if (!get(c.name, v, relative)) return false;^            if (!get(c.name, v, relative)) v = 0;
after ignored met^if (here && now_s >= c.after_s && compare^if (here && compare
after ignored fail^if (read(c, v) && now_s >= c.after_s && compare^if (read(c, v) && compare
any instead of all^            else all = false;^            else (void)0;
no when is met^        bool all = !when.empty();^        bool all = true;
met beats fail^        if (!failed.empty()) return why = failed, Result::fail;\n        if (all) return why = met, Result::met;^        if (all) return why = met, Result::met;\n        if (!failed.empty()) return why = failed, Result::fail;
M
echo "mutants: $killed of $total killed"; [ $killed = $total ]
