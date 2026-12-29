#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Tests of the console manifest's text form (synthetic manifests only):
#   1. runtime/tools/yexp_manifest_text_test.cpp (yexp_manifest_text.h: round trips, refusals; ASan + UBSan)
#   2. cross-check: every file the runtime's encoder wrote is read back by yexp_pack.py's manifest_from_text, and
#      yexp_pack.py's manifest_to_text writes the same bytes
# Usage: tools/swhdbase/test_manifest_text.sh   (macOS; CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/swhdbase_test_mtext.XXXXXX")
trap 'rm -rf "$tmp"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src/yexp" \
  "$root/runtime/tools/yexp_manifest_text_test.cpp" -o "$tmp/t"
mkdir "$tmp/out"
"$tmp/t" "$tmp/out"
"${PYTHON:-python3}" -I - "$here" "$tmp/out" <<'PY'
import glob, os, sys
sys.path.insert(0, sys.argv[1])
import yexp_pack as yp
n = 0
for t in sorted(glob.glob(os.path.join(sys.argv[2], "m*.txt"))):
    txt = open(t, "rb").read()
    b = open(t[:-4] + ".bin", "rb").read()
    assert yp.manifest_from_text(txt) == b, t
    assert yp.manifest_to_text(b) == txt, t
    n += 1
assert n >= 10, n
print("cross-check: %d files, runtime text == pack reader/writer" % n)
PY
echo "test_manifest_text.sh: ALL OK"
