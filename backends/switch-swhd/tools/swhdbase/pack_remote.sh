#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base) licence TBD by USER. Runs ON the build host (called by tools/swhdbase/build_remote.sh after a Switch
# build): the shader pack step of the package.
#   pack_remote.sh <slot> <stamp> [budget MiB] [strict-mul off|ps|vs|all] [branch] [protected package names, comma list] [build]
#   build: the package NRO is <slot>/build-<build>/scbl.nro (default switch; a full build's name, e.g. cfb)
# Environment: SWHD_RDIR (default ~/swhd-yoshi), PY (default python3), NM (default $DEVKITPRO/devkitA64/bin/aarch64-none-elf-nm).
# 1. builds the host dksh_cache from the same synced tree (<slot>/build-dkshtool; under the shared build lock),
# 2. ingests what runs saw into the corpus $SWHD_RDIR/corpus (inbox/ = console exports pushed by build_remote.sh,
#    runs/ = the host's rig runs, cache/yexp = the rig cache),
# 3. builds the pack (incremental cache $SWHD_RDIR/pack-cache/<uamId>/), with --game-dir $SWHD_RDIR/game (your own
#    dump, when present) so ingested console manifests are translated in the pack's strict-mul mode,
# 4. assembles $SWHD_RDIR/pkg/<stamp>/ = yexp-<stamp>.nro + yexp-dkshcache.nxpak + manifest.json + PACKAGE.txt,
#    checks NRO stamp == pack stamp, writes PKGMETA (slot, branch, stamp, strict mode) and prunes with pkg_prune.py:
#    only packages of the same slot AND branch, newest 3 kept, never one in pkg/KEEP, in the protected list (the
#    caller's arm/env references) or named in the host's own env files. Packages without PKGMETA are never pruned.
set -euo pipefail
SLOT=${1:?slot}; STAMP=${2:?stamp}; BUDGET=${3:-112}; SMUL=${4:-vs}; BRANCH=${5:-unknown}; PROTECT=${6:-}; BUILD=${7:-switch}
[[ "$BUILD" =~ ^[a-z0-9_-]+$ ]] || { echo "pack: bad build name"; exit 2; }
Y=${SWHD_RDIR:-swhd-yoshi}; case $Y in /*) ;; *) Y=$HOME/$Y;; esac
SRC=$Y/$SLOT/src; TB=$Y/$SLOT/build-dkshtool; NRO=$Y/$SLOT/build-$BUILD/scbl.nro; ELF=${NRO%.nro}.elf
C=$Y/corpus; PKG=$Y/pkg/$STAMP; PY=${PY:-python3}
[ -f "$NRO" ] || { echo "pack: no NRO at $NRO"; exit 2; }
free=$(df -g ~ | awk 'NR==2{print $4}'); [ "$free" -ge 15 ] || { echo "pack: REFUSED: free ${free} GB < 15"; exit 7; }
# the corpus, the cache and the packages: one pack step at a time, for the whole step (its own lock)
PLOCK=$Y/.packlock; t=0
until mkdir $PLOCK 2>/dev/null; do
  [ $t -ge 3600 ] && { echo "pack: pack lock held for 60 min: $(cat $PLOCK/owner 2>/dev/null)"; exit 8; }
  sleep 10; t=$((t+10)); done
echo "slot=$SLOT stamp=$STAMP pid=$$ since=$(date +%T)" > $PLOCK/owner
trap 'rm -rf $PLOCK' EXIT
LOCK=$Y/.buildlock; t=0
until mkdir $LOCK 2>/dev/null; do
  [ $t -ge 1800 ] && { echo "pack: build lock held for 30 min: $(cat $LOCK/owner 2>/dev/null)"; exit 8; }
  sleep 10; t=$((t+10)); done
echo "who=pack-$SLOT kind=dksh_cache pid=$$ since=$(date +%T)" > $LOCK/owner
trap 'rm -rf $LOCK $PLOCK' EXIT
[ -f $TB/build.ninja ] || cmake -S $SRC/tools/switch/dksh_cache -B $TB -G Ninja -DCMAKE_BUILD_TYPE=Release > $Y/$SLOT/cfg-dkshtool.log 2>&1
ninja -C $TB -j 6 dksh_cache > $Y/$SLOT/build-dkshtool.log 2>&1 || { tail -20 $Y/$SLOT/build-dkshtool.log; exit 3; }
rm -rf $LOCK; trap 'rm -rf $PLOCK' EXIT
$TB/dksh_cache id
mkdir -p $C/inbox
rc=0; $PY $SRC/tools/swhdbase/yexp_pack.py ingest --corpus $C $C/inbox $Y/runs $Y/cache/yexp || rc=$?
case $rc in 0) ;; 3) echo "pack: ingest dropped damaged sources (named above); the rest went in";; *) echo "pack: ingest FAILED ($rc)"; exit 4;; esac
# the cache key besides the uamId: uam's, glsl_to_deko's and the record format's sources (a change that forgot to bump
# kDkshCompilerName / kConvertRevision still gets a cache of its own)
SALT=$(cd $SRC && find runtime/third_party/uam runtime/src/gfx/deko/glsl_convert.cpp runtime/src/gfx/deko/glsl_convert.h \
  runtime/src/gfx/deko/shader_files.cpp runtime/src/gfx/deko/shader_files.h -type f | LC_ALL=C sort | xargs cat | shasum | cut -c1-8)
# mode-independent coverage: the consoles' shader manifests (yexp-manifest.bin / shader_manifest.bin, every program a
# console saw in any YEXP_STRICT_MUL mode) translated in this pack's mode from the game dump on the host
GAMEARG=(); [ -d $Y/game/content ] && GAMEARG=(--game-dir $Y/game)
rm -rf "$PKG"; mkdir -p "$PKG"
$PY $SRC/tools/swhdbase/yexp_pack.py build --corpus $C --cache $Y/pack-cache --tool $TB/dksh_cache --stamp "$STAMP" \
  --out "$PKG" --budget-mib "$BUDGET" --jobs 4 --cache-salt "$SALT" --strict-mul "$SMUL" ${GAMEARG[@]+"${GAMEARG[@]}"}
cp -c "$NRO" "$PKG/yexp-$STAMP.nro"
$PY $SRC/tools/swhdbase/yexp_pack.py check "$PKG/yexp-$STAMP.nro" "$PKG/yexp-dkshcache.nxpak"
# the compiled-ahead stream-out kernels the NRO links (yexp_so::aot_table's static table, 0x30 bytes a kernel since base/p7; 0 = the stub)
NM=${NM:-${DEVKITPRO:-/opt/devkitpro}/devkitA64/bin/aarch64-none-elf-nm}
AOTN=$($PY $SRC/tools/swhdbase/so_aot_count.py "$NM" "$ELF")
AOTSHA=none; [ -f $SRC/local/so_aot/so_aot_kernels.cpp ] && AOTSHA=$(shasum -a 256 $SRC/local/so_aot/so_aot_kernels.cpp | cut -c1-16)
echo "pack: build-$BUILD links $AOTN compiled-ahead stream-out kernels (slot's kernel file $AOTSHA)"
# (base/p6) the tree's built-in word defaults, read from the package NRO's ELF (the boot log marker string, so a
# --pack-only of an older build is not labelled with a newer set); pkg_env_check.py reads an unset YEXP_SO_AOT as on then
WDEF=none; LC_ALL=C grep -aq 'word defaults p6' "$ELF" && WDEF=p6
LC_ALL=C grep -aq 'word defaults p8' "$ELF" && WDEF=p8  # (base/p8: + YEXP_SO_WHOLE, JOIN_FAST, MUTEX_SPIN_US=50)
# (base/p8) the configs the build's PGO profile was trained on (build-<build>/pgo_train_words.txt next to a PGO USE
# build: '|' between the training runs' words); pkg_env_check.py warns for an arm outside them
PGOW=""; if [ -f "$Y/$SLOT/build-$BUILD/pgo_train_words.txt" ]; then PGOW=$(head -1 "$Y/$SLOT/build-$BUILD/pgo_train_words.txt" | tr -d '\r\n'); fi
{ echo "package $STAMP (swhd-base Yoshi; built $(date '+%Y-%m-%d %H:%M') slot $SLOT; run env MUST have YEXP_STRICT_MUL=$SMUL$([ $SMUL = off ] && echo ' (or none)') and YEXP_REMOTE_FRESH=1; check: tools/swhdbase/pkg_env_check.py <this dir> <env files>)"
  (cd "$PKG" && shasum -a 256 "yexp-$STAMP.nro" yexp-dkshcache.nxpak manifest.json)
  echo "so_aot_kernels=$AOTN"; echo "so_aot_src_sha16=$AOTSHA"; echo "nro_build=$BUILD"; echo "word_defaults=$WDEF"
  if [ -n "$PGOW" ]; then echo "pgo_train_words=$PGOW"; fi; } > "$PKG/PACKAGE.txt"
cat "$PKG/PACKAGE.txt"
printf 'slot=%s\nbranch=%s\nstamp=%s\nstrict_mul=%s\nso_aot_kernels=%s\nnro_build=%s\nword_defaults=%s\n' "$SLOT" "$BRANCH" "$STAMP" "$SMUL" "$AOTN" "$BUILD" "$WDEF" > "$PKG/PKGMETA"
if [ -n "$PGOW" ]; then echo "pgo_train_words=$PGOW" >> "$PKG/PKGMETA"; fi
cp -c "$ELF" "$PKG/scbl.elf" 2>/dev/null || cp "$ELF" "$PKG/scbl.elf"  # (symbols for main_profile.py; build_remote.sh does not copy it back)
shopt -s nullglob; ENVS=($Y/*env*.txt $Y/*/*env*.txt); shopt -u nullglob
REFS=(); for f in "${ENVS[@]}"; do REFS+=(--refs "$f"); done
$PY -I $SRC/tools/swhdbase/pkg_prune.py --dir $Y/pkg --slot "$SLOT" --branch "$BRANCH" --keep 3 --current "$STAMP" \
  --keep-file $Y/pkg/KEEP --protect "$PROTECT" ${REFS[@]+"${REFS[@]}"} | sed 's/^/pack: /'
echo "PACKAGE $PKG"
