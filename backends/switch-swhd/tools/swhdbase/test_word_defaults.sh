#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (base/p6, p8) licence TBD by USER. Host test of package 6's (and 8's kYoshiP8) built-in word defaults (runtime/src/yexp/yexp_word_defaults.h)
# through the readers the build uses, plus its mutation check with --mutate (each mutant edits a temporary copy of the
# header; the test must fail for every one). ASan + UBSan, synthetic env, no game data.
#   tools/swhdbase/test_word_defaults.sh [--mutate]
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
R=$root/runtime/src
src="$R/yexp/yexp_word_defaults.h"
tmp=$(mktemp -d "${TMPDIR:-/tmp}/wdef.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
# the stream-out parser (yexp_so::parse_aot) is compiled once; the test file is rebuilt per mutant
${CXX:-clang++} -std=c++20 -O1 -g -w -ffp-contract=off -fsanitize=address,undefined -I"$R/yexp" -c \
  "$R/yexp/yexp_so_cpu.cpp" -o "$tmp/so_cpu.o"
${CXX:-clang++} -std=c++20 -O1 -g -w -fsanitize=address,undefined -I"$R/yexp" -c "$R/yexp/yexp_so_split.cpp" -o "$tmp/so_split.o"
${CXX:-clang++} -std=c++20 -O1 -g -w -fsanitize=address,undefined -I"$R/yexp" -c "$R/yexp/yexp_so_reuse.cpp" -o "$tmp/so_reuse.o"
${CXX:-clang++} -std=c++20 -O1 -g -w -fsanitize=address,undefined -I"$R/yexp" -c "$R/yexp/yexp_so_aot_stub.cpp" -o "$tmp/so_stub.o"
build() {  # $1 dir with yexp_word_defaults.h (searched first), $2 output; DEV=1: a YEXP_DEV_TOOLS=ON build
  ${CXX:-clang++} -DYEXP_DEV_TOOLS=${DEV:-0} -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" -I"$R/yexp" -I"$R/gfx/deko" \
    -I"$R/platform" "$here/test_word_defaults.cpp" "$tmp/so_cpu.o" "$tmp/so_split.o" "$tmp/so_reuse.o" "$tmp/so_stub.o" -o "$2"
}
build "$R/yexp" "$tmp/t"; "$tmp/t"
DEV=1 build "$R/yexp" "$tmp/td"; "$tmp/td"  # the development build's tables (+ the agent word)
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
while IFS='|' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1)); mkdir -p "$tmp/m"
  python3 -c 'import sys; a=[x.replace("\\n", "\n") for x in sys.argv]; s=open(a[1]).read(); assert s.count(a[2])==1, "STALE"; open(a[3],"w").write(s.replace(a[2], a[4]))' "$src" "$old" "$tmp/m/yexp_word_defaults.h" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1 \
     && DEV=1 build "$tmp/m" "$tmp/mtd" 2>/dev/null && "$tmp/mtd" >/dev/null 2>&1; then  # both builds' tables
    echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
rdv off|{"YEXP_RDV_FAST", "1"},|{"YEXP_RDV_FAST", "0"},
mp row gone|    {"YEXP_MP_QUIET", "1"},            // MP task queues notify only waiters, after the unlock|
aot verify|{"YEXP_SO_AOT", "1"},|{"YEXP_SO_AOT", "2"},
dynres floor 0.75|{"WWHD_DYNAMIC_RES", "0.6"},|{"WWHD_DYNAMIC_RES", "1"},
dynres off|{"WWHD_DYNAMIC_RES", "0.6"},|{"WWHD_DYNAMIC_RES", "0"},
steady row gone|    {"YEXP_DYNRES_STEADY", "1"},       // the steady controller (dynres_steady.h)|
core3 yes|{"YEXP_CORE3", "1"},|{"YEXP_CORE3", "yes"},
async copy off|{"WWHD_DK_ASYNC_COPY", "1"},       // the copy thread|{"WWHD_DK_ASYNC_COPY", "0"},       // the copy thread
async core 2|{"WWHD_DK_ASYNC_COPY_CORE", "3"},|{"WWHD_DK_ASYNC_COPY_CORE", "2"},
tex 128|{"YEXP_TEX_FIRST_N", "256"},|{"YEXP_TEX_FIRST_N", "128"},
reuse added|    {"YEXP_TEX_FIRST_N", "256"},|    {"YEXP_TEX_FIRST_N", "256"}, {"YEXP_SO_REUSE", "1"},
apply overwrites|        if (!get(table[i].key)) {|        if (true) {|
apply never sets|            set(table[i].key, table[i].value);|            (void)set;
apply not counted|            k++;|            (void)0;
exact one any 1x|inline bool exact_one(const char* e) { return e && e[0] == '1' && e[1] == 0; }|inline bool exact_one(const char* e) { return e && e[0] == '1'; }
dynres on at 0|return !(e && *e && atof(e) <= 0.0);|return !(e && *e && atof(e) < 0.0);
dynres lo takes 1|return v > 0 && v < 1.0 ? std::clamp|return v > 0 && v <= 1.0 ? std::clamp
dynres lo clamp 0.4|std::clamp(float(v), 0.5f, 1.0f)|std::clamp(float(v), 0.4f, 1.0f)
async fallback ignored|return e && *e ? atoi(e) != 0 : fallback;|return e && *e ? atoi(e) != 0 : false;
async value ignored|return e && *e ? atoi(e) != 0 : fallback;|return e && *e ? true : fallback;
async core no clamp|std::clamp(atoi(e), 0, coreAllowed ? 3 : 2)|std::clamp(atoi(e), 0, 3)
async core unset 3|: core3InUse ? 3 : 0;|: 3;
async core empty as value|return e && *e ? std::clamp|return e ? std::clamp
core3 gate ignored|        if (core3_usable()) k += apply(kYoshiP6Core3|        if (true) k += apply(kYoshiP6Core3
core3 pair never|        if (core3_usable()) k += apply(kYoshiP6Core3|        if (false) k += apply(kYoshiP6Core3
common before yoshi|    if (yoshi) {\n        k += apply(kYoshiP6,|    k += apply(common, N, get, set, on_set);\n    if (yoshi) {\n        k += apply(kYoshiP6,
yoshi ignored|    if (yoshi) {\n        k += apply(kYoshiP6,|    if (true) {\n        k += apply(kYoshiP6,
common skipped|    return k + apply(common, N, get, set, on_set);|    return k;
core3 asked before words|        k += apply(kYoshiP6, sizeof kYoshiP6 / sizeof kYoshiP6[0], get, set, on_set);\n        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);\n        if (core3_usable())|        const bool c3 = core3_usable();\n        k += apply(kYoshiP6, sizeof kYoshiP6 / sizeof kYoshiP6[0], get, set, on_set);\n        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);\n        if (c3)
marker|"word defaults p8"|"word defaults"
p8 whole off|{"YEXP_SO_WHOLE", "1"},|{"YEXP_SO_WHOLE", "0"},
p8 whole verify|{"YEXP_SO_WHOLE", "1"},|{"YEXP_SO_WHOLE", "2"},
p8 join row gone|    {"YEXP_JOIN_FAST", "1"},           // OSIsThreadSuspended without the thread's lock|
p8 spin 100|{"YEXP_MUTEX_SPIN_US", "50"},|{"YEXP_MUTEX_SPIN_US", "100"},
p8 table never applied|        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);\n|
p8 idx keep added|    {"YEXP_MUTEX_SPIN_US", "50"},|    {"YEXP_MUTEX_SPIN_US", "50"}, {"YEXP_IDX_KEEP", "1"},
spin no cap|uint64_t(std::min<long>(us, 2000)) * 1000|uint64_t(us) * 1000
spin negative on|return us <= 0 ? 0 :|return us == 0 ? 0 :
spin us not scaled|uint64_t(std::min<long>(us, 2000)) * 1000;|uint64_t(std::min<long>(us, 2000));
async pair into main table|    {"YEXP_TEX_FIRST_N", "256"},       // full|    {"WWHD_DK_ASYNC_COPY", "1"}, {"YEXP_TEX_FIRST_N", "256"},       // full
pmcs tv off|{"PMCS_TV", "1"},|{"PMCS_TV", "0"},
pmcs skip tv on|{"WWHD_DK_SKIP_TV", "0"},|{"WWHD_DK_SKIP_TV", "1"},
pmcs replicate gone|    {"YEXP_SINGLE_CHANNEL_REPLICATE", "1"},  // R8 / L8 views replicate their channel (surfaces.cpp)|
pmcs per use gone|    {"YEXP_TEX_PER_USE", "1"},               // texture check schedule per use + intermittent probe (tex_check.h)|
pmcs hud depth off|{kHudDepthWord, "1"},|{kHudDepthWord, "0"},
pmcs fresh gone|    {"YEXP_REMOTE_FRESH", "1"},              // a remote run returns through a fresh process (yexp_fresh.h)|
pmcs table never|    if (title == Title::pmcs) k += apply(kPmcs|    if (false) k += apply(kPmcs
pmcs table for yoshi|    if (title == Title::pmcs) k += apply(kPmcs|    if (title != Title::other) k += apply(kPmcs
pmcs speed word|    {kHudDepthWord, "1"},|    {kHudDepthWord, "1"}, {"YEXP_RDV_FAST", "1"},
bool form maps wrong|yoshi ? Title::yoshi : Title::other|yoshi ? Title::yoshi : Title::pmcs
hud depth name|"YEXP_HUD_DEPTH";|"YEXP_HUD_DEPT";
pmcs marker|"word defaults pmcs-s1"|"word defaults pmcs"
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
