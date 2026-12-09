#!/bin/bash
# fresh-build-check.sh <git-url|bundle|repo-path> <branch> <new-dir>
# Clean-checkout check: clone into a NEW directory, configure + build the tools, run ctest and,
# when the game RPX paths are given, generate and build the native runners. No build dir is reused.
#   PM_RPX=/path/to/color-splash/code/<main>.rpx     optional: Color Splash generate + native build
#   PM_CONFIG=/path/to/color-splash.toml           required with PM_RPX; use the companion profile
#   WWHD_RPX=/path/to/wind-waker-hd/code/<main>.rpx  optional: Wind Waker HD generate + native build
#   TPHD_RPX=/path/to/twilight-princess-hd/code/<main>.rpx  optional: Twilight Princess HD (EU v81) generate + native build
#   J=<jobs> (default 6). Game files stay outside the checkout; nothing here copies them.
# Prints TOOLS_EXIT / CTEST_EXIT / GEN_*_EXIT / NATIVE_*_EXIT lines; logs stay in <new-dir>.
set -u
[ $# -eq 3 ] || { echo "usage: $0 <git-url|bundle|repo-path> <branch> <new-dir>"; exit 1; }
SRC=$1 BR=$2 D=$3
[ -e "$D" ] && { echo "$D exists: refusing"; exit 2; }
if [ -n "${PM_RPX:-}" ] && [ ! -f "${PM_CONFIG:-}" ]; then
  echo "Set PM_CONFIG to an absolute path to the Color Splash profile." >&2
  exit 2
fi
if [ -n "${PM_CONFIG:-}" ]; then
  PM_CONFIG="$(cd "$(dirname "$PM_CONFIG")" && pwd)/$(basename "$PM_CONFIG")"
fi
BREW=$(brew --prefix)
export PKG_CONFIG_PATH="$(brew --prefix shaderc)/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}"
R=(-DCMAKE_BUILD_TYPE=Release "-DOPENSSL_ROOT_DIR=$(brew --prefix openssl@3)" "-DCMAKE_PREFIX_PATH=$BREW")
J=${J:-6}
date; git clone -q -b "$BR" "$SRC" "$D" && cd "$D" || exit 3
D=$(pwd)
echo "HEAD $(git rev-parse HEAD) $(git log -1 --format=%s)"; git status --short | head
echo "== tools"; s=$SECONDS
cmake -S . -B build "${R[@]}" > cfg.log 2>&1 && cmake --build build -j"$J" > tools.log 2>&1
rc=$?
echo "TOOLS_EXIT $rc $((SECONDS-s))s"
if [ "$rc" -ne 0 ]; then
  grep -E "error:|Error" cfg.log tools.log 2>/dev/null | head
  exit "$rc"
fi
echo "== ctest"; s=$SECONDS; ctest --test-dir build -j4 > ctest.log 2>&1
rc=$?
echo "CTEST_EXIT $rc $((SECONDS-s))s"; grep -E "tests passed|tests failed|\(Failed\)|Not Run|\*\*\*" ctest.log | head -20
[ "$rc" -eq 0 ] || exit "$rc"
native() { # <name> <config> <rpx> <prefix> <target>
    echo "== generate $1"
    ./build/nWiiURecomp/nwiiu-recompile --config "$2" "$3" "export/$1" > "gen-$1.log" 2>&1
    local rc=$?
    echo "GEN_$1_EXIT $rc"
    [ "$rc" -eq 0 ] || return "$rc"
    echo "== native $1"; s=$SECONDS
    cmake -S . -B "build/$1" "${R[@]}" "-DNWIIU_GENERATED_PROGRAM=$D/export/$1" "-DNWIIU_GENERATED_PREFIX=$4" \
        > "cfg-$1.log" 2>&1 && cmake --build "build/$1" --target "$5" -j"$J" > "native-$1.log" 2>&1
    rc=$?
    echo "NATIVE_$1_EXIT $rc $((SECONDS-s))s"
    if [ "$rc" -ne 0 ]; then
      grep -E "error:|Error" "cfg-$1.log" "native-$1.log" 2>/dev/null | head
      return "$rc"
    fi
    ls -la "build/$1/$5"
}
if [ -n "${PM_RPX:-}" ]; then
  native color-splash "$PM_CONFIG" "$PM_RPX" paper-mario-color-splash paper-mario-color-splash-native || exit $?
fi
if [ -n "${WWHD_RPX:-}" ]; then
  native wwhd configs/wwhd-eu-v0.toml "$WWHD_RPX" wwhd wwhd-native || exit $?
fi
if [ -n "${TPHD_RPX:-}" ]; then
  native tphd configs/tphd-eu-v81.toml "$TPHD_RPX" tphd tphd-native || exit $?
fi
date; echo DONE
