#!/bin/bash
# wiiu_build.sh - ONE standard way to build the Wii U recompiler (tools + tests + per-title native runner) on the build Mac.
# Generic tooling, no game content. Laptop side (this script) + build-Mac side (the same script, run as `__r ...`).
#
#   tools/wiiu_build.sh install                              push this script + wiiu_build_helper.py to the build Mac (content-addressed dir, never overwritten)
#   tools/wiiu_build.sh status [TITLE]                       disk, lock holder, per-title tree / identity / last result
#   tools/wiiu_build.sh register TITLE --config configs/X.toml --rpx /ABS/PATH/ON/BUILD-MAC/code/X.rpx [--genopts "..."] [--genenv "K=V ..."]
#                                                            make any title buildable: its profile (target_prefix) + the RPX the export is generated from
#                                                            (the RPX stays on the build Mac; pass the UPDATE's rpx for base+update dumps)
#   tools/wiiu_build.sh adopt TITLE --src DIR [--tools DIR] [--native DIR] [--export DIR]
#                                                            register an EXISTING configured tree (its objects are reused, nothing is moved or copied)
#   tools/wiiu_build.sh build TITLE [--ref REF] [--repo DIR] [--tests SET] [--no-native] [--allow-shard-rebuild] [--export-current]
#                                   [--ship] [--detach] [--prune] [--dry-run] [--old-manifest FILE]
#                                   [--regen-export]
#         TITLE  any registered title, configs/<TITLE>.toml, or the aliases pm | wwhd | tphd       REF  any commit of the repo (default HEAD; the COMMITTED tree is built, not the working tree)
#         SET    full | pm | quick | none | re:REGEX   (default quick; run `full` before you report green)
#   tools/wiiu_build.sh wait JOB                             follow a detached job's log to its end
#   tools/wiiu_build.sh ship TITLE                           publish the last stripped binary ON the build Mac as $WB_BIN/TITLE-native-SHA8 (APFS clone, sha verified)
#
# Environment (no hosts are stored in the repo):
#   WB_HOST   ssh arguments of the build Mac (= the run Mac), e.g. "-p PORT user@host" or an ssh alias   (required; WB_B2 is accepted too)
#   WB_ROOT   build root on the build Mac, relative to $HOME   (default wiiu/wb)
#   WB_BIN    published-binary dir on the build Mac, relative to $HOME (default wiiu/bin)
#   WB_FLOOR_GB  free-disk floor on the build Mac (default 10)   WB_JOBS  make/ninja jobs (default 6)
#
# Rules it enforces: ONE build at a time (flock, no stale locks); sources move by overlay of changed files only, every member and the whole
# resulting tree verified by sha256 against the ref's manifest; shard objects are reused (a change of the generator / the shard header closure /
# the export is a SHARD IDENTITY change and needs --allow-shard-rebuild); disk guard before every phase; STOP file ($WB/STOP) honoured.
set -uo pipefail
SELF="${BASH_SOURCE[0]}"
HERE="$(cd "$(dirname "$SELF")" && pwd)"
HELPER="$HERE/wiiu_build_helper.py"
WBR="${WB_ROOT:-wiiu/wb}"
SSHO="-o BatchMode=yes -o ServerAliveInterval=15 -o ServerAliveCountMax=8 -T"

die() { echo "wiiu_build: $*" >&2; exit "${2:-2}"; }
hp() { python3 -I "$HELPER" "$@"; }
jget() { python3 -I -c 'import json,sys; print(json.load(sys.stdin)[sys.argv[1]])' "$1"; }

# ============================================================ build-Mac side (__r ...)
if [ "${1:-}" = "__r" ]; then
  shift; CMD="${1:?}"; shift
  export PATH=/opt/homebrew/bin:/usr/bin:/bin:/usr/sbin:/sbin
  WB="$HOME/$WBR"; mkdir -p "$WB/state" "$WB/logs" "$WB/in" "$WB/bin"
  FLOOR="${WB_FLOOR_GB:-10}"; JOBS="${WB_JOBS:-6}"
  free_gb() { df -k "$HOME" | awk 'NR==2{printf "%d", $4/1048576}'; }
  title_defaults() {   # data-driven: any title name; pm/wwhd/tphd keep their historical profile + export names
    python3 -I "$HERE/wiiu_build_helper.py" title "$1" >&2 || die "bad title $1"
    EXPORT_NAME="$1"; CONFIG="configs/$1.toml"; PREFIX=""; RPX=""; GENOPTS=""; GENENV=""
    case "$1" in pm) EXPORT_NAME=color-splash; CONFIG=configs/color-splash.toml;; wwhd) CONFIG=configs/wwhd-eu-v0.toml;;
      tphd) CONFIG=configs/tphd-eu-v81.toml;; esac
  }
  resolve_prefix() {   # PREFIX/EXE from the title profile in the (applied) source tree, unless the conf pins PREFIX
    [ -n "$PREFIX" ] || PREFIX="$(python3 -I "$HERE/wiiu_build_helper.py" prefix --config "$SRC/$CONFIG" 2>/dev/null)" || PREFIX=""
    EXE="$NATIVE/${PREFIX:-UNKNOWN}-native"
  }
  load_conf() {        # sets SRC TOOLS NATIVE EXPORT EXPORT_NAME CONFIG PREFIX RPX GENOPTS GENENV EXE
    title_defaults "$1"
    SRC="$WB/src"; TOOLS="$WB/build/tools"; NATIVE="$WB/build/$1"; EXPORT="$WB/export/$EXPORT_NAME"
    [ -f "$WB/state/$1.conf" ] && . "$WB/state/$1.conf"
    resolve_prefix
  }
  setconf() {          # TITLE KEY VALUE: set one shell-quoted line in state/TITLE.conf
    local f="$WB/state/$1.conf"; touch "$f"; grep -v "^$2=" "$f" > "$f.new" || true
    printf '%s=%q\n' "$2" "$3" >> "$f.new"; mv "$f.new" "$f"
  }
  known_titles() { ls "$WB/state" 2>/dev/null | sed -n 's/\.conf$//p; s/\.last$//p' | sort -u | tr '\n' ' '; }
  case "$CMD" in
  status)
    echo "free_gb=$(free_gb) floor_gb=$FLOOR root=$WB script=$(basename "$HERE")"
    echo "lock=$(tr '\n' ' ' < "$WB/lock" 2>/dev/null)"; [ -e "$WB/STOP" ] && echo "STOP=present"
    TL="${1:-$(known_titles)}"; [ -n "$TL" ] || echo "no titles registered yet (tools/wiiu_build.sh register TITLE ...)"
    for t in $TL; do
      load_conf "$t"
      echo "[$t] config=$CONFIG prefix=${PREFIX:-?} rpx=${RPX:-unset} export=$EXPORT ($([ -f "$EXPORT/program.cmake" ] && echo present || echo missing))"
      echo "[$t] src=$SRC tree=$(cat "$SRC/.wb/TREE" 2>/dev/null || echo none) native=$NATIVE"
      echo "[$t] gen=$(cat "$WB/state/$t.gen" 2>/dev/null || echo none) last=$(tr '\n' ' ' < "$WB/state/$t.last" 2>/dev/null)"
    done ;;
  register)   # TITLE CONFIG RPX GENOPTS GENENV (empty = keep)
    t="$1"; title_defaults "$t"; mkdir -p "$WB/state"
    [ -n "${2:-}" ] && setconf "$t" CONFIG "$2"
    if [ -n "${3:-}" ]; then [ -f "$3" ] || die "rpx not found on the build Mac: $3"; setconf "$t" RPX "$3"; fi
    [ -n "${4:-}" ] && setconf "$t" GENOPTS "$4"
    [ -n "${5:-}" ] && setconf "$t" GENENV "$5"
    load_conf "$t"; echo "registered $t: config=$CONFIG rpx=${RPX:-unset} genopts=${GENOPTS:-none} genenv=${GENENV:-none} prefix=${PREFIX:-(resolved after the first source apply)}" ;;
  publish)    # TITLE: clone the last stripped binary to $WB_BIN/TITLE-native-SHA8 on this Mac (sha verified)
    t="$1"; load_conf "$t"; L_EXE=""; L_SHA256=""
    record="$WB/state/$t.last"
    [ -f "$record" ] || die "no build recorded for $t"
    while IFS= read -r field; do
      case "$field" in EXE=*) L_EXE="${field#EXE=}";; SHA256=*) L_SHA256="${field#SHA256=}";; esac
    done < "$record"
    [[ "$L_SHA256" =~ ^[a-f0-9]{64}$ ]] && [ -f "$L_EXE" ] || die "no stripped binary recorded for $t (build with native first)"
    BD="$HOME/${WB_BIN:-wiiu/bin}"; NAME="$t-native-${L_SHA256:0:8}"; mkdir -p "$BD" || die "cannot create publish directory"
    dest="$BD/$NAME"
    digest() { shasum -a 256 "$1" | cut -d' ' -f1; }
    if [ -e "$dest.verified" ] || [ -L "$dest.verified" ]; then
      [ -f "$dest.verified" ] && [ ! -L "$dest.verified" ] && [ ! -L "$dest" ] &&
        [ -f "$dest" ] && [ -x "$dest" ] && [ "$(cat "$dest.verified")" = "$L_SHA256" ] &&
        [ "$(digest "$dest")" = "$L_SHA256" ] || die "published binary or marker differs from build record" 3
      echo "already published: $dest (verified)"; exit 0
    fi
    [ ! -e "$dest" ] && [ ! -L "$dest" ] || die "unverified file already exists: $dest" 3
    tmp="$(mktemp -d "$BD/.publish.XXXXXXXX")" || die "cannot create temporary publish directory"
    trap 'rm -f "$tmp/bin" "$tmp/hash"; rmdir "$tmp"' EXIT
    cp -c "$L_EXE" "$tmp/bin" 2>/dev/null || cp "$L_EXE" "$tmp/bin" || die "copy failed"
    [ "$(digest "$tmp/bin")" = "$L_SHA256" ] || die "SHA MISMATCH: $L_EXE changed since the build (rebuild)" 3
    chmod +x "$tmp/bin" && printf '%s\n' "$L_SHA256" > "$tmp/hash" || die "cannot prepare published binary"
    ln "$tmp/bin" "$dest" && ln "$tmp/hash" "$dest.verified" || die "could not publish $dest"
    echo "PUBLISHED $dest sha verified" ;;
  manifest)   # print the stored source manifest of TITLE (for the overlay base)
    load_conf "$1"; cat "$SRC/.wb/manifest.tsv" 2>/dev/null || true ;;
  adopt)      # TITLE SRC [TOOLS NATIVE EXPORT]
    t="$1"; load_conf "$t"; SRC="${2:?}"; TOOLS="${3:-$SRC/build}"; NATIVE="${4:-$SRC/build/$EXPORT_NAME}"; EXPORT="${5:-$SRC/export/$EXPORT_NAME}"
    [ -f "$TOOLS/CMakeCache.txt" ] || die "no CMakeCache.txt in $TOOLS"
    [ -f "$NATIVE/CMakeCache.txt" ] || echo "note: $NATIVE not configured (first native build will configure it, a FULL shard build)"
    printf 'SRC=%q\nTOOLS=%q\nNATIVE=%q\nEXPORT=%q\n' "$SRC" "$TOOLS" "$NATIVE" "$EXPORT" > "$WB/state/$t.conf"
    python3 -I "$HERE/wiiu_build_helper.py" adopt --src "$SRC"
    GJ="$(python3 -I "$HERE/wiiu_build_helper.py" genid --src "$SRC" --export "$EXPORT")"
    echo "$GJ" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["genid"])' > "$WB/state/$t.gen"
    echo "$GJ" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["gen_hash"])' > "$WB/state/$t.genhash"
    echo "adopted $t: gen=$(cat "$WB/state/$t.gen")" ;;
  submit)     # TITLE TESTS NATIVE(0|1) ALLOW(0|1) PRUNE(0|1) EXPORT_CURRENT(0|1) [REGEN(0|1)] (overlay tar.zst on stdin) -> detached job
    t="$1"; tests="$2"; native="$3"; allow="$4"; prune="$5"; export_current="$6"; regen="${7:-0}"
    load_conf "$t"; [ -e "$WB/STOP" ] && die "STOP file present ($WB/STOP)" 3
    job="$(date +%Y%m%d-%H%M%S)-$t"; ov="$WB/in/$job.ov.tar"
    zstd -dc > "$ov" || die "overlay stream failed"
    log="$WB/logs/$job.log"; : > "$log"
    pid="$(python3 -I "$HERE/wiiu_build_helper.py" spawn --log "$log" -- bash "$HERE/wiiu_build.sh" __r runlocked "$t" "$job" "$tests" "$native" "$allow" "$prune" "$export_current" "$regen")"
    echo "JOB $job pid=$pid" ;;
  tail)       # JOB OFFSET
    f="$WB/logs/$1.log"; off="${2:-0}"; size=$(stat -f %z "$f"); tail -c +$((off+1)) "$f"; echo "@@OFFSET $size"
    grep -q '^WB-DONE ' "$f" && echo "@@DONE $(grep '^WB-DONE ' "$f" | tail -1)" ;;
  last)       # TITLE
    cat "$WB/state/$1.last" ;;
  runlocked)  # TITLE JOB ...: take the flock (wait up to WB_LOCK_WAIT s), then run; a busy lock ends the job loudly
    python3 -I "$HERE/wiiu_build_helper.py" lockrun --lock "$WB/lock" --wait "${WB_LOCK_WAIT:-600}" --info "$1 job=$2" -- bash "$HERE/wiiu_build.sh" __r run "$@"
    rc=$?; [ $rc = 4 ] && echo "WB-DONE rc=4 job=$2 (lock busy: another build holds $WB/lock)"; exit $rc ;;
  run)        # runs under the lock, detached
    t="$1"; job="$2"; tests="$3"; native="$4"; allow="$5"; prune="$6"; export_current="$7"; regen="${8:-0}"
    load_conf "$t"; ov="$WB/in/$job.ov.tar"; T0=$SECONDS; PH=""
    say() { echo "$(date +%T) wb[$t]: $*"; }
    phase() { PH="$1"; P0=$SECONDS; say "== $1"; }
    pend() { say "-- $PH done $((SECONDS-P0))s"; TIMES="${TIMES:-} $PH=$((SECONDS-P0))s"; }
    fin() { say "TOTAL $((SECONDS-T0))s"; echo "WB-DONE rc=$1 job=$job"; exit "$1"; }
    guard() { [ -e "$WB/STOP" ] && { say "STOP file: aborting"; fin 3; }
              f=$(free_gb); [ "$f" -ge $((FLOOR+$1)) ] || { say "DISK GUARD: free ${f} GB < floor $FLOOR + need $1 GB for $PH"; fin 5; }; }
    export PKG_CONFIG_PATH="$(brew --prefix shaderc 2>/dev/null)/lib/pkgconfig"
    say "job $job tests=$tests native=$native allow_shard_rebuild=$allow free=$(free_gb)GB src=$SRC"
    # ---- identity check BEFORE touching the tree
    # quiet window: a perf run owns the box while $HOME/wiiu/QUIET exists; wait (log every 60 s), give up after WB_QUIET_WAIT s (default 3600)
    q0=$SECONDS; while [ -e "$HOME/wiiu/QUIET" ]; do
      [ $((SECONDS-q0)) -ge "${WB_QUIET_WAIT:-3600}" ] && { say "QUIET flag still present after ${WB_QUIET_WAIT:-3600}s: giving up"; fin 13; }
      [ $(( (SECONDS-q0) % 60 )) -lt 5 ] && say "waiting: quiet window ($HOME/wiiu/QUIET: $(head -c 120 "$HOME/wiiu/QUIET" | tr '\n' ' '))"; sleep 5; done
    phase identity; guard 1
    mkdir -p "$SRC"; [ -f "$SRC/.wb/manifest.tsv" ] || { say "SRC has no manifest: fresh tree (or run adopt)"; }
    # the export is generated HERE (from the registered RPX) when asked, or when it is missing and an RPX is registered
    GENX=0; if [ "$native" = 1 ] && [ -n "$RPX" ] && { [ "$regen" = 1 ] || [ ! -f "$EXPORT/program.cmake" ]; }; then GENX=1; fi
    [ "$regen" = 1 ] && [ -z "$RPX" ] && { say "REFUSED: --regen-export needs a registered RPX (tools/wiiu_build.sh register $t --rpx ...)"; fin 11; }
    shard_guard() {   # GJ: export staleness + shard identity checks (sets NEWGEN NEWGH)
    NEWGEN="$(echo "$1" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["genid"])')"
    NEWGH="$(echo "$1" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["gen_hash"])')"
    OLDGH="$(cat "$WB/state/$t.genhash" 2>/dev/null || echo none)"
    if [ "$native" = 1 ]; then
      if [ "$export_current" = 1 ]; then
        hp exportcheck --old "$OLDGH" --new "$NEWGH" --export-current || fin 14
        [ "$OLDGH" = "$NEWGH" ] || say "generated export refresh explicitly confirmed ($OLDGH -> $NEWGH)"
      else
        hp exportcheck --old "$OLDGH" --new "$NEWGH" || { say "REFUSED: generated export may be stale; regenerate it, then retry with --export-current"; fin 14; }
      fi
    elif [ "$OLDGH" != "$NEWGH" ]; then
      say "NOTE: generator/analyzer sources changed ($OLDGH -> $NEWGH); a native build requires a regenerated export and --export-current"
    fi
    OLDGEN="$(cat "$WB/state/$t.gen" 2>/dev/null || echo none)"
    DRIFT="$(echo "$1" | python3 -I -c 'import json,sys; print(" ".join(json.load(sys.stdin).get("drift", [])[:8]))')"
    if [ -n "$DRIFT" ]; then   # SRC differs from its own manifest (failed apply / edit on the box): the identity is not a real tree's
      say "REFUSED: SRC DRIFT - shard-closure files differ from $SRC/.wb/manifest.tsv (a failed apply or an edit on the box): $DRIFT"
      say "  (not a shard change. Repair: build with --old-manifest EMPTYFILE (full overlay: drifted files go back to their recorded"
      say "   bytes and time, identical files are not touched, so nothing extra rebuilds)"; fin 15
    fi
    say "shard identity: recorded=$OLDGEN new=$NEWGEN"
    FRESH=0; [ -f "$NATIVE/CMakeCache.txt" ] || FRESH=1
    if [ "$native" = 1 ] && [ "$FRESH" = 0 ] && [ "$OLDGEN" != "$NEWGEN" ]; then
      if [ "$OLDGEN" = none ]; then say "REFUSED: $NATIVE exists but has no recorded identity; run 'adopt' (or pass --allow-shard-rebuild to rebuild it)"; [ "$allow" = 1 ] || fin 6; fi
      if [ "$allow" != 1 ]; then say "REFUSED: SHARD IDENTITY CHANGED (shard header closure / export): ALL shards would rebuild. Pass --allow-shard-rebuild if intended"; fin 6; fi
      say "shard rebuild allowed (in place, disk-neutral)"
    fi
    }
    GJ="$(hp genid --src "$SRC" --overlay "$ov" --export "$EXPORT")"
    if [ "$GENX" = 1 ]; then say "export will be generated after the tools build (from $RPX); shard checks run then"
      NEWGEN="$(echo "$GJ" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["genid"])')"; NEWGH="$(echo "$GJ" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["gen_hash"])')"
    else shard_guard "$GJ"; fi
    pend
    # ---- sources
    phase apply; guard 1
    hp apply --src "$SRC" --overlay "$ov" $([ "$prune" = 1 ] && echo --prune) || { say "APPLY FAILED"; fin 7; }
    PREFIX0="$PREFIX"; PREFIX=""; [ -f "$WB/state/$t.conf" ] && PREFIX="$(sed -n 's/^PREFIX=//p' "$WB/state/$t.conf")"; resolve_prefix
    [ "$native" = 1 ] && [ -z "$PREFIX" ] && { say "no target_prefix: $SRC/$CONFIG missing or invalid (register $t --config ...)"; fin 11; }
    [ -n "$PREFIX0" ] && [ "$PREFIX0" != "$PREFIX" ] && say "target prefix changed $PREFIX0 -> $PREFIX"
    pend
    # ---- tools + tests build
    phase configure-tools
    if [ ! -f "$TOOLS/CMakeCache.txt" ]; then
      guard 1; mkdir -p "$TOOLS"
      cmake -S "$SRC" -B "$TOOLS" -G Ninja -DCMAKE_BUILD_TYPE=Release -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" -DCMAKE_PREFIX_PATH="$(brew --prefix)" > "$WB/logs/$job.cfg-tools.log" 2>&1 || { say "configure failed, see $WB/logs/$job.cfg-tools.log"; fin 8; }
    else say "tools dir configured"; fi
    pend
    phase tools-build; guard 1
    nice -n 10 cmake --build "$TOOLS" -j"$JOBS" > "$WB/logs/$job.tools.log" 2>&1; rc=$?
    say "tools build rc=$rc TUs=$(grep -c 'Building CXX' "$WB/logs/$job.tools.log")"
    [ $rc = 0 ] || { grep -E 'error|FAILED' "$WB/logs/$job.tools.log" | head -20; fin 9; }
    pend
    CT="n/a"
    if [ "$tests" != none ]; then
      phase "ctest($tests)"
      read -r -a TA <<< "$(hp testargs "$tests")"
      nice -n 10 ctest --test-dir "$TOOLS" -j"$JOBS" --output-on-failure ${TA[@]+"${TA[@]}"} > "$WB/logs/$job.ctest.log" 2>&1; rc=$?
      CT="$(grep -E 'tests passed|tests failed' "$WB/logs/$job.ctest.log" | tr -s ' ')"; say "ctest rc=$rc: $CT"
      grep -E '\(Failed\)|\(Subprocess|\(Timeout\)' "$WB/logs/$job.ctest.log" | head -10
      pend
      [ $rc = 0 ] || fin 10
    fi
    SHA=""; SIZE=""; TUS=""
    if [ "$GENX" = 1 ]; then
      phase export; guard 3
      GEN="$TOOLS/nWiiURecomp/nwiiu-recompile"; [ -x "$GEN" ] || { say "generator missing: $GEN"; fin 11; }
      [ -f "$RPX" ] || { say "registered RPX missing: $RPX"; fin 11; }
      mkdir -p "$(dirname "$EXPORT")"
      # shellcheck disable=SC2086
      env $GENENV nice -n 10 "$GEN" $GENOPTS --config "$SRC/$CONFIG" "$RPX" "$EXPORT" > "$WB/logs/$job.export.log" 2>&1 || { tail -5 "$WB/logs/$job.export.log"; say "export generation failed"; fin 11; }
      say "export generated: $(ls "$EXPORT" | wc -l | tr -d ' ') files"
      export_current=1; shard_guard "$(hp genid --src "$SRC" --export "$EXPORT")"
      pend
    fi
    if [ "$native" = 1 ]; then
      phase native; guard $([ "$FRESH" = 1 ] && echo 6 || echo 1)
      [ -f "$EXPORT/program.cmake" ] || { say "export missing: $EXPORT/program.cmake (register an RPX, or stream the export; see docs/wiiu-build.md)"; fin 11; }
      if [ "$FRESH" = 1 ]; then
        say "FRESH native dir: full shard build"; mkdir -p "$NATIVE"
        cmake -S "$SRC" -B "$NATIVE" -G Ninja -DCMAKE_BUILD_TYPE=Release -DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)" -DCMAKE_PREFIX_PATH="$(brew --prefix)" \
          -DNWIIU_GENERATED_PROGRAM="$EXPORT" -DNWIIU_GENERATED_PREFIX="$PREFIX" > "$WB/logs/$job.cfg-native.log" 2>&1 || { say "configure failed"; fin 8; }
      fi
      nice -n 15 cmake --build "$NATIVE" --target "$PREFIX-native" -j"$JOBS" > "$WB/logs/$job.native.log" 2>&1; rc=$?
      TUS="$(grep -c 'Building CXX' "$WB/logs/$job.native.log")"; say "native rc=$rc TUs=$TUS"
      [ $rc = 0 ] || { grep -E 'error|FAILED' "$WB/logs/$job.native.log" | head -20; fin 12; }
      pend
      phase strip
      strip -x "$EXE" && SHA="$(shasum -a 256 "$EXE" | cut -d' ' -f1)"; SIZE="$(stat -f %z "$EXE")"
      say "stripped in place: sha256=$SHA size=$SIZE"; pend
      echo "$NEWGEN" > "$WB/state/$t.gen"; echo "$NEWGH" > "$WB/state/$t.genhash"
    else echo "$NEWGEN" > "$WB/state/$t.gen.tools-only"; fi
    {
      echo "JOB=$job"; echo "TREE=$(cat "$SRC/.wb/TREE")"; echo "GEN=$NEWGEN"; echo "EXE=$EXE"; echo "SHA256=$SHA"; echo "SIZE=$SIZE"
      echo "CTEST=$CT"; echo "NATIVE_TUS=$TUS"; echo "TIMES=$TIMES"; echo "FREE_GB=$(free_gb)"
    } > "$WB/state/$t.last"
    printf '%s\t%s\t%s\t%s\t%s\t%s\n' "$(date +%FT%T)" "$t" "$(cat "$SRC/.wb/TREE")" "${SHA:0:8}" "$CT" "$TIMES" >> "$WB/logs/index.tsv"
    say "result: $(tr '\n' ' ' < "$WB/state/$t.last")"
    fin 0 ;;
  *) die "unknown remote command $CMD" ;;
  esac
  exit 0
fi

# ============================================================ laptop side
[ $# -ge 1 ] || { sed -n 2,32p "$SELF"; exit 2; }
SUB="$1"; shift
V="$(cat "$SELF" "$HELPER" | shasum -a 256 | cut -c1-8)"
WB_HOST="${WB_HOST:-${WB_B2:-}}"; WB_B2="$WB_HOST"
need_b2() { [ -n "${WB_B2:-}" ] || die "set WB_HOST (ssh arguments of the build Mac)"; }
# the build-Mac side must see the same root/settings as this side (before: a custom WB_ROOT installed the script there but built under wiiu/wb)
RENV="WB_ROOT=$(printf '%q' "$WBR")"
for k in WB_BIN WB_FLOOR_GB WB_JOBS WB_LOCK_WAIT WB_QUIET_WAIT; do [ -n "${!k:-}" ] && RENV="$RENV $k=$(printf '%q' "${!k}")"; done
rcall() {   # one remote action per ssh call
  need_b2
  local a=""; for x in "$@"; do a="$a $(printf '%q' "$x")"; done
  # shellcheck disable=SC2086
  ssh $SSHO $WB_B2 "env $RENV bash \$HOME/$WBR/bin/$V/wiiu_build.sh __r$a"
}
ensure_installed() {
  need_b2
  # shellcheck disable=SC2086
  if ssh $SSHO $WB_B2 "test -f \$HOME/$WBR/bin/$V/wiiu_build.sh" 2>/dev/null; then return 0; fi
  echo "wiiu_build: installing version $V on the build Mac"
  # shellcheck disable=SC2086
  ssh $SSHO $WB_B2 "mkdir -p \$HOME/$WBR/bin/$V" || die "mkdir failed"
  # shellcheck disable=SC2086
  cat "$SELF" | ssh $SSHO $WB_B2 "cat > \$HOME/$WBR/bin/$V/wiiu_build.sh" || die "push failed"
  # shellcheck disable=SC2086
  cat "$HELPER" | ssh $SSHO $WB_B2 "cat > \$HOME/$WBR/bin/$V/wiiu_build_helper.py" || die "push failed"
}
follow() {  # JOB -> exit code of the job
  local job="$1" off=0 out rc=""
  while :; do
    out="$(rcall tail "$job" "$off")" || { echo "wiiu_build: ssh dropped; re-run: wiiu_build.sh wait $job" >&2; return 20; }
    echo "$out" | grep -v '^@@' ; off="$(echo "$out" | sed -n 's/^@@OFFSET //p' | tail -1)"
    rc="$(echo "$out" | sed -n 's/^@@DONE WB-DONE rc=\([0-9]*\).*/\1/p' | tail -1)"
    [ -n "$rc" ] && return "$rc"; sleep "${WB_POLL:-10}"
  done
}

case "$SUB" in
install) ensure_installed; echo "installed $V" ;;
status) ensure_installed; rcall status "$@" ;;
adopt) T="${1:?title}"; shift; SRC=""; TL=""; NT=""; EX=""
  while [ $# -gt 0 ]; do case "$1" in --src) SRC="$2";; --tools) TL="$2";; --native) NT="$2";; --export) EX="$2";; *) die "bad arg $1";; esac; shift 2; done
  [ -n "$SRC" ] || die "adopt needs --src"; ensure_installed; rcall adopt "$T" "$SRC" "$TL" "$NT" "$EX" ;;
wait) ensure_installed; follow "${1:?job}"; exit $? ;;
ship) T="${1:?title}"; ensure_installed; rcall publish "$T" ;;
register) T="${1:?title}"; shift; CF=""; RX=""; GO=""; GE=""
  hp title "$T" || exit 2
  while [ $# -gt 0 ]; do case "$1" in --config) CF="$2";; --rpx) RX="$2";; --genopts) GO="$2";; --genenv) GE="$2";; *) die "bad arg $1";; esac; shift 2; done
  [ -z "$CF" ] || [ -f "$(git rev-parse --show-toplevel 2>/dev/null)/$CF" ] || echo "wiiu_build: note: $CF is not in this checkout (it must be in the built ref)"
  ensure_installed; rcall register "$T" "$CF" "$RX" "$GO" "$GE" ;;
build)
  T="${1:?title}"; shift
  hp title "$T" || exit 2
  REF=HEAD; REPO=""; TESTS=quick; NATIVE=1; ALLOW=0; EXPORT_CURRENT=0; SHIP=0; DETACH=0; PRUNE=0; DRY=0; OLDM=""; REGEN=0
  while [ $# -gt 0 ]; do case "$1" in
    --ref) REF="$2"; shift 2;; --repo) REPO="$2"; shift 2;; --tests) TESTS="$2"; shift 2;; --no-native) NATIVE=0; shift;;
    --allow-shard-rebuild) ALLOW=1; shift;; --export-current) EXPORT_CURRENT=1; shift;; --regen-export) REGEN=1; shift;; --ship) SHIP=1; shift;; --detach) DETACH=1; shift;; --prune) PRUNE=1; shift;;
    --dry-run) DRY=1; shift;; --old-manifest) OLDM="$2"; shift 2;; *) die "bad arg $1";; esac; done
  [ -n "$REPO" ] || REPO="$(git rev-parse --show-toplevel)"
  COMMIT="$(git -C "$REPO" rev-parse --verify "$REF^{commit}")" || die "bad ref"
  TREE="$(git -C "$REPO" rev-parse "$COMMIT^{tree}")"
  bad="$(git -C "$REPO" ls-tree -r --name-only "$COMMIT" | grep -Ei '^work/|(^|/)(dump|out_)[^/]*/|\.(rpx|rpl|wua|wud|wux|wup|spv|metallib)$' || true)"
  [ -z "$bad" ] || { echo "REFUSED: game-derived looking paths in $COMMIT:" >&2; echo "$bad" | head >&2; exit 3; }
  W="${WB_LOCAL_TMP:-${TMPDIR:-/tmp}/wiiu_build}/$T"; mkdir -p "$W"   # reused per title, files overwritten
  if [ -z "$OLDM" ]; then ensure_installed; rcall manifest "$T" > "$W/old.tsv" || die "cannot read the remote manifest"; OLDM="$W/old.tsv"; fi
  [ -s "$OLDM" ] || echo "wiiu_build: remote tree has no manifest: sending the full tree"
  git -C "$REPO" archive "$COMMIT" | hp overlay --old "$OLDM" --tar - --out "$W/ov.tar" --tree-id "${COMMIT:0:10}-${TREE:0:10}" > "$W/ov.json" || die "overlay failed"
  zstd -q -3 -f "$W/ov.tar" -o "$W/ov.tar.zst"
  echo "wiiu_build: commit ${COMMIT:0:10} tree ${TREE:0:10}: $(python3 -I -c 'import json,sys; d=json.load(open(sys.argv[1])); print("%d files, %d added, %d modified, %d stale, %d content bytes" % (d["files"],d["added"],d["modified"],d["stale"],d["bytes"]))' "$W/ov.json"); upload $(stat -f %z "$W/ov.tar.zst") bytes (zstd)"
  [ "$DRY" = 1 ] && { echo "dry-run: stop before upload (overlay in $W)"; exit 0; }
  ensure_installed
  # shellcheck disable=SC2086
  OUT="$(ssh $SSHO $WB_B2 "env $RENV bash \$HOME/$WBR/bin/$V/wiiu_build.sh __r submit $T $(printf '%q' "$TESTS") $NATIVE $ALLOW $PRUNE $EXPORT_CURRENT $REGEN" < "$W/ov.tar.zst")" || die "submit failed: $OUT"
  echo "$OUT"; JOB="$(echo "$OUT" | sed -n 's/^JOB \([^ ]*\).*/\1/p')"; [ -n "$JOB" ] || die "no job id"
  [ "$DETACH" = 1 ] && { echo "detached; follow with: tools/wiiu_build.sh wait $JOB"; exit 0; }
  follow "$JOB"; RC=$?
  [ $RC = 0 ] && [ "$SHIP" = 1 ] && [ "$NATIVE" = 1 ] && exec "$SELF" ship "$T"
  exit $RC ;;
*) sed -n 2,32p "$SELF"; exit 2 ;;
esac
