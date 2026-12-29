#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base shared2) Host test: player builds make no sdmc:/nxport/runs/yexp-<stamp> folder (test_run_place.cpp),
# plus its mutation check with --mutate (each mutant edits a copy of yexp_run_place.h / yexp_main.cpp; all must fail).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
R=$here/../../runtime/src/yexp
tmp=$(mktemp -d "${TMPDIR:-/tmp}/runplace.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() { ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" "$here/test_run_place.cpp" -o "$2"; }
build "$R" "$tmp/t"; "$tmp/t" "$R/yexp_main.cpp"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='|' read -r name file old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); rm -rf "$tmp/m"; mkdir -p "$tmp/m"; cp "$R/yexp_run_place.h" "$R/yexp_main.cpp" "$tmp/m/"
  python3 -c 'import sys; p,o,n=sys.argv[1:]; s=open(p).read(); assert s.count(o)==1, "STALE"; open(p,"w").write(s.replace(o,n))' "$tmp/m/$file" "$old" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" "$tmp/m/yexp_main.cpp" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
player gets run folders|yexp_run_place.h|    if (!dev_tools) return {home + "/logs", "yexp.log", false};|
player log per boot|yexp_run_place.h|{home + "/logs", "yexp.log", false};|{home + "/logs", "yexp-" + stamp + ".log", false};
player runFolder flag|yexp_run_place.h|{home + "/logs", "yexp.log", false};|{home + "/logs", "yexp.log", true};
dev no folder|yexp_run_place.h|    return {std::string(kRunsRoot) + "/yexp-" + stamp, "yexp.log", true};|    return {home + "/logs", "yexp.log", false};
fallback same name|yexp_run_place.h|"yexp-" + stamp + ".log", false};|"yexp.log", false};
boot ignores the switch|yexp_main.cpp|yexp::run_place(YEXP_DEV_TOOLS, home, stamp);|yexp::run_place(true, home, stamp);
boot mkdirs runs always|yexp_main.cpp|    if (place.runFolder) {|    if (true) {
run folder not set before its mkdir|yexp_main.cpp|    yexp::set_run_dir(place.dir);  // before the mkdir|    // (gone)
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
