#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (yoshi-imgheap-1231) MPL-2.0. Host unit test, synthetic data:
#   runtime/tools/image_chunks_start_test.cpp   gfx/deko/image_chunks_start.h (WWHD_DK_IMAGE_CHUNKS_START): the word's
#                                                parse, the fill loop, a heap model (same chunks at the peak, none later)
# with ASan+UBSan. Usage: tools/swhdbase/test_imgheap.sh [extra compiler flags]   (CXX=g++ to use gcc)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/swhdbase_imgheap.XXXXXX")
trap 'rm -rf "$out"' EXIT
CXX=${CXX:-clang++}
for t in image_chunks_start_test; do
  $CXX -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src" \
    "$root/runtime/tools/$t.cpp" -o "$out/$t-asan" "$@"
  "$out/$t-asan"
done
echo "test_imgheap: all ok"
