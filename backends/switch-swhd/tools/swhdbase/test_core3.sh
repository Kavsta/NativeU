#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/steady) licence TBD by USER. Host unit tests of YEXP_CORE3's rule (runtime/src/platform/yexp_core3.h), plus
# its mutation check when called with --mutate.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
src="$root/runtime/src/platform/yexp_core3.h"
build() {  # $1 include dir, $2 output
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" "$here/test_core3.cpp" -o "$2"
}
tmp=$(mktemp -d "${TMPDIR:-/tmp}/core3.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build "$(dirname "$src")" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='|' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -c 'import sys; s=open(sys.argv[1]).read(); assert s.count(sys.argv[2])==1, "STALE"; open(sys.argv[3],"w").write(s.replace(sys.argv[2], sys.argv[4]))' "$src" "$old" "$tmp/m/yexp_core3.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
word any 1x|return e && e[0] == '1' && e[1] == 0;|return e && e[0] == '1';
word null|return e && e[0] == '1' && e[1] == 0;|return e[0] == '1' && e[1] == 0;
bit 2|return (mask & 0x8u) != 0;|return (mask & 0x4u) != 0;
mask ignored|if (!maskOk || !mask_has_core3(mask)) return false;|if (!maskOk) return false;
ok ignored|if (!maskOk || !mask_has_core3(mask)) return false;|if (!mask_has_core3(mask)) return false;
word ignored|return !yexpBuild || word_on(word);|return true;
yexp as swhd|return !yexpBuild || word_on(word);|return yexpBuild || word_on(word);
swhd needs word|return !yexpBuild || word_on(word);|return word_on(word);
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
