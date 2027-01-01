#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# padkit (input-lib) host tests. The same script in NativeU and the SWHD fork. No game data.
#   run.sh             build + run padkit_test, padkit_replay_test and the pop-up's own test (ASan + UBSan)
#   run.sh --tsan      the same under ThreadSanitizer (the library has no threads of its own; this proves the tests
#                      and headers are clean when a glue calls them from a pad thread)
#   run.sh --mutate    + the mutation check (mutate_padkit.py)
#   run.sh --sync DIR  compare this padkit copy with another repo's (DIR = its padkit directory)
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd); K=$(cd "$here/.." && pwd)
CXX=${CXX:-clang++}
if [ "${1:-}" = --sync ]; then
  diff -r -x '*.orig' "$K" "${2:?other padkit dir}" && echo "padkit: the two copies are identical"; exit $?
fi
SAN="-fsanitize=address,undefined -fno-sanitize-recover=undefined"
[ "${1:-}" = --tsan ] && SAN="-fsanitize=thread"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/padkit.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
FLAGS="-std=c++20 -O1 -g -Wall -Wextra -Werror $SAN"
$CXX $FLAGS "$here/padkit_test.cpp" -o "$tmp/padkit_test"
$CXX $FLAGS "$here/padkit_replay_test.cpp" -o "$tmp/padkit_replay_test"
"$tmp/padkit_test"
"$tmp/padkit_replay_test" "$here/replays"
[ "${1:-}" = --mutate ] || exit 0
python3 -I "$here/mutate_padkit.py" "$K" "$CXX"
