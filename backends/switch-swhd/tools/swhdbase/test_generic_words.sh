#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (base/generic) Host test of the generic word set: the checked-in generated files are current (generic_gen.py --check)
# and the compiled tables match the .tsv files (test_generic_words.cpp, ASan + UBSan).
#   tools/swhdbase/test_generic_words.sh
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
R=$here/../../runtime/src
tmp=$(mktemp -d "${TMPDIR:-/tmp}/gwords.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
python3 -B "$here/generic/generic_gen.py" --check
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -DYEXP_DEV_TOOLS=1 -I"$R" -I"$R/yexp" \
  -I"$R/gfx/deko" "$here/test_generic_words.cpp" -o "$tmp/t"  # the development build (YEXP_DEV_TOOLS=ON)
"$tmp/t" "$here/generic"
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -DYEXP_DEV_TOOLS=0 -DYEXP_RELEASE=1 -I"$R" -I"$R/yexp" \
  -I"$R/gfx/deko" "$here/test_generic_words.cpp" -o "$tmp/r"
"$tmp/r" "$here/generic"  # the player build (YEXP_DEV_TOOLS=OFF = YEXP_RELEASE): no diagnostic word on
