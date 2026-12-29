#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Mutants of runtime/src/yexp/yexp_so_diag.h: each must make runtime/tools/yexp_so_diag_test.cpp fail.
#   runtime/tools/yexp_so_diag_mutants.sh [workdir]     (run from the repository root)
set -u
W=${1:-$(mktemp -d)}; mkdir -p "$W/m"; H=runtime/src/yexp/yexp_so_diag.h; T=runtime/tools/yexp_so_diag_test.cpp
[ -f "$H" ] || { echo "run from the repository root"; exit 2; }
c++ -std=c++17 -I runtime/src/yexp "$T" -o "$W/ok" && "$W/ok" >/dev/null || { echo "the test fails unmutated"; exit 3; }
mutants=(
  's/if (addr < hi\[i\] \&\& end > lo\[i\]) return i;/if (addr <= hi[i] \&\& end > lo[i]) return i;/'   # end inclusive
  's/if (addr < hi\[i\] \&\& end > lo\[i\]) return i;/if (addr < hi[i] \&\& end >= lo[i]) return i;/'   # start - 1 hits
  's/if (!bytes) return -1;/if (false) return -1;/'                                                     # empty read hits
  's/if (lo\[i\] <= b \&\& a <= hi\[i\]) {/if (lo[i] < b \&\& a < hi[i]) {/'                              # touching not merged
  's/if (base >= lo\[i\] \&\& end <= hi\[i\]) {/if (false) {/'                                         # inside counted as new
  's/if (age\[i\] < age\[slot\]) slot = i;/if (age[i] > age[slot]) slot = i;/'                          # evicts the newest
  's/base = baseReg << 8;/base = baseReg;/'                                                             # base not scaled
  's/bytes = sizeReg << 2;/bytes = sizeReg;/'                                                           # size not scaled
  's/if (!((enMask >> i) \& 1) || !baseReg || !sizeReg) return false;/if (!baseReg || !sizeReg) return false;/'  # mask ignored
  's/const uint32_t end = end64 > 0xFFFFFFFFull ? 0xFFFFFFFFu : uint32_t(end64);/const uint32_t end = uint32_t(end64);/'  # wraps
  's/m.hide = !strcmp(diag, "hide");/m.hide = true;/'                                                   # 1 hides
  's/if (b >= a) m.hideFrom = a, m.hideTo = b;/m.hideFrom = a, m.hideTo = b;/'                         # backwards window kept
  's/frame >= m.hideFrom \&\& frame <= m.hideTo/frame > m.hideFrom \&\& frame <= m.hideTo/'              # first frame missed
  's/if (!diag || !\*diag || !strcmp(diag, "0")) return m;/if (!diag) return m;/'                      # "0" turns it on
)
caught=0; total=0
for i in "${!mutants[@]}"; do
  e=${mutants[$i]}
  total=$((total+1)); mkdir -p "$W/m/$i"; sed "$e" "$H" > "$W/m/$i/yexp_so_diag.h"
  if cmp -s "$H" "$W/m/$i/yexp_so_diag.h"; then echo "mutant $i: pattern did not apply: $e"; continue; fi
  if c++ -std=c++17 -I "$W/m/$i" "$T" -o "$W/m/$i/t" 2>/dev/null && "$W/m/$i/t" >/dev/null 2>&1; then
    echo "mutant $i SURVIVED: $e"
  else caught=$((caught+1)); fi
done
echo "mutants caught $caught of $total"
[ $caught = $total ]
