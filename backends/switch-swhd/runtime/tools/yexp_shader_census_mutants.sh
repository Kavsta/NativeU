#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Mutants of runtime/src/gfx/deko/shader_census.h: each must make runtime/tools/yexp_shader_census_test.cpp fail.
#   runtime/tools/yexp_shader_census_mutants.sh [workdir]     (run from the repository root)
set -u
W=${1:-$(mktemp -d)}; mkdir -p "$W/m"; H=runtime/src/gfx/deko/shader_census.h; T=runtime/tools/yexp_shader_census_test.cpp
[ -f "$H" ] || { echo "run from the repository root"; exit 2; }
c++ -std=c++20 "$T" -o "$W/ok" && "$W/ok" >/dev/null || { echo "the test fails unmutated"; exit 3; }
mutants=(
  's/if (v == 1) return 600;/if (v == 1) return 240;/'                                   # 1 = every 600th
  's/if (v < kMinPeriod) return kMinPeriod;/if (v < 2) return kMinPeriod;/'              # small periods kept
  's/return v > 100000 ? 100000u : uint32_t(v);/return uint32_t(v);/'                    # no cap
  's/if (end == e || \*end) return 0;/if (end == e) return 0;/'                         # trailing junk accepted
  's/if (end == e || \*end || v == 0) return 8;/if (end == e || *end) return 8;/'        # MAX=0 kept
  's/return v > 1000 ? 1000u : uint32_t(v);/return uint32_t(v);/'                        # MAX not capped
  's/return period \&\& frame \&\& frame % period == 0 \&\& taken < maxFrames;/return period \&\& frame % period == 0 \&\& taken < maxFrames;/'  # frame 0
  's/frame % period == 0 \&\& taken < maxFrames;/frame % period == 0 \&\& taken <= maxFrames;/'   # one frame too many
  's/if (!t0 || !t1 || t1 < t0 || c1 < c0) return -1;/if (!t1 || t1 < t0 || c1 < c0) return -1;/'  # before unwritten
  # (dropping !t1 is equivalent: with t0 written, t1 = 0 is also t1 < t0)
  's/if (!t0 || !t1 || t1 < t0 || c1 < c0) return -1;/if (!t0 || !t1 || t1 <= t0 || c1 < c0) return -1;/'  # equal times refused
  's/if (!t0 || !t1 || t1 < t0 || c1 < c0) return -1;/if (!t0 || !t1 || t1 < t0) return -1;/'     # counter backwards
  's/memcpy(\&c1, after, 8);/memcpy(\&c1, after + 8, 8);/'                                 # wrong field
  's/d.depthTest ? 1 : 0/1/'                                                              # z always 1
  's/if (samples_between(before, after) < 0) return -1;/if (false) return -1;/'            # unwritten ticks printed
  's/memcpy(\&t1, after + 8, 8);/memcpy(\&t1, after, 8);/'                                 # ticks from the counter
  's/constexpr uint32_t kMaxDraws = 2048;/constexpr uint32_t kMaxDraws = 4096;/'           # memory size changes
)
caught=0; total=0
for i in "${!mutants[@]}"; do
  e=${mutants[$i]}; total=$((total+1)); D="$W/m/$i/runtime"
  mkdir -p "$D/src/gfx/deko" "$D/tools"; sed "$e" "$H" > "$D/src/gfx/deko/shader_census.h"; cp "$T" "$D/tools/"
  if cmp -s "$H" "$D/src/gfx/deko/shader_census.h"; then echo "mutant $i: pattern did not apply: $e"; continue; fi
  if c++ -std=c++20 "$D/tools/yexp_shader_census_test.cpp" -o "$D/t" 2>/dev/null && "$D/t" >/dev/null 2>&1; then
    echo "mutant $i SURVIVED: $e"
  else caught=$((caught+1)); fi
done
echo "mutants caught $caught of $total"
[ $caught = $total ]
