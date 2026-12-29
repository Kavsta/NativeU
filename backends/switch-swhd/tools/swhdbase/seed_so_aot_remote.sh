#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Runs ON the build host after a sync (build_remote.sh / build_full_remote.sh): seeds the slot's
# local/so_aot/so_aot_kernels.cpp (gitignored, game-derived: compiled-ahead stream-out kernels, YEXP_SO_AOT) from the one
# host copy $SWHD_RDIR/shared/so_aot/so_aot_kernels.cpp (generator version 2; gen<N>/ for a later one). Copied only when different (an unchanged file keeps its
# mtime: no rebuild). Without the shared copy the slot links the empty table (a loud line here; the package's
# so_aot_kernels=0 then makes pkg_env_check.py refuse YEXP_SO_AOT envs).
#   seed_so_aot_remote.sh <slot>   (SWHD_RDIR: the host work folder, relative to home or absolute; default swhd-yoshi)
set -euo pipefail
SLOT=${1:?slot}
[[ "$SLOT" =~ ^[a-z0-9_-]+$ ]] || { echo "bad slot"; exit 2; }
Y=${SWHD_RDIR:-swhd-yoshi}; case $Y in /*) ;; *) Y=$HOME/$Y;; esac
S=$Y/shared/so_aot/so_aot_kernels.cpp; D=$Y/$SLOT/src/local/so_aot
# (base/p7) the kernels of the slot's generator version (kernel_hash's first word in yexp_so_cpu.cpp): version 2 (packages
# up to 6) = the file above; a later one = shared/so_aot/gen<N>/ (a file of another version never attaches: its hashes differ)
GEN=$(grep -oE '\{[0-9]+u /\* layout of this list \+ generator version' "$Y/$SLOT/src/runtime/src/yexp/yexp_so_cpu.cpp" | grep -oE '[0-9]+' | head -1 || true)
[ -n "$GEN" ] && [ "$GEN" -gt 2 ] && S=$Y/shared/so_aot/gen$GEN/so_aot_kernels.cpp
echo "so_aot: generator version ${GEN:-?}: $S"
if [ ! -f "$S" ]; then
  # (base/p7 review) a generator above 2 has no older kernels to fall back on, and YEXP_SO_AOT=1 is a built-in default:
  # refuse instead of building a package that silently runs without compiled-ahead kernels
  [ -n "$GEN" ] && [ "$GEN" -gt 2 ] && { echo "so_aot: ERROR no $S for generator $GEN (seed it first)"; exit 1; }
  echo "so_aot: WARNING no $S: slot $SLOT links the EMPTY kernel table"; exit 0; fi
mkdir -p "$D"
if cmp -s "$S" "$D/so_aot_kernels.cpp"; then echo "so_aot: $SLOT has the shared kernels (unchanged)"
else cp "$S" "$D/so_aot_kernels.cpp"
  # CMakeLists.txt picks the file at configure time (if(EXISTS)): a configured build folder must configure again
  touch "$Y/$SLOT/src/CMakeLists.txt"; echo "so_aot: seeded $SLOT from shared ($(shasum -a 256 "$S" | cut -c1-16))"; fi
