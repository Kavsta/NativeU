#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# Mutants of runtime/src/gfx/deko/strict_mul.h: each must make runtime/tools/yexp_strict_mul_test.cpp fail.
#   runtime/tools/yexp_strict_mul_mutants.sh BUILD_DIR [workdir]   (run from the repository root)
# BUILD_DIR: a CMake build of tools/switch/dksh_cache with libcemu_latte_host.a built
# (cmake --build BUILD_DIR --target yexp_strict_mul_test).
set -u
B=${1:?build dir}; W=${2:-$(mktemp -d)}; mkdir -p "$W/m"
H=runtime/src/gfx/deko/strict_mul.h; T=runtime/tools/yexp_strict_mul_test.cpp; C=runtime/third_party/cemu
[ -f "$H" ] || { echo "run from the repository root"; exit 2; }
[ -f "$B/libcemu_latte_host.a" ] || { echo "no $B/libcemu_latte_host.a"; exit 2; }
build() {  # include dir with strict_mul.h, output
  c++ -std=gnu++20 -O1 -DENABLE_OPENGL=1 -include "$C/cemu_shim.h" -Wno-unused-parameter -I "$1" -I "$C" -I "$C/Cafe" \
    -I runtime/third_party/fmt/include -I runtime/src "$T" "$B/libcemu_latte_host.a" -o "$2" 2>/dev/null
}
build "$(dirname "$H")" "$W/ok" && "$W/ok" >/dev/null || { echo "the test fails unmutated"; exit 3; }
# literal replacements (old => new), one per mutant
mutants=(
  'if (!strcmp(v, "1") || !strcmp(v, "all")) return kStrictMulAll; => if (!strcmp(v, "all")) return kStrictMulAll;'
  'if (!strcmp(v, "1") || !strcmp(v, "all")) return kStrictMulAll; => if (!strcmp(v, "1")) return kStrictMulAll;'
  'if (!strcmp(v, "ps")) return kStrictMulPixel; => if (!strcmp(v, "ps")) return kStrictMulAll;'
  'if (!strcmp(v, "vs")) return kStrictMulVertex; => if (!strcmp(v, "vs")) return kStrictMulPixel;'
  '    return kStrictMulOff;\n} =>    return kStrictMulAll;\n}'
  'if (!v) return kStrictMulOff; => if (!v) return kStrictMulAll;'
  'return (mode & (vertex ? kStrictMulVertex : kStrictMulPixel)) != 0; => return mode != 0;'
  'vertex ? kStrictMulVertex : kStrictMulPixel => vertex ? kStrictMulPixel : kStrictMulVertex'
  'return strict ? (fmz ? 0x6A09E667F3BCC909ull : 0xB0E5A17D1C3F9E27ull) : 0; => return 0;'
  'return strict ? (fmz ? 0x6A09E667F3BCC909ull : 0xB0E5A17D1C3F9E27ull) : 0; => return strict ? (fmz ? 0x6A09E667F3BCC909ull : 0xB0E5A17D1C3F9E27ull) : 1;'
  'static const uint8_t mode = strict_mul_parse => const uint8_t mode = strict_mul_parse'
  'strict_mul_parse(getenv("YEXP_STRICT_MUL")) => strict_mul_parse(getenv("WWHD_STRICT_MUL"))'
)
caught=0; total=0
for i in "${!mutants[@]}"; do
  e=${mutants[$i]}
  total=$((total+1)); mkdir -p "$W/m/$i"
  python3 -I -c 'import sys; o,n=sys.argv[1].split(" => ",1); o=o.replace("\\n","\n"); n=n.replace("\\n","\n"); s=open(sys.argv[2]).read(); sys.stdout.write(s.replace(o,n,1))' "$e" "$H" > "$W/m/$i/strict_mul.h" || { echo "mutant $i: rewrite failed"; continue; }
  if cmp -s "$H" "$W/m/$i/strict_mul.h"; then echo "mutant $i: pattern did not apply: $e"; continue; fi
  # a mutant counts as caught only when it builds and the test then fails
  if ! build "$W/m/$i" "$W/m/$i/t"; then echo "mutant $i: does not build (not counted): $e"; continue; fi
  if "$W/m/$i/t" >/dev/null 2>&1; then echo "mutant $i SURVIVED: $e"; else caught=$((caught+1)); fi
done
echo "mutants caught $caught of $total"
[ $caught = $total ]
