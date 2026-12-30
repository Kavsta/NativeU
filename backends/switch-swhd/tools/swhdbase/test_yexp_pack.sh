#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base) MPL-2.0. Tests of the pack step (synthetic shaders only):
#   1. tools/swhdbase/test_yexp_pack.py (yexp_pack.py with a fake dksh_cache)
#   2. test_pack_stamp.cpp: the runtime's trailer reader/writer and mismatch rules (ASan + UBSan)
#   3. cross-check: a pack written by yexp_pack.py, read by the runtime's shader_files.cpp
#   4. with DKSH_CACHE=<real tool>: synthetic GLSL through the real `dksh_cache id/compile` and a pack build
# Usage: tools/swhdbase/test_yexp_pack.sh   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/swhdbase_test_pack.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
PY=${PYTHON:-python3}
"$PY" "$here/test_yexp_pack.py" 2>&1 | grep -E '^(Ran|OK|FAILED|FAIL:|ERROR:)' 
"$PY" "$here/test_yexp_pack.py" >/dev/null 2>&1 || { echo "test_yexp_pack.py FAILED"; exit 1; }
# the package tools (pkg_prune.py, pkg_env_check.py) belong to the local build-host toolchain: tested when present
for t in test_pkg_prune.py test_pkg_env_check.py; do
  [ -f "$here/$t" ] || continue
  "$PY" "$here/$t" >/dev/null 2>&1 || { echo "$t FAILED"; exit 1; }
  echo "$t OK"
done
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
  -I"$root/runtime/src/gfx/deko" "$here/test_pack_stamp.cpp" "$root/runtime/src/gfx/deko/shader_files.cpp" -lz -o "$tmp/t"
"$tmp/t"
# the runtime's GLSL hash (shaders_dk.cpp hash_bytes, extracted from the live source) against yexp_pack.glsl_hash
{ printf '#include <cstdint>\n#include <cstring>\n#include <cstdio>\n#include <cstddef>\n'
  awk '/^uint64_t hash_bytes\(/,/^}/' "$root/runtime/src/gfx/deko/shaders_dk.cpp"
  printf 'int main(int c,char**v){for(int i=1;i<c;i++){size_t n=strlen(v[i]);printf("%%016llx %%016llx %%016llx\\n",(unsigned long long)hash_bytes(v[i],n,0x1111),(unsigned long long)hash_bytes(v[i],n,0x2222),(unsigned long long)hash_bytes(v[i],n,0x3333));}}\n'; } > "$tmp/h.cpp"
${CXX:-clang++} -std=c++20 "$tmp/h.cpp" -o "$tmp/h"
for x in "void main() { a; }" "x" "a longer line of GLSL text, 41 bytes!!!!"; do
  c=$("$tmp/h" "$x"); p=$("$PY" -c 'import sys; sys.path.insert(0, sys.argv[1]); import yexp_pack as y; b=sys.argv[2].encode(); print("%016x %016x %016x" % (y.glsl_hash(b, True), y.glsl_hash(b, False), y.glsl_hash(b, 2)))' "$here" "$x")
  [ "$c" = "$p" ] || { echo "hash FAILED for '$x': runtime $c, yexp_pack $p"; exit 1; }
done
echo "glsl hash: same as the runtime's hash_bytes"
# the NRO side: yexp_build_stamp.cpp with a generated .inc (as build_remote.sh writes it) and without one
mkdir -p "$tmp/st" "$tmp/st0"   # copies: the tree may hold the real generated .inc next to the source
cp "$root/runtime/src/yexp/yexp_build_stamp.cpp" "$root/runtime/src/yexp/yexp_build_stamp.h" "$tmp/st/"
cp "$root/runtime/src/yexp/yexp_build_stamp.cpp" "$root/runtime/src/yexp/yexp_build_stamp.h" "$tmp/st0/"
printf '#define YEXP_BUILD_STAMP "t9+d0badf00d"\n' > "$tmp/st/yexp_build_stamp.inc"
printf '#include "yexp_build_stamp.h"\n#include <cstdio>\nint main(){puts(yexp_build_stamp());}\n' > "$tmp/m.cpp"
${CXX:-clang++} -std=c++20 -Wall -Werror -I"$tmp/st" "$tmp/m.cpp" "$tmp/st/yexp_build_stamp.cpp" -o "$tmp/s"
[ "$("$tmp/s")" = "t9+d0badf00d" ] && [ "$("$PY" -c 'import sys; sys.path.insert(0, sys.argv[1]); import yexp_pack as y; print(y.nro_stamp(sys.argv[2]))' "$here" "$tmp/s")" = "t9+d0badf00d" ] || { echo "build stamp FAILED"; exit 1; }
${CXX:-clang++} -std=c++20 -I"$tmp/st0" "$tmp/m.cpp" "$tmp/st0/yexp_build_stamp.cpp" -o "$tmp/s0"
[ "$("$tmp/s0")" = "unstamped" ] || { echo "unstamped build FAILED"; exit 1; }
echo "build stamp: ok (marker in the binary, 'unstamped' without the .inc)"
# cross-check with a fake tool's pack
"$PY" - "$here" "$tmp" <<'PYEOF'
import os, sys
sys.path.insert(0, sys.argv[1]); import yexp_pack as yp
t = sys.argv[2]; d = yp.wdk1_header(0xABCDEF) + b"".join(
    bytes([s]) + (0x1000 + i).to_bytes(8, "little") + b"\xff" * 128 + bytes([1, 1, 255, 255]) + n.to_bytes(4, "little") + b"D" * n
    for i, (s, n) in enumerate([(0, 40), (4, 0), (4, 9)]))
d += yp.stamp_trailer(2, 0xABCDEF, "x1+dfeed", 0x103)
open(os.path.join(t, "p.nxpak"), "wb").write(d)
PYEOF
got=$("$tmp/t" "$tmp/p.nxpak")
[ "$got" = "2 0000000000abcdef x1+dfeed 3 2 103" ] || { echo "cross-check FAILED: '$got'"; exit 1; }
echo "cross-check: ok ($got)"
if [ -n "${DKSH_CACHE:-}" ]; then
  mkdir -p "$tmp/real/runs/r"
  "$PY" - "$here" "$tmp/real/runs/r" <<'PYEOF'
import os, sys
sys.path.insert(0, sys.argv[1]); import yexp_pack as yp
vs = b"#version 450\nlayout(location = 0) in vec4 a0;\nvoid main() { gl_Position = a0 * 2.0; }\n"
vs17 = (b"#version 450\n" + b"".join(b"layout(location = %d) in vec4 a%d;\n" % (i, i) for i in range(17)) +
        b"void main() { gl_Position = " + b" + ".join(b"a%d" % i for i in range(17)) + b"; }\n")
ps = b"#version 450\nlayout(location = 0) out vec4 o;\nvoid main() { o = vec4(1.0, 0.5, 0.25, 1.0); }\n"
bad = b"#version 450\nvoid main() { this is not glsl; }\n"
src = [(True, vs), (True, vs17), (False, ps), (False, bad)]
open(os.path.join(sys.argv[2], "shadercache_gl.bin"), "wb").write(
    b"WGS1" + b"".join(yp.wgs1_record(v, yp.glsl_hash(g, v), g) for v, g in src))
PYEOF
  "$PY" "$here/yexp_pack.py" ingest --corpus "$tmp/real/c" "$tmp/real/runs" >/dev/null
  "$PY" "$here/yexp_pack.py" build --corpus "$tmp/real/c" --cache "$tmp/real/k" --tool "$DKSH_CACHE" --stamp t1 \
    --out "$tmp/real/o" --jobs 2 | tail -1
  "$PY" - "$tmp/real/o/manifest.json" <<'PYEOF'
import json, sys
m = json.load(open(sys.argv[1]))
assert m["pack"]["shaders"] == 3, m["pack"]        # the 17-input VS compiles (uam patch 14)
assert len(m["failures"]) == 1 and m["failures"][0]["stage"] == "ps", m["failures"]
print("real tool: 3 compiled (17 vertex inputs included), 1 synthetic failure named:", m["failures"][0]["error"][:60])
PYEOF
  got=$("$tmp/t" "$tmp/real/o/yexp-dkshcache.nxpak")
  echo "real pack read by the runtime: $got"
  case "$got" in "3 "*" t1 3 3 100") ;; *) echo "real pack cross-check FAILED"; exit 1;; esac
fi
[ -n "${DKSH_CACHE:-}" ] || echo "real-tool section SKIPPED (set DKSH_CACHE=<host dksh_cache> to run it)"
echo "test_yexp_pack.sh: ALL OK"
