#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (asa-look) host test of runtime/src/platform/pad_popup.h (= padkit/popup.h, input-lib) + its mutation check (--mutate).
# ASan + UBSan, no game data. The rest of padkit: runtime/src/platform/padkit/tests/run.sh [--tsan | --mutate].
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); R=$(cd "$here/../../runtime/src" && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/padpopup.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() { ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$1" "$here/test_pad_popup.cpp" -o "$2"; }
build "$R/platform" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='@' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$R/platform/padkit/popup.h" "$old" "$tmp/m/pad_popup.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
pulse 50@pulse_ns = 100'000'000ull@pulse_ns = 50'000'000ull
x bit@{"X", 0x2000}@{"X", 0x1000}
stickl bit@{"StickL", 0x00040000}@{"StickL", 0x00020000}
name prefix@std::strlen(k.n) == len && @
default 1000@uint64_t ms = 2000;@uint64_t ms = 1000;
min 300@ms < 300 ||@ms < 200 ||
max 10000@ms > 10000)@ms > 20000)
digits only@*p < '0' || *p > '9' || @
overflow guard@ || ms > 100000) return false;@) return false;
unknown name@    if (!bit) return false;\n@
toggle at hold@now - since >= c.hold_ns) fired@now - since > c.hold_ns) fired
backwards clock@now >= since && now - since@now - since
progress backwards@|| !c.hold_ns || now < since)@|| !c.hold_ns)
toggle twice@if (!fired && now@if (now
fired reset@down = true, fired = false, since = now@down = true, since = now
since kept@down = true, fired = false, since = now;@down = true, fired = false;
release pulse after toggle@            if (!fired) pulse_until@            pulse_until
no pulse@pulse_until = now + c.pulse_ns;@pulse_until = now;
held passes@uint32_t out = held & ~c.mask;@uint32_t out = held;
others dropped@uint32_t out = held & ~c.mask;@uint32_t out = 0;
pulse edge@if (now < pulse_until)@if (now <= pulse_until)
progress after fire@|| fired || !c.hold_ns@|| !c.hold_ns
progress full@d >= c.hold_ns ? 1.0f@d >= c.hold_ns ? 0.0f
fraction height@if (h > win_h * fraction) h = win_h * fraction, w = h * a;@if (h > win_h) h = win_h, w = h * a;
centre x@r.x = (win_w - w) / 2.0f;@r.x = win_w - w;
centre y@r.y = (win_h - h) / 2.0f;@r.y = 0;
nan window@!(win_w > 0) || !(win_h > 0)@win_w == 0 || win_h == 0
aspect@const float a = float(pic_w) / float(pic_h);@const float a = float(pic_h) / float(pic_w);
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
