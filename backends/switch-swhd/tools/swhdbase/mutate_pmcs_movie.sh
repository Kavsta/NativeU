#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base pmcsmovie) mutants of the movie path's pure helpers: each mutant must make its check fail.
#   h264_callback_slots.h -> tools/swhdbase/test_pmcs_movie_slots.cpp
#   dsp_block.h           -> tools/swhdbase/pmcs-handheld/check_dsp.cpp (upstream; the header lives in runtime/src/hle since shared1)
# usage (tree root): bash tools/swhdbase/mutate_pmcs_movie.sh   -> "killed K/N", exit 1 when a mutant survives
set -u
cd "$(dirname "$0")/../.."
P=runtime/src/yexp/title_pmcs; H=runtime/src/hle; TMP=$(mktemp -d); trap 'rm -rf "$TMP"' EXIT
killed=0; total=0; noop=0
for t in tools/swhdbase/test_pmcs_movie_slots.cpp tools/swhdbase/pmcs-handheld/check_dsp.cpp; do  # baselines must pass
  clang++ -std=c++20 -O1 -I$P -I$H "$t" -o "$TMP/base" && "$TMP/base" >/dev/null || { echo "BASELINE FAILS: $t"; exit 2; }
done
mut() {  # file sed-expr test-cpp (the file is in $P, or $H for dsp_block.h)
  local f=$1 e=$2 t=$3 d=$P
  [ "$f" = dsp_block.h ] && d=$H
  rm -rf "$TMP/m"; mkdir -p "$TMP/m"; cp $P/*.h $H/dsp_block.h "$TMP/m/"
  sed -E "$e" "$d/$f" > "$TMP/m/$f"
  if cmp -s "$d/$f" "$TMP/m/$f"; then echo "NOOP mutant ($f: $e)"; noop=$((noop+1)); return; fi
  total=$((total+1))
  if ! clang++ -std=c++20 -O1 -I"$TMP/m" "$t" -o "$TMP/t" 2>/dev/null; then
    echo "DOES NOT COMPILE (not counted as killed) $f: $e"
  elif ( "$TMP/t" >/dev/null 2>&1 ) 2>/dev/null; then
    echo "SURVIVED $f: $e"
  else killed=$((killed+1)); fi
}
S=tools/swhdbase/test_pmcs_movie_slots.cpp
mut h264_callback_slots.h 's/kCallbackArgumentOffset = 256/kCallbackArgumentOffset = 128/' $S
mut h264_callback_slots.h 's/kCallbackArgumentBytes = 192/kCallbackArgumentBytes = 176/' $S
# (work_size >= offset would be an equivalent mutant: (256-256)/192 = 0 either way)
mut h264_callback_slots.h 's/^( *): 0;$/\1: 1;/' $S
mut h264_callback_slots.h 's/return frame_index % slots;/return frame_index < slots ? frame_index : slots - 1;/' $S
mut h264_callback_slots.h 's/slot \* kCallbackArgumentBytes/(slot + 1) * kCallbackArgumentBytes/' $S
mut h264_callback_slots.h 's/\/ kCallbackArgumentBytes$/\/ kCallbackArgumentBytes + 1/' $S
D=tools/swhdbase/pmcs-handheld/check_dsp.cpp
mut dsp_block.h 's/<< \(ps \& 15\)/<< (ps \& 7)/' $D
mut dsp_block.h 's/code-16/code-15/' $D
mut dsp_block.h 's/ \+ 1024;/;/' $D
mut dsp_block.h 's/value>>11/value>>12/' $D
mut dsp_block.h 's/\(i \& 1\) \? \(byte \& 15\) : \(byte >> 4\)/(i \& 1) ? (byte >> 4) : (byte \& 15)/' $D
mut dsp_block.h 's/older=newer;/older=older;/' $D
mut dsp_block.h 's/-32768,32767/-32767,32767/' $D
echo "killed $killed/$total"
[ $killed = $total ] && [ $noop = 0 ]
