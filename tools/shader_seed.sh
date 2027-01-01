#!/bin/bash
# Local shader source seed: for list records no scanner can resolve (programs the
# engine builds at run time, in no file of the dump), the start-up prewarm needs
# the translator input (src/<key>.nwsrc) on an empty cache. The seed holds those
# blobs, made on your own machine from your own run. They are game-derived:
# never commit, publish or ship them.
#
#   shader_seed.sh extract <log with PREWARM-SKIP lines> <cache dir> <seed dir>
#       the log of a NWIIU_PREWARM_SKIP_LOG=1 run whose play compiled the
#       skipped records live (their sources are then in <cache dir>/src)
#   shader_seed.sh install <seed dir> <cache dir>
#       copy what the cache does not have; run before every start
set -eu
# one blob file, atomic, never over an existing one
put() { [ -e "$2" ] || { cp "$1" "$2.new.$$" && mv "$2.new.$$" "$2"; }; }
case "${1:-}" in
extract)
  [ $# -eq 4 ] || { echo "usage: shader_seed.sh extract <log> <cache> <seed>" >&2; exit 2; }
  keys=$(sed -n 's/^PREWARM-SKIP .* key=\([0-9a-f]\{32\}\) .*/\1/p' "$2" | sort -u)
  [ -n "$keys" ] || { echo "no PREWARM-SKIP keys in $2" >&2; exit 3; }
  for k in $keys; do  # all or nothing: check before writing
    [ -f "$3/src/$k.nwsrc" ] || { echo "no source for $k in $3/src" >&2; exit 4; }
  done
  mkdir -p "$4"; n=0
  for k in $keys; do
    # sidecar first: a blob is never visible without its cube mask
    if [ -f "$3/src/$k.nwcm" ]; then put "$3/src/$k.nwcm" "$4/$k.nwcm"; fi
    put "$3/src/$k.nwsrc" "$4/$k.nwsrc"; n=$((n + 1))
  done
  echo "shader seed: $n sources in $4" ;;
install)
  [ $# -eq 3 ] || { echo "usage: shader_seed.sh install <seed> <cache>" >&2; exit 2; }
  [ -d "$2" ] || exit 0
  mkdir -p "$3/src"; n=0
  for f in "$2"/*.nwcm "$2"/*.nwsrc; do
    [ -f "$f" ] || continue
    d="$3/src/$(basename "$f")"
    [ -e "$d" ] || n=$((n + 1))
    put "$f" "$d"
  done
  echo "SHADER-SEED installed=$n" ;;
*) echo "usage: shader_seed.sh extract|install ..." >&2; exit 2 ;;
esac
