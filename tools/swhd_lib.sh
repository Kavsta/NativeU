#!/bin/bash
# swhd_lib.sh - build the SWHD CPU tier's game module (macyoshi-swhdcpu 2026-12-31; runtime/swhd_cpu.h).
#
#   tools/swhd_lib.sh GEN_DIR OUT_DYLIB [JOBS]
#
# GEN_DIR  output of swhd-base `tools/recomp/recomp.py --title <t> <rpx> GEN_DIR` (code_*.c, table.c, funcs.h)
# OUT      the dylib; the exe loads it with NWIIU_SWHD_CPU=1 (path NWIIU_SWHD_LIB, default swhd-game.dylib next to
#          the exe). Its symbols from the exe (nwii_swhd_*) resolve at load time (-undefined dynamic_lookup).
# SWHD_EXE=<exe>: also check that the exe exports every symbol the module takes from it (an LTO exe that dropped
#          them fails at dlopen with "symbol not found in flat namespace"); rc 3 when one is missing.
# Objects go to OUT.obj/ (kept: a re-run compiles only what changed). The module is game-derived: local only,
# never committed or shipped.
set -euo pipefail
GEN="${1:?GEN_DIR}"; OUT="${2:?OUT_DYLIB}"; JOBS="${3:-$(sysctl -n hw.ncpu 2>/dev/null || nproc)}"
HERE="$(cd "$(dirname "$0")" && pwd)"; SWHD="$HERE/../nWiiURuntime/swhd"
[ -f "$GEN/table.c" ] && [ -f "$GEN/funcs.h" ] || { echo "swhd_lib: $GEN is not a recomp.py output" >&2; exit 2; }
OBJ="$OUT.obj"; mkdir -p "$OBJ"
python3 -I "$HERE/swhd_glue.py" "$GEN" "$OBJ/swhd_glue.c"
CC="${CC:-clang}"
FLAGS=(-O3 -ffp-contract=off -fno-strict-aliasing -fwrapv -w -fPIC -DNWIIU_SWHD=1 -I"$SWHD" -I"$GEN")
export CC SWHD GEN; export FLAGS_STR="${FLAGS[*]}"
# data import page constants -> NativeU slots (swhd_glue.py --rewrite): those files compile from rewritten copies
python3 -I "$HERE/swhd_glue.py" --rewrite "$GEN" "$OBJ/rw" > "$OBJ/rw.tsv"
srcs=()
for s in "$GEN"/code_*.c; do
  r=$(awk -F'\t' -v s="$s" '$1==s{print $2}' "$OBJ/rw.tsv"); srcs+=("${r:-$s}")
done
srcs+=("$GEN/table.c" "$OBJ/swhd_glue.c" "$SWHD/swhd_rt.c")
t0=$(date +%s)
export OBJ
# one source per call: the file comes as $1 (macOS xargs -I caps the command at 255 bytes)
printf '%s\n' "${srcs[@]}" | xargs -P "$JOBS" -n 1 bash -c '
  s="$1"; o="$OBJ/$(basename "$s" .c).o"
  read -r -a F <<< "$FLAGS_STR"
  if [ ! -f "$o" ] || [ "$s" -nt "$o" ] || [ "$SWHD/ppc.h" -nt "$o" ] || [ "$SWHD/recomp_table.h" -nt "$o" ] || [ "$SWHD/guest_addr.h" -nt "$o" ] || [ "$GEN/funcs.h" -nt "$o" ]; then
    "$CC" "${F[@]}" -c "$s" -o "$o.tmp" && mv "$o.tmp" "$o" || { echo "swhd_lib: compile failed: $s" >&2; exit 255; }
  fi' _
objs=(); for s in "${srcs[@]}"; do objs+=("$OBJ/$(basename "$s" .c).o"); done
"$CC" -dynamiclib -undefined dynamic_lookup -o "$OUT.tmp" "${objs[@]}" && mv "$OUT.tmp" "$OUT"
echo "swhd_lib: $OUT ($(du -h "$OUT" | cut -f1)) from ${#srcs[@]} sources in $(( $(date +%s) - t0 )) s"
if [ -n "${SWHD_EXE:-}" ]; then
  [ -f "$SWHD_EXE" ] || { echo "swhd_lib: SWHD_EXE $SWHD_EXE is not a file" >&2; exit 3; }
  missing=$(comm -23 <(nm -u "$OUT" | sed 's/^ *//' | grep '^_nwii_swhd_' | sort -u) <(nm -gU "$SWHD_EXE" | awk '{print $3}' | sort -u))
  [ -z "$missing" ] || { echo "swhd_lib: $SWHD_EXE does not export: $missing" >&2; exit 3; }
  echo "swhd_lib: $SWHD_EXE exports every nwii_swhd_* symbol the module needs"
fi
