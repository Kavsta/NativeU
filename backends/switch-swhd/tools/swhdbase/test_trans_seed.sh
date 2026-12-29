#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p8) licence TBD by USER. Host tests of runtime/src/gfx/deko/trans_seed.h (YEXP_DK_TRANS_SEED), synthetic files.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/transseed.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src/gfx/deko" \
  "$here/test_trans_seed.cpp" -o "$tmp/t"
"$tmp/t" "$tmp"
