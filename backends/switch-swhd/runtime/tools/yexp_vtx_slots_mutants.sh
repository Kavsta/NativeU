#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base yexpcanon) Mutants of the decompiler's semantic slot lookup (LatteDecompiler_VertexInputSlot and its call
# sites): each must make runtime/tools/yexp_vtx_slots_test.cpp fail.
#   runtime/tools/yexp_vtx_slots_mutants.sh [workdir] [jobs]   (run from the repository root)
# Each mutant compiles its own copy of runtime/third_party/cemu (12 sources, no MSL) with the test, as
# tools/switch/dksh_cache's cemu_latte_host does.
set -u
W=${1:-$(mktemp -d)}; J=${2:-8}; mkdir -p "$W"
C=runtime/third_party/cemu; T=runtime/tools/yexp_vtx_slots_test.cpp
[ -f "$T" ] || { echo "run from the repository root"; exit 2; }
build() {  # cemu copy, output binary
  local c=$1 out=$2 objs=()
  mkdir -p "$out.o"
  while IFS= read -r s; do
    objs+=("$out.o/$(echo "$s" | tr / _).o")
  done < <(cd "$c" && find . -name '*.cpp' ! -name 'LatteDecompilerEmitMSL*.cpp' | sort)
  (cd "$c" && find . -name '*.cpp' ! -name 'LatteDecompilerEmitMSL*.cpp' | sort) | \
    xargs -P "$J" -I{} sh -c 'o="$3/$(echo "$4" | tr / _).o"; c++ -std=gnu++20 -O1 -w -DENABLE_OPENGL=1 -include "$1/cemu_shim.h" -I "$1" -I "$1/Cafe" -I "$2/runtime/third_party/fmt/include" -I "$2/runtime/src" -c "$1/$4" -o "$o"' \
      _ "$c" "$PWD" "$out.o" {} || return 1
  c++ -std=gnu++20 -O1 -DENABLE_OPENGL=1 -include "$c/cemu_shim.h" -Wno-unused-parameter -I "$c" -I "$c/Cafe" \
    -I runtime/third_party/fmt/include -I runtime/src "$T" "${objs[@]}" -o "$out" 2>/dev/null
}
rm -rf "$W/ok"; cp -R "$C" "$W/ok"
build "$W/ok" "$W/ok.bin" && "$W/ok.bin" >/dev/null || { echo "the test fails unmutated"; exit 3; }
D=Cafe/HW/Latte/LegacyShaderDecompiler
# file | old => new (literal, first occurrence; \n and \t as escapes)
mutants=(
  "$D/LatteDecompiler.h|		if ((cleared >> f) & 1)\n			continue;\n => "
  "$D/LatteDecompiler.h|const uint32 cleared = contextRegisters[0xA238]; => const uint32 cleared = contextRegisters[0xA239];"
  "$D/LatteDecompiler.h|for (sint32 f = 0; f < 32; f++)\n	{\n		if ((cleared => for (sint32 f = 0; f < 31; f++)\n	{\n		if ((cleared"
  "$D/LatteDecompiler.h|	return -1;\n} => 	return 0;\n}"
  "$D/LatteDecompiler.h|if ((cleared >> f) & 1) => if ((cleared >> f) & 1 && cleared != 0xFFFFFFFF)"
  "$D/LatteDecompiler.h|if (contextRegisters[0xA0E0 + f] == semanticId) => if ((contextRegisters[0xA0E0 + f] & 0xF) == (semanticId & 0xF))"
  "$D/LatteDecompilerEmitGLSL.cpp|LatteDecompiler_VertexInputSlot(shaderContext->contextRegisters, attrib.semanticId);\n	if (attributeShaderLoc < 0) => LatteDecompiler_VertexInputSlot(shaderContext->contextRegisters, attrib.semanticId);\n	if (attributeShaderLoc < -1)"
  "$D/LatteDecompilerEmitGLSL.cpp|LatteDecompiler_VertexInputSlot(shaderContext->contextRegisters, attrib.semanticId); => LatteDecompiler_VertexInputSlot(shaderContext->contextRegisters, attrib.semanticId ^ 1);"
  "$D/LatteDecompilerAnalyzer.cpp|LatteDecompiler_VertexInputSlot(shaderContext->contextRegisters, bufferGroup.attrib[i].semanticId); => [&]{ for (sint32 f = 0; f < 32; f++) if (shaderContext->contextRegisters[mmSQ_VTX_SEMANTIC_0 + f] == bufferGroup.attrib[i].semanticId) return f; return -1; }();"
  "$D/LatteDecompiler.cpp|slot >= 0)\n				unfilled => slot > 0)\n				unfilled"
  "$D/LatteDecompiler.cpp|if (!fetchShader || cleared == 0) => if (!fetchShader)"
)
caught=0; total=0
for i in "${!mutants[@]}"; do
  e=${mutants[$i]}; f=${e%%|*}; r=${e#*|}
  total=$((total+1)); rm -rf "$W/m$i"; cp -R "$C" "$W/m$i"
  python3 -I -c 'import sys; o,n=sys.argv[1].split(" => ",1); u=lambda x: x.replace("\\n","\n").replace("\\t","\t"); o,n=u(o),u(n); p=sys.argv[2]; s=open(p).read(); assert o in s, "pattern"; open(p,"w").write(s.replace(o,n,1))' "$r" "$W/m$i/$f" 2>/dev/null || { echo "mutant $i: pattern did not apply: $e"; continue; }
  if ! build "$W/m$i" "$W/m$i.bin" 2>/dev/null; then echo "mutant $i: does not build (not counted): $e"; continue; fi
  if "$W/m$i.bin" >/dev/null 2>&1; then echo "mutant $i SURVIVED: $e"; else caught=$((caught+1)); fi
done
echo "mutants caught $caught of $total"
[ $caught = $total ]
