#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p9audio) licence TBD by USER. Host tests of runtime/src/audio_health.h (YEXP_AUDIO_PRIO, YEXP_AUDOUT_DRAIN,
# YEXP_AX_ELASTIC, the [yexp] audio counters), synthetic data.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/audiohealth.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root/runtime/src" \
  "$here/test_audio_health.cpp" -o "$tmp/t"
"$tmp/t"
