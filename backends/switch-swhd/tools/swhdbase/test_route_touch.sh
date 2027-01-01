#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (asa-light2) host test of runtime/src/yexp/yexp_route (runtime/tools/yexp_route_test.cpp, incl. the TOUCH@x,y step) + its
# mutation check of the touch parts (--mutate; equivalent, not listed: dropping the comma check, since the text after a
# missing comma is then the whole step, which never parses as a number). ASan + UBSan, no game data. The title routes in titles/*/routes must parse.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); top=$(cd "$here/../.." && pwd); Y=$top/runtime/src/yexp
tmp=$(mktemp -d "${TMPDIR:-/tmp}/routetouch.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
san="-fsanitize=address,undefined -fno-sanitize-recover=all"
routes=("$top"/titles/*/routes/*.txt)
build() {  # $1: folder holding yexp_route.cpp (yexp_route.h beside it)
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror $san -DYEXP_ROUTE_TEST -I"$1" -I"$top/runtime/src/yexp" \
    "$top/runtime/tools/yexp_route_test.cpp" "$1/yexp_route.cpp" -o "$2"; }
build "$Y" "$tmp/t"; "$tmp/t" "${routes[@]}"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
mkdir -p "$tmp/m/scbl" "$tmp/m/yexp"; cp "$top/runtime/src/scbl/pad.h" "$tmp/m/scbl/"; cp "$Y/yexp_route.h" "$tmp/m/yexp/"
while IFS='~' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1))
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$Y/yexp_route.cpp" "$old" "$tmp/m/yexp/yexp_route.cpp" "$new" || { echo "STALE $name"; continue; }
  if ! build "$tmp/m/yexp" "$tmp/mt" 2>"$tmp/err"; then echo "BUILD FAILED $name (a broken mutant is not a kill):"; head -5 "$tmp/err"; continue; fi
  if "$tmp/mt" "${routes[@]}" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
no touch flag~if (s.touch) out.touch = true, out.tx = s.tx, out.ty = s.ty;~if (s.touch) out.tx = s.tx, out.ty = s.ty;
touch always~if (s.touch) out.touch = true, out.tx = s.tx, out.ty = s.ty;~out.touch = true, out.tx = s.tx, out.ty = s.ty;
x for y~out.ty = s.ty;  // (asa-light2)~out.ty = s.tx;  // (asa-light2)
y kept~out.tx = s.tx, out.ty = s.ty;~out.tx = s.tx;
apply ignores range~if (!route_down(s, fired, swap)) continue;\n        out.buttons~if (!route_in_range(s, fired, swap)) continue;\n        out.buttons
buttons replaced~out.buttons |= s.buttons;\n        if (s.lx) out.lx~out.buttons = s.buttons;\n        if (s.lx) out.lx
second touch allowed~if (st.touch || comma == std::string::npos~if (comma == std::string::npos
flag unset~st.touch = true;\n            any = true;~any = true;
any unset~st.touch = true;\n            any = true;~st.touch = true;
prefix 5~b.compare(0, 6, "TOUCH@") == 0~b.compare(0, 5, "TOUCH") == 0
over one~if (!digit || d > 1.0) return false;~if (!digit) return false;
no digit ok~if (!digit || d > 1.0) return false;~if ((void)digit, d > 1.0) return false;
two dots~if (dot) return false;\n            dot = true;~dot = true;
fraction scale~if (dot) frac += (scale /= 10) * (ch - '0');~if (dot) frac += (scale / 10) * (ch - '0');
fraction lost~if (dot) frac += (scale /= 10) * (ch - '0');~if (dot) frac += 0 * (scale /= 10);
long text~if (s.empty() || s.size() > 8) return false;~if (s.empty()) return false;
other chars~} else\n            return false;\n    }\n    const double~}\n    }\n    const double
x from y~!parse_unit(b.substr(6, comma - 6), st.tx)~!parse_unit(b.substr(comma + 1), st.tx)
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
