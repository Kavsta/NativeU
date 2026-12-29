#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base port, licence TBD by USER) ON the build host: build this tree WITH the generated game code compiled in the
# build tree (no shared libgamecode.a), so game-code options apply (YEXP_SWITCH_HIDDEN, YEXP_BASE_REG, YEXP_HOT_ALIGN,
# SCBL_PGO). Called by tools/swhdbase/build_full_remote.sh.
#   remote_full_build.sh <slot> <name> [cmake -D args...]   -> $SWHD_RDIR/<slot>/build-<name>/scbl.nro
# Environment: SWHD_RDIR (default ~/swhd-yoshi; generated code in $SWHD_RDIR/gen), DEVKITPRO (default /opt/devkitpro),
# J (parallel jobs, default and cap 6).
# The build folder keeps its cache: a second call with other -D args reconfigures it (same name = same profile paths).
set -u
Y=${SWHD_RDIR:-swhd-yoshi}; case $Y in /*) ;; *) Y=$HOME/$Y;; esac
SLOT=${1:?slot}; NAME=${2:?name}; shift 2
[[ "$SLOT" =~ ^[a-z0-9_-]+$ && "$NAME" =~ ^[a-z0-9_-]+$ ]] || { echo "bad slot/name"; exit 2; }
GEN=$Y/gen; J=${J:-6}; [ "$J" -gt 6 ] && J=6
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export PATH=$DEVKITPRO/tools/bin:$DEVKITPRO/devkitA64/bin:$PATH
[ -f $GEN/funcs.h ] || { echo "no generated code in $GEN"; exit 2; }
free=$(df -g ~ | awk 'NR==2{print $4}'); [ "$free" -ge 16 ] || { echo "REFUSED: free ${free} GB < 16"; exit 7; }
LOCK=$Y/.buildlock; t=0
until mkdir $LOCK 2>/dev/null; do
  [ $t -ge 1800 ] && { echo "build lock held for 30 min: $(cat $LOCK/owner 2>/dev/null)"; exit 8; }
  [ $((t % 120)) = 0 ] && echo "waiting for build lock: $(cat $LOCK/owner 2>/dev/null)"; sleep 10; t=$((t+10))
done
echo "who=$SLOT/$NAME kind=switch-full pid=$$ since=$(date +%T)" > $LOCK/owner
trap 'rm -rf $LOCK' EXIT
SRC=$Y/$SLOT/src; B=$Y/$SLOT/build-$NAME; T0=$SECONDS
echo "uptime: $(uptime)"; echo "args: $*"
cmake -S $SRC -B $B -G Ninja -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake -DCMAKE_BUILD_TYPE=Release -DGEN_DIR=$GEN \
  -DGAMECODE_LIB= "$@" > $Y/$SLOT/cfg-$NAME.log 2>&1 || { tail -30 $Y/$SLOT/cfg-$NAME.log; exit 3; }
grep -E "yexp port|SCBL_PGO" $Y/$SLOT/cfg-$NAME.log
ninja -C $B -j $J scbl_nro > $Y/$SLOT/build-$NAME.log 2>&1; rc=$?
grep -E "error|FAILED|Undefined|undefined reference" $Y/$SLOT/build-$NAME.log | head -30
echo "build $SLOT/$NAME rc=$rc in $((SECONDS-T0)) s"
if [ $rc = 0 ]; then
  ls -la $B/scbl.nro; echo "NRO $B/scbl.nro sha16 $(shasum -a 256 $B/scbl.nro | cut -c1-16)"
fi
exit $rc
