#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Build this repo (the Yoshi Switch base) on a remote build host over ssh.
#
# Configuration (environment):
#   SWHD_HOST   ssh destination of the build host (required)
#   SWHD_SSH    ssh command for ssh and rsync -e (default: ssh)
#   SWHD_RDIR   work folder on the host, relative to its home or absolute (default: swhd-yoshi)
#   SWHD_DATA   local data folder for the package step (default: <repo>/../swhd-data); never inside a repository:
#                 $SWHD_DATA/hwlogs       console runs' exports (runs_yexp-*/yexp-glsl*.txt, yexp-manifest.txt, yexp.log)
#                 $SWHD_DATA/corpus/cemu  a Cemu shader/pipeline list of your own
#                 $SWHD_DATA/yexp-pkg     packages copied back (KEEP: names never pruned)
#   SWHD_REFS   colon-separated local files/folders (arm/env files) whose package names are protected from pruning
#
# Recipe:
#   compiler   devkitA64 GCC (the host's $DEVKITPRO), CMake + Ninja, Switch.cmake toolchain
#   flags      CMAKE_BUILD_TYPE=Release (-O3 from the top-level CMakeLists), runtime -w -fno-strict-aliasing,
#              yexp_so_cpu.cpp -ffp-contract=off; no LTO
#   PGO        no (see SCBL_PGO and remote_full_build.sh)
#   game code  the host's shared generated libgamecode.a, built by its own $SWHD_RDIR/build.sh <slot> <kind>
#              (not part of this repository; remote_full_build.sh is the self-contained alternative);
#              runtime/include/*.h must match it
#   home       -DYEXP_HOME=sdmc:/switch/<folder> (default sdmc:/switch/yexp)
#   host build  -DSCBL_RENDERER=null: headless macOS binary for route runs (no picture)
# Steps: rsync this tree (no .git, no build dirs) to $SWHD_RDIR/<slot>/src, then run the host's
# $SWHD_RDIR/build.sh <slot> <kind> (one build at a time: its lock; refuses < 16 GB free).
#
# Usage:  tools/swhdbase/build_remote.sh [switch|host] [slot] [--no-pack|--pack-only]
#   --pack-only: sync + package, no build (e.g. after a full build: YEXP_PKG_BUILD=<name> packages <slot>/build-<name>/scbl.nro,
#   default switch; the full build must be of the same synced tree = the same stamp)
# Compiled-ahead stream-out kernels (YEXP_SO_AOT): local/ (gitignored, game-derived) is never synced or deleted on the
# host; every sync seeds <slot>/src/local/so_aot/so_aot_kernels.cpp from the host's $SWHD_RDIR/shared/so_aot/
# (tools/swhdbase/seed_so_aot_remote.sh; a slot without it links the empty table). The package records
# so_aot_kernels=<n> (nm of the package NRO's ELF) in PACKAGE.txt + PKGMETA; pkg_env_check.py refuses an env with
# YEXP_SO_AOT on a package with 0.
#   slot defaults to "base". Output: $SWHD_RDIR/<slot>/build-<kind>/scbl(.nro) on the host.
#
# Package (Switch builds, default ON; --no-pack skips it): the NRO and its shader pack as one folder.
#   stamp      git short hash of this tree, "+d<8 hex>" with uncommitted changes; written into
#              runtime/src/yexp/yexp_build_stamp.inc (gitignored) before the sync, so the NRO carries it
#   corpus     console exports under $SWHD_DATA/hwlogs are pushed to $SWHD_RDIR/corpus/inbox/hw/, the Cemu list
#              from $SWHD_DATA/corpus/cemu/; the host's own rig runs are read in place (tools/swhdbase/pack_remote.sh)
#   pack       tools/swhdbase/yexp_pack.py on the host with the host dksh_cache of the same tree (incremental: only new
#              GLSL hashes or another uam compile); YEXP_PACK_BUDGET_MIB (default 112) of shader code;
#              YEXP_PACK_STRICT_MUL (default vs; all = selects in every PS, GPU cost) = the YEXP_STRICT_MUL the sources
#              are translated with: the run env must set the same (the NRO logs a loud [yexp-pack] mismatch otherwise)
#   gates      coverage.txt + manifest.json "coverage" in the package (programs of the Cemu cache and the console
#              manifests with a variant in the pack); check_live.py LOG... = FAIL on any live compile of a run
#   output     host $SWHD_RDIR/pkg/<stamp>/ and local $SWHD_DATA/yexp-pkg/<stamp>/:
#              yexp-<stamp>.nro, yexp-dkshcache.nxpak, manifest.json, PACKAGE.txt, PKGMETA (slot, branch, stamp)
#   pruning    tools/swhdbase/pkg_prune.py on each side: only packages of this slot AND branch (PKGMETA), newest 3
#              kept; never one listed in pkg/KEEP (host) / yexp-pkg/KEEP (local) or named in an arm/env file
#              ($SWHD_REFS; host: *env*.txt). Packages without PKGMETA are never pruned.
# The corpus, the cache and the packages are game-derived: keep them on your own machines, never in a repository.
set -euo pipefail
KIND=${1:-switch}; SLOT=${2:-base}; PACK=1; BUILD=1; PKGBUILD=${YEXP_PKG_BUILD:-switch}
[ "${3:-}" = --no-pack ] && PACK=0
[ "${3:-}" = --pack-only ] && BUILD=0
[ "$KIND" = switch ] || PACK=0
case $KIND in switch|host) ;; *) echo "kind must be switch or host"; exit 2;; esac
[[ "$PKGBUILD" =~ ^[a-z0-9_-]+$ ]] || { echo "bad YEXP_PKG_BUILD"; exit 2; }
REPO=$(cd "$(dirname "$0")/../.." && pwd)
HOST=${SWHD_HOST:?set SWHD_HOST (ssh destination of the build host)}
SSH=${SWHD_SSH:-ssh}; RDIR=${SWHD_RDIR:-swhd-yoshi}
NX=${SWHD_DATA:-$(dirname "$REPO")/swhd-data}
rsh() { $SSH "$HOST" "$@"; }
free=$(rsh "df -g ~ | awk 'NR==2{print \$4}'")
[ "$free" -ge 16 ] || { echo "REFUSED: build host free ${free} GB < 16"; exit 7; }
# the build stamp (yexp_build_stamp.h): rewritten only when it changes, so an unchanged tree does not rebuild
STAMP=$(git -C "$REPO" rev-parse --short=7 HEAD)
BRANCH=$(git -C "$REPO" rev-parse --abbrev-ref HEAD)
if [ -n "$(git -C "$REPO" status --porcelain --untracked-files=normal)" ]; then
  d=$( (git -C "$REPO" diff HEAD; git -C "$REPO" ls-files -o --exclude-standard -z | (cd "$REPO" && xargs -0 cat 2>/dev/null)) | shasum | cut -c1-8)
  STAMP="$STAMP+d$d"
fi
INC="$REPO/runtime/src/yexp/yexp_build_stamp.inc"
LINE="#define YEXP_BUILD_STAMP \"$STAMP\""
[ "$(cat "$INC" 2>/dev/null)" = "$LINE" ] || echo "$LINE" > "$INC"
rsync -a --delete --exclude .git --exclude 'build*/' --exclude /local/ -e "$SSH" "$REPO/" "$HOST:$RDIR/$SLOT/src/"
echo "synced $STAMP -> $HOST $SLOT/src"
rsh "SWHD_RDIR=$RDIR bash $RDIR/$SLOT/src/tools/swhdbase/seed_so_aot_remote.sh $SLOT"
if [ $BUILD = 1 ]; then rsh "$RDIR/build.sh $SLOT $KIND"; fi
[ $PACK = 1 ] || exit 0
rsh "mkdir -p $RDIR/corpus/inbox/hw $RDIR/corpus/cemu"
if [ -d "$NX/hwlogs" ]; then  # console runs' exports + logs into the corpus inbox (rsync sends only new/changed files)
  LIST=$(mktemp); trap 'rm -f "$LIST"' EXIT
  (cd "$NX/hwlogs" && find . -path '*runs_yexp-*' \( -name 'yexp-glsl*.txt' -o -name yexp-manifest.txt -o -name yexp.log \) | sort) > "$LIST"
  rsync -a --files-from="$LIST" -e "$SSH" "$NX/hwlogs/" "$HOST:$RDIR/corpus/inbox/hw/"
  # the 0-live-compiles gate on the newest console run (report only: its keys are what this pack step takes in)
  LAST=$(cd "$NX/hwlogs" && find . -path '*runs_yexp-*' -name yexp.log -exec stat -f '%m %N' {} + | sort -rn | head -1 | cut -d' ' -f2-)
  [ -n "$LAST" ] && { python3 -I "$REPO/tools/swhdbase/check_live.py" "$NX/hwlogs/$LAST" || echo "WARNING: the last console run had live compiles (above), or no data"; }
fi
[ -d "$NX/corpus/cemu" ] && rsync -a -e "$SSH" "$NX/corpus/cemu/" "$HOST:$RDIR/corpus/cemu/"
# host packages the local arm/env files name: protected from the host's pruning too
REFS=(); IFS=: read -r -a RP <<< "${SWHD_REFS:-}"; for p in ${RP[@]+"${RP[@]}"}; do [ -e "$p" ] && REFS+=(--refs "$p"); done
HOSTPKGS=$(rsh "ls $RDIR/pkg 2>/dev/null" | tr '\n' ' ')
PROTECT=$(python3 -I "$REPO/tools/swhdbase/pkg_prune.py" --referenced "$HOSTPKGS" ${REFS[@]+"${REFS[@]}"})
[ -n "$PROTECT" ] && echo "protected on the host (named in arm/env files): $PROTECT"
rsh "bash $RDIR/$SLOT/src/tools/swhdbase/pack_remote.sh $SLOT '$STAMP' ${YEXP_PACK_BUDGET_MIB:-112} ${YEXP_PACK_STRICT_MUL:-vs} '$BRANCH' '$PROTECT' $PKGBUILD"
# the package locally (pack + NRO ~150 MB; at least 11 GB free first)
mkdir -p "$NX"
lfree=$(df -g "$NX" | awk 'NR==2{print $4}')
[ "$lfree" -ge 11 ] || { echo "package left on the host only: local free ${lfree} GB"; exit 0; }
mkdir -p "$NX/yexp-pkg/$STAMP"
rsync -a --exclude scbl.elf -e "$SSH" "$HOST:$RDIR/pkg/$STAMP/" "$NX/yexp-pkg/$STAMP/"
(cd "$NX/yexp-pkg/$STAMP" && grep -E '^[0-9a-f]{64}  ' PACKAGE.txt | shasum -a 256 -c -) || { echo "package copy does not match"; exit 9; }
python3 -I "$REPO/tools/swhdbase/pkg_prune.py" --dir "$NX/yexp-pkg" --slot "$SLOT" --branch "$BRANCH" --keep 3 \
  --current "$STAMP" --keep-file "$NX/yexp-pkg/KEEP" ${REFS[@]+"${REFS[@]}"}
# env files already written for this stamp (arm/env templates naming it): YEXP_REMOTE_FRESH=1 + the pack's strict mode
ENVS=()
for p in ${RP[@]+"${RP[@]}"}; do
  [ -e "$p" ] || continue
  while IFS= read -r f; do ENVS+=("$f"); done < <(grep -rlE --include='*env*.txt' "(^# .*|/)$STAMP\\b|env-base-$STAMP" "$p" 2>/dev/null || true)
done
[ ${#ENVS[@]} -gt 0 ] && { python3 -I "$REPO/tools/swhdbase/pkg_env_check.py" "$NX/yexp-pkg/$STAMP" "${ENVS[@]}" || echo "WARNING: env files above need fixing before a console run"; }
echo "run envs for this package: YEXP_REMOTE_FRESH=1 + YEXP_STRICT_MUL as PKGMETA; check with tools/swhdbase/pkg_env_check.py $NX/yexp-pkg/$STAMP <env files>"
echo "PACKAGE $NX/yexp-pkg/$STAMP"
