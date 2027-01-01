#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (game-pushmo) host test of runtime/src/hle/vpad_touch.h + its mutation check (--mutate). ASan + UBSan, no game data.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); R=$(cd "$here/../../runtime/src" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/vpadtouch.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() { ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -Wno-unused-parameter -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$1" "$here/test_vpad_touch.cpp" -o "$2"; }
build "$R/hle" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='@' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$R/hle/vpad_touch.h" "$old" "$tmp/m/vpad_touch.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
any word on@return e && e[0] == '1' && e[1] == 0;@return e && e[0] == '1';
x scale@tx * 3883.0f + 92.0f@tx * 3800.0f + 92.0f
x offset@tx * 3883.0f + 92.0f@tx * 3883.0f
y flipped@4095.0f - ty * 3694.0f - 254.0f@ty * 3694.0f + 254.0f
y offset@4095.0f - ty * 3694.0f - 254.0f@4095.0f - ty * 3694.0f
touch flag 0@    r.touch = 1;@    r.touch = 0;
valid 3@    r.validity = 0;\n    return r;@    r.validity = 3;\n    return r;
release clears xy@    r.x = last.x;\n    r.y = last.y;@    r.x = 0;\n    r.y = 0;
release ignored@    if (!touched || !(tx == tx)@    if (!(tx == tx)
nan x ok@ || !(tx == tx) ||@ ||
nan y ok@ || !(ty == ty)) return r;@) return r;
no clamp x@    tx = std::clamp(tx, 0.0f, 1.0f);@
no clamp y@    ty = std::clamp(ty, 0.0f, 1.0f);@
default valid@uint16_t x = 0, y = 0, touch = 0, validity = 3;@uint16_t x = 0, y = 0, touch = 0, validity = 0;
panel little endian@p[0] = uint8_t(v >> 8), p[1] = uint8_t(v);@p[1] = uint8_t(v >> 8), p[0] = uint8_t(v);
panel 2 entries@tp <= 0x62; tp += 8@tp < 0x62; tp += 8
panel word off writes@        if (word) {\n            be16(status + tp + 0@        if (true) {\n            be16(status + tp + 0
panel off valid@word ? r.validity : 3@word ? r.validity : 0
panel y at x@be16(status + tp + 2, r.y);@be16(status + tp + 2, r.x);
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
