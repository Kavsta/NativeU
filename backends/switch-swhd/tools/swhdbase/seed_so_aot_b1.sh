#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Runs ON b1 after a sync (build_b1.sh / build_full_b1.sh): seeds the slot's
# local/so_aot/so_aot_kernels.cpp (gitignored, game-derived: compiled-ahead stream-out kernels, YEXP_SO_AOT) from the one
# b1 copy ~/fast/swhd-yoshi/shared/so_aot/so_aot_kernels.cpp. Copied only when different (an unchanged file keeps its
# mtime: no rebuild). Without the shared copy the slot links the empty table (a loud line here; the package's
# so_aot_kernels=0 then makes pkg_env_check.py refuse YEXP_SO_AOT envs).
#   seed_so_aot_b1.sh <slot>
set -euo pipefail
SLOT=${1:?slot}
[[ "$SLOT" =~ ^[a-z0-9_-]+$ ]] || { echo "bad slot"; exit 2; }
S=$HOME/fast/swhd-yoshi/shared/so_aot/so_aot_kernels.cpp; D=$HOME/fast/swhd-yoshi/$SLOT/src/local/so_aot
if [ ! -f "$S" ]; then echo "so_aot: WARNING no $S: slot $SLOT links the EMPTY kernel table"; exit 0; fi
mkdir -p "$D"
if cmp -s "$S" "$D/so_aot_kernels.cpp"; then echo "so_aot: $SLOT has the shared kernels (unchanged)"
else cp "$S" "$D/so_aot_kernels.cpp"
  # CMakeLists.txt picks the file at configure time (if(EXISTS)): a configured build folder must configure again
  touch "$HOME/fast/swhd-yoshi/$SLOT/src/CMakeLists.txt"; echo "so_aot: seeded $SLOT from shared ($(shasum -a 256 "$S" | cut -c1-16))"; fi
