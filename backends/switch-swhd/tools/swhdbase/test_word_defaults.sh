#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (base/p6, p8, feat-yoshifeat, best1230) MPL-2.0. Host test of package 6's (and 8's kYoshiP8, shared2 kYoshiS2, kYoshiF1, best1230 kYoshiB1, post1231 kYoshiC1, best1231 kYoshiD1, best0101 kYoshiE1) built-in word defaults (runtime/src/yexp/yexp_word_defaults.h)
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
  # (shared2) DEV=0 = the player build: CMake defines YEXP_RELEASE=1 with YEXP_DEV_TOOLS=0
  ${CXX:-clang++} -DYEXP_DEV_TOOLS=${DEV:-0} $([ "${DEV:-0}" = 1 ] || echo -DYEXP_RELEASE=1) -std=c++20 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -I"$1" -I"$R/yexp" -I"$R/gfx/deko" \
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
dynres floor 0.75|{"WWHD_DYNAMIC_RES", "0.55"},|{"WWHD_DYNAMIC_RES", "1"},
dynres off|{"WWHD_DYNAMIC_RES", "0.55"},|{"WWHD_DYNAMIC_RES", "0"},
dynres floor 0.6 (pre 12-31)|{"WWHD_DYNAMIC_RES", "0.55"},|{"WWHD_DYNAMIC_RES", "0.6"},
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
core3 asked before words|        k += apply(kYoshiP6, sizeof kYoshiP6 / sizeof kYoshiP6[0], get, set, on_set);\n        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);\n        k += apply(kYoshiS2, sizeof kYoshiS2 / sizeof kYoshiS2[0], get, set, on_set);\n        k += apply(kYoshiF1, sizeof kYoshiF1 / sizeof kYoshiF1[0], get, set, on_set);\n        k += apply(kYoshiB1, sizeof kYoshiB1 / sizeof kYoshiB1[0], get, set, on_set);\n        k += apply(kYoshiC1, sizeof kYoshiC1 / sizeof kYoshiC1[0], get, set, on_set);\n        k += apply(kYoshiD1, sizeof kYoshiD1 / sizeof kYoshiD1[0], get, set, on_set);\n        k += apply(kYoshiE1, sizeof kYoshiE1 / sizeof kYoshiE1[0], get, set, on_set);\n        if (core3_usable())|        const bool c3 = core3_usable();\n        k += apply(kYoshiP6, sizeof kYoshiP6 / sizeof kYoshiP6[0], get, set, on_set);\n        k += apply(kYoshiP8, sizeof kYoshiP8 / sizeof kYoshiP8[0], get, set, on_set);\n        k += apply(kYoshiS2, sizeof kYoshiS2 / sizeof kYoshiS2[0], get, set, on_set);\n        k += apply(kYoshiF1, sizeof kYoshiF1 / sizeof kYoshiF1[0], get, set, on_set);\n        k += apply(kYoshiB1, sizeof kYoshiB1 / sizeof kYoshiB1[0], get, set, on_set);\n        k += apply(kYoshiC1, sizeof kYoshiC1 / sizeof kYoshiC1[0], get, set, on_set);\n        k += apply(kYoshiD1, sizeof kYoshiD1 / sizeof kYoshiD1[0], get, set, on_set);\n        k += apply(kYoshiE1, sizeof kYoshiE1 / sizeof kYoshiE1[0], get, set, on_set);\n        if (c3)
marker|"word defaults p8 s2 f1 b1 c1 d1 e1"|"word defaults p8 f1 b1 c1 d1 e1"
s2 depth off|{"WWHD_DK_DEPTH_COMPRESSION", "1"},|{"WWHD_DK_DEPTH_COMPRESSION", "0"},
s2 depth row gone|    {"WWHD_DK_DEPTH_COMPRESSION", "1"},  // depth render targets with HwCompression (surfaces.cpp depth_compression)|
s2 table never applied|        k += apply(kYoshiS2, sizeof kYoshiS2 / sizeof kYoshiS2[0], get, set, on_set);\n|
s2 table for pmcs|    if (title == Title::pmcs) k += apply(kPmcs|    if (title == Title::pmcs) k += apply(kYoshiS2, 1, get, set, on_set) + apply(kPmcs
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
pmcs table never|    if (title == Title::pmcs) k += apply(kPmcs|    if (false) k += apply(kPmcs
pmcs table for yoshi|    if (title == Title::pmcs) k += apply(kPmcs|    if (title != Title::other) k += apply(kPmcs
pmcs spec off|{"YEXP_SHADER_SPEC", "1"},|{"YEXP_SHADER_SPEC", "0"},
pmcs spec gone|    {"YEXP_SHADER_SPEC", "1"},\n|
pmcs speed word|    {kHudDepthWord, "1"},|    {kHudDepthWord, "1"}, {"YEXP_RDV_FAST", "1"},
generic never applied|    k += apply_generic(title, get, set, on_set);\n|
generic yoshi gets other|               apply(kGenericDevYoshi, kGenericDevYoshiCount|               apply(kGenericDevOther, kGenericDevOtherCount
generic pmcs gets yoshi|               apply(kGenericDevPmcs, kGenericDevPmcsCount|               apply(kGenericDevYoshi, kGenericDevYoshiCount
generic other empty|    return apply(kGenericOther, kGenericOtherCount, get, set, on_set) +\n|    return 0 *\n
dev rows never|apply(kGenericDevYoshi, kGenericDevYoshiCount, get, set, on_set);|0;
bool form maps wrong|yoshi ? Title::yoshi : Title::other|yoshi ? Title::yoshi : Title::pmcs
hud depth name|"YEXP_HUD_DEPTH";|"YEXP_HUD_DEPT";
pmcs marker|"word defaults pmcs-s3"|"word defaults pmcs-s2"
pmcs pointer off|{"YEXP_PAD_POINTER", "auto"},|{"YEXP_PAD_POINTER", "off"},
pmcs pointer on|{"YEXP_PAD_POINTER", "auto"},|{"YEXP_PAD_POINTER", "on"},
pmcs pointer shares popup|{"YEXP_PAD_POINTER", "auto"},|{"YEXP_PAD_POINTER", "auto,click=StickR"},
pmcs pointer bad|{"YEXP_PAD_POINTER", "auto"},|{"YEXP_PAD_POINTER", "automatic"},
pmcs pointer row gone|    {"YEXP_PAD_POINTER", "auto"},\n|
pmcs popup off|{"YEXP_PAD_POPUP", "StickR:2000"},|{"YEXP_PAD_POPUP", "0"},
pmcs popup x|{"YEXP_PAD_POPUP", "StickR:2000"},|{"YEXP_PAD_POPUP", "X:2000"},
pmcs vpad touch off|{"YEXP_VPAD_TOUCH", "1"},           //|{"YEXP_VPAD_TOUCH", "0"},           //
pmcs popup row gone|    {"YEXP_PAD_POPUP", "StickR:2000"},  // hold the right stick click 2 s: the GamePad panel pops up and back\n|
f1 so off|{"YEXP_SO_CPU", "1"},|{"YEXP_SO_CPU", "0"},
f1 so verify|{"YEXP_SO_CPU", "1"},|{"YEXP_SO_CPU", "2"},
f1 so row gone|    {"YEXP_SO_CPU", "1"},              // stream-out|    // stream-out
f1 strict all|{"YEXP_STRICT_MUL", "vs"},|{"YEXP_STRICT_MUL", "1"},
f1 strict ps|{"YEXP_STRICT_MUL", "vs"},|{"YEXP_STRICT_MUL", "ps"},
f1 strict row gone|    {"YEXP_STRICT_MUL", "vs"},         // Latte|    // Latte
f1 table never applied|        k += apply(kYoshiF1, sizeof kYoshiF1 / sizeof kYoshiF1[0], get, set, on_set);\n|
b1 heapidx off|{"YEXP_HEAPIDX", "1"},|{"YEXP_HEAPIDX", "0"},
b1 alloc row gone|    {"YEXP_HEAPIDX_ALLOC", "1"},       // allocs from the index (needs YEXP_HEAPIDX=1 and package heapidx=2)|
b1 alloc verify|{"YEXP_HEAPIDX_ALLOC", "1"},|{"YEXP_HEAPIDX_ALLOC", "2"},
b1 mutex off|{"YEXP_MUTEX_FAST", "1"},|{"YEXP_MUTEX_FAST", "0"},
b1 mutex yes|{"YEXP_MUTEX_FAST", "1"},|{"YEXP_MUTEX_FAST", "yes"},
b1 gs off|{"YEXP_GS", "1"},|{"YEXP_GS", "0"},
b1 gs row gone|    {"YEXP_GS", "1"},                  // GX2 geometry shaders on deko3d (yexp_gs.h); =0: GS draws skipped as before|
b1 verify added|    {"YEXP_GS", "1"},|    {"YEXP_GS", "1"}, {"YEXP_HEAPIDX_VERIFY", "1"},
b1 table never applied|        k += apply(kYoshiB1, sizeof kYoshiB1 / sizeof kYoshiB1[0], get, set, on_set);\n|
b1 table for pmcs|    if (title == Title::pmcs) k += apply(kPmcs|    if (title == Title::pmcs) k += apply(kYoshiB1, 4, get, set, on_set) + apply(kPmcs
b1 marker|"word defaults p8 s2 f1 b1 c1 d1 e1"|"word defaults p8 s2 f1 c1 d1 e1"
c1 mirror off|{"YEXP_PAD_MIRROR", "1"},|{"YEXP_PAD_MIRROR", "0"},
c1 mirror row gone|    {"YEXP_PAD_MIRROR", "1"},          // the GamePad|    // the GamePad
c1 plain off|{"YEXP_PRESENT_PLAIN", "1"},|{"YEXP_PRESENT_PLAIN", "0"},
c1 plain yes|{"YEXP_PRESENT_PLAIN", "1"},|{"YEXP_PRESENT_PLAIN", "yes"},
c1 table never applied|        k += apply(kYoshiC1, sizeof kYoshiC1 / sizeof kYoshiC1[0], get, set, on_set);\n|
c1 table for pmcs|    if (title == Title::pmcs) k += apply(kPmcs|    if (title == Title::pmcs) k += apply(kYoshiC1, 2, get, set, on_set) + apply(kPmcs
c1 marker|"word defaults p8 s2 f1 b1 c1 d1 e1"|"word defaults p8 s2 f1 b1 d1 e1"
f1 table for pmcs|    if (title == Title::pmcs) k += apply(kPmcs|    if (title == Title::pmcs) k += apply(kYoshiF1, 2, get, set, on_set) + apply(kPmcs
f1 marker|"word defaults p8 s2 f1 b1 c1 d1 e1"|"word defaults p8 s2 b1 c1 d1 e1"
d1 thick off|{"WWHD_DK_FAST_DETILE_THICK", "1"},|{"WWHD_DK_FAST_DETILE_THICK", "0"},
d1 thick yes|{"WWHD_DK_FAST_DETILE_THICK", "1"},|{"WWHD_DK_FAST_DETILE_THICK", "yes"},
d1 thick row gone|    {"WWHD_DK_FAST_DETILE_THICK", "1"},  // no element|    // no element
d1 table never applied|        k += apply(kYoshiD1, sizeof kYoshiD1 / sizeof kYoshiD1[0], get, set, on_set);\n|
d1 table for pmcs|    if (title == Title::pmcs) k += apply(kPmcs|    if (title == Title::pmcs) k += apply(kYoshiD1, 1, get, set, on_set) + apply(kPmcs
d1 marker|"word defaults p8 s2 f1 b1 c1 d1 e1"|"word defaults p8 s2 f1 b1 c1 e1"
e1 lean off|{"YEXP_MUTEX_LEAN", "1"},|{"YEXP_MUTEX_LEAN", "0"},
e1 lean yes|{"YEXP_MUTEX_LEAN", "1"},|{"YEXP_MUTEX_LEAN", "yes"},
e1 lean row gone|    {"YEXP_MUTEX_LEAN", "1"},              // word mutex|    // word mutex
e1 chunks 3|{"WWHD_DK_IMAGE_CHUNKS_START", "4"},|{"WWHD_DK_IMAGE_CHUNKS_START", "3"},
e1 chunks 8|{"WWHD_DK_IMAGE_CHUNKS_START", "4"},|{"WWHD_DK_IMAGE_CHUNKS_START", "8"},
e1 chunks off|{"WWHD_DK_IMAGE_CHUNKS_START", "4"},|{"WWHD_DK_IMAGE_CHUNKS_START", "0"},
e1 chunks row gone|    {"WWHD_DK_IMAGE_CHUNKS_START", "4"},   // the image|    // the image
e1 fast dropped from b1|    {"YEXP_MUTEX_FAST", "1"},|    {"YEXP_MUTEX_SPIN_US", "1"},
e1 table never applied|        k += apply(kYoshiE1, sizeof kYoshiE1 / sizeof kYoshiE1[0], get, set, on_set);\n|
e1 table for pmcs|    if (title == Title::pmcs) k += apply(kPmcs|    if (title == Title::pmcs) k += apply(kYoshiE1, 2, get, set, on_set) + apply(kPmcs
e1 table for other|    return k + apply(common, N, get, set, on_set);|    if (title == Title::other) k += apply(kYoshiE1, 2, get, set, on_set);\n    return k + apply(common, N, get, set, on_set);
e1 marker|"word defaults p8 s2 f1 b1 c1 d1 e1"|"word defaults p8 s2 f1 b1 c1 d1"
M
echo "$killed of $total mutations killed"; [ $killed = $total ]
