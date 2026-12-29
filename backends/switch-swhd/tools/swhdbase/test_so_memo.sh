#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p8) licence TBD by USER. Host unit tests of runtime/src/yexp/yexp_so_memo.h (YEXP_SO_MEMO_INVAL), synthetic data;
# --mutate: the mutation check (each mutant edits a temporary copy of the header; the test must fail for every one).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/somemo.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() {  # $1 runtime/src root to use, $2 output
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" "$here/test_so_memo.cpp" -o "$2"
}
build "$root/runtime/src" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
mkdir -p "$tmp/m/yexp" "$tmp/m/gfx/deko"; cp "$root/runtime/src/gfx/deko/idx_keep.h" "$tmp/m/gfx/deko/"
src="$root/runtime/src/yexp/yexp_so_memo.h"
killed=0; total=0
while IFS='|' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1))
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$src" "$old" "$tmp/m/yexp/yexp_so_memo.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
never skips|if (byInval && !verify && !touched && ++m.uses % kRecheck != 0) {|if (false) {
skips without the word|if (byInval && !verify && !touched|if (!verify && !touched
skips in verify|if (byInval && !verify && !touched|if (byInval && !touched
skips although touched|if (byInval && !verify && !touched &&|if (byInval && !verify &&
no recheck|&& ++m.uses % kRecheck != 0) {|) {
recheck period 128|kSlots = 64, kRecheck = 256;|kSlots = 64, kRecheck = 128;
vs pages ignored|pages.changed_since(vsAddr, vsSize, m.seq)|false
fs pages ignored|pages.changed_since(fsAddr, fsSize, m.seq)|false
semantic table ignored|if (addrSame && !memcmp(m.sem, sem, sizeof m.sem)) {|if (addrSame) {
fs bytes not compared|if (!memcmp(m.fs.data(), fs, fsSize) && !memcmp|if (!memcmp
size not compared|m.vsSize == vsSize && m.fsAddr|m.fsAddr
compare keeps the old seq|                m.seq = pages.now();\n                return m.key;|                return m.key;
fill keeps the old seq|        m.key = k;\n        m.seq = pages.now();|        m.key = k;
noinval always|            if (!touched) n.noinval++;|            n.noinval++;
noinval never|            if (!touched) n.noinval++;|
stale never|        if (addrSame && m.key != k) n.stale++;|
uses kept on refill|        m.uses = 0;\n|
cmp not counted|            n.cmp++;\n|
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
