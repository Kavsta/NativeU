#!/bin/bash
# This Source Code Form is subject to the terms of the Mozilla Public
# License, v. 2.0. If a copy of the MPL was not distributed with this
# file, You can obtain one at https://mozilla.org/MPL/2.0/.
#
# Mutation check of runtime/tools/yexp_keys_test.cpp: each mutation below changes one rule of yexp/yexp_keys.h in a
# copy; the test must fail on every one (a mutant that passes = a rule the test does not pin). From the repo root:
#   bash runtime/tools/yexp_keys_mutate.sh
set -u
ROOT=$(cd "$(dirname "$0")/../.." && pwd); T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
mkdir -p "$T/runtime/src/yexp" "$T/runtime/tools"
cp "$ROOT/runtime/tools/yexp_keys_test.cpp" "$T/runtime/tools/"
H=$T/runtime/src/yexp/yexp_keys.h
run() { c++ -std=c++20 -w "$T/runtime/tools/yexp_keys_test.cpp" -o "$T/t" 2>/dev/null && "$T/t" >/dev/null; }
cp "$ROOT/runtime/src/yexp/yexp_keys.h" "$H"; run || { echo "the test fails on the unmutated header"; exit 2; }
killed=0; survived=0
while IFS='|' read -r name from to; do
  [ -z "$name" ] && continue
  cp "$ROOT/runtime/src/yexp/yexp_keys.h" "$H"
  python3 - "$H" "$from" "$to" <<'EOF' || { echo "SKIP $name (pattern not found)"; continue; }
import sys
p, a, b = sys.argv[1:]
s = open(p).read()
if a not in s: sys.exit(1)
open(p, 'w').write(s.replace(a, b, 1))
EOF
  if run; then echo "SURVIVED $name"; survived=$((survived+1)); else echo "killed   $name"; killed=$((killed+1)); fi
done <<'LIST'
need >= becomes >|now - since >= need|now - since > need
slack > becomes >=|now - last > slack|now - last >= slack
fires again while held|if (!fired && now - since >= need)|if (now - since >= need)
no let-go event|return was ? kNone : kLetGo;|return kNone;
let-go after firing reported|return was ? kNone : kLetGo;|return kLetGo;
mask any instead of all|if ((held & mask) == mask)|if (held & mask)
held() ignores fired|bool held() const { return down && !fired; }|bool held() const { return down; }
level30 turns 1 into 0|return level30 && asked == 0 ? 1u : asked;|return level30 && asked == 1 ? 0u : asked;
level30 ignored|return level30 && asked == 0 ? 1u : asked;|return asked;
mode 4 is 60|case 1: case 4: return 30;|case 1: return 30; case 4: return 60;
word written from any value at 30|if (at30 && now == w.shipped) return w.at30;|if (at30 && now != w.at30) return w.at30;
word never put back|if (!at30 && now == w.at30) return w.shipped;|if (false) return w.shipped;
scaled word ignores reload|if (written && now == written) return false;  // ours, still in place|if (written) return false;
scaled word not put back|            *out = shipped;|            *out = now;
scaled word keeps a stale shipped value|            shipped = now;|            if (!shipped) shipped = now;
shot: Minus not a veto|inline uint64_t shot_chord_input(uint64_t held, uint64_t minus) { return (held & minus) ? 0 : held; }|inline uint64_t shot_chord_input(uint64_t held, uint64_t minus) { return held; }
shot: Minus clears only itself|return (held & minus) ? 0 : held;|return held & ~minus;
shot: word 0 ignored|return !(word && word[0] == '0' && word[1] == '\0');|return true;
shot: word off by default|return !(word && word[0] == '0' && word[1] == '\0');|return word && !(word[0] == '0' && word[1] == '\0');
shot: prefix 0 turns off|word[0] == '0' && word[1] == '\0'|word[0] == '0'
shot: name without frame|"shot-%llu.png", frame|"shot-%llu.png", frame / 10
shot: user marker is idle|inline constexpr int kUserShot = -2;|inline constexpr int kUserShot = -1;
shot: route marker is idle|inline constexpr int kRouteShot = -3;|inline constexpr int kRouteShot = -1;
shot: route marker is the user's|inline constexpr int kRouteShot = -3;|inline constexpr int kRouteShot = -2;
shot: route name in a folder|"route-%llu.png", frame|"captures/%llu.png", frame
int count not rounded|                long long k = llround(double(n) * factor);|                long long k = (long long)(double(n) * factor);
int count may reach 0|                if (k < 1) k = 1;|                if (k < 0) k = 0;
int count not clamped|                if (k > 0x7FFFFFFF) k = 0x7FFFFFFF;|                if (false) k = 0x7FFFFFFF;
int negative count scaled|                if (n <= 0) return false;|                if (n == 0) return false;
int row scaled as a float|            if (integer) {|            if (false) {
rows: i suffix ignored|        if (*end == 'i') integer = true, ++end;|        if (*end == 'i') ++end;
rows: junk after factor kept|        if (*end != ',' && *end != '\0') break;|        while (*end && *end != ',') ++end;
rows: code addresses kept|        if (at >= 0x10000000ul && at <= 0xFFFFFFFCul|        if (at <= 0xFFFFFFFCul
rows: unaligned kept|&& !(at & 3) && factor > 0|&& factor > 0
rows: factor 8 kept|factor > 0 && factor < 8)|factor > 0 && factor <= 8)
rows: cap ignored|    for (const char* p = e; p && *p && n < cap;) {|    for (const char* p = e; p && *p && n < cap + 1;) {
gpu any MHz|        if (khz == (long long)s) return s;|        if (khz > 0) return uint32_t(khz);
gpu whole MHz only|    const long long khz = llround(mhz * 1000.0);|    const long long khz = (long long)mhz * 1000;
gpu trailing text ok|*end != '\0'|false
gpu above docked|inline constexpr uint32_t kGpuStepsKhz[] = {76800, 153600, 230400, 307200, 384000, 460800, 537600, 614400, 691200, 768000};|inline constexpr uint32_t kGpuStepsKhz[] = {76800, 153600, 230400, 307200, 384000, 460800, 537600, 614400, 691200, 768000, 844800};
cpu 1785 held|inline constexpr uint32_t kCpuStepsKhz[] = {1020000, 1224000, 1581000};|inline constexpr uint32_t kCpuStepsKhz[] = {1020000, 1224000, 1581000, 1785000};
cpu 1428 held|inline constexpr uint32_t kCpuStepsKhz[] = {1020000, 1224000, 1581000};|inline constexpr uint32_t kCpuStepsKhz[] = {1020000, 1224000, 1428000, 1581000};
cpu refuses 1020|inline constexpr uint32_t kCpuStepsKhz[] = {1020000, 1224000, 1581000};|inline constexpr uint32_t kCpuStepsKhz[] = {1224000, 1581000, 1581000};
LIST
echo "killed $killed, survived $survived"
[ $survived -eq 0 ]
