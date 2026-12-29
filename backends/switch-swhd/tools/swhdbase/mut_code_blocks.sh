#!/bin/bash
# SPDX-License-Identifier: LicenseRef-TBD-by-USER
# (swhd-base port, licence TBD by USER; from NativeU mut_nx_code_blocks.sh, ours) mutants of yexp_code_blocks.h and the
# asm stub in yexp_code_blocks_switch.cpp against tools/swhdbase/test_code_blocks.cpp.
# Each mutant edits a scratch copy (the tree is never touched), builds the host test and runs it; a mutant is caught
# when the build or the test fails. Usage: tools/swhdbase/mut_code_blocks.sh [repo root]  (CXX overrides c++)
set -u
ROOT=${1:-$(cd "$(dirname "$0")/../.." && pwd)}
CXX=${CXX:-c++}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
mkdir -p "$W/runtime/src/yexp" "$W/tools/swhdbase"
H=runtime/src/yexp/yexp_code_blocks.h S=runtime/src/yexp/yexp_code_blocks_switch.cpp T=tools/swhdbase/test_code_blocks.cpp
reset() { cp "$ROOT/$H" "$W/$H"; cp "$ROOT/$S" "$W/$S"; cp "$ROOT/$T" "$W/$T"; }
build_run() { "$CXX" -std=c++20 -O0 -I"$W/runtime/src" "$W/$T" -o "$W/t" 2>/dev/null && "$W/t" "$W/$S" >/dev/null 2>&1; }
reset; build_run || { echo "baseline fails"; exit 2; }
caught=0 missed=0
# file@@from@@to   (python str.replace, first occurrence; @@ never appears in C++)
nomatch=0
while IFS= read -r line; do
  [ -z "$line" ] && continue
  f=${line%%@@*}; rest=${line#*@@}; from=${rest%%@@*}; to=${rest#*@@}
  reset
  case $f in H) f=$H;; S) f=$S;; esac
  python3 -I - "$W/$f" "$from" "$to" <<'EOF' || { echo "no match: $from"; nomatch=$((nomatch+1)); continue; }
import sys
p, a, b = sys.argv[1], sys.argv[2], sys.argv[3]
s = open(p).read()
if a not in s: sys.exit(1)
open(p, 'w').write(s.replace(a, b, 1))
EOF
  if build_run; then missed=$((missed+1)); echo "MISSED: $f: $from -> $to"; else caught=$((caught+1)); fi
done <<'MUT'
H@@std::strcmp(mode, "1") == 0 ||@@std::strcmp(mode, "x1") == 0 ||
H@@std::strcmp(mode, "hot") == 0@@std::strcmp(mode, "ho") == 0
H@@w.bad = true;@@w.bad = false;
H@@v > 0 && v <= 1024@@v <= 1024
H@@v > 0 && v <= 1024@@v > 0 && v < 1024
H@@(in.text_va & (kPage - 1)) != 0@@(in.text_va & (kPage - 1)) == 1
H@@in.text.addr != in.text_va@@in.text.addr < in.text_va
H@@(in.text.perm & kPermRx) != kPermRx@@(in.text.perm & kPermX) == 0
H@@(in.text.perm & kPermW) != 0@@false
H@@in.text.type != kTypeModuleCodeStatic && in.text.type != kTypeModuleCodeMutable@@in.text.type != kTypeModuleCodeMutable
H@@in.text.type != kTypeModuleCodeStatic && in.text.type != kTypeModuleCodeMutable@@in.text.type == kTypeCodeStatic && false
H@@if (!in.have_proc)@@if (false)
H@@in.hot_end <= in.text_va@@in.hot_end < in.text_va
H@@in.hot_end > in.text.end()@@in.hot_end > in.text.end() + kBlock
H@@std::min(align_up(in.hot_end, kBlock), in.text.end())@@align_up(in.hot_end, kBlock)
H@@std::min(align_up(in.hot_end, kBlock), in.text.end())@@std::min(align_up(in.hot_end, kPage), in.text.end())
H@@if (size > in.max_bytes)@@if (size >= in.max_bytes)
H@@first_block + kBlock > end@@first_block > end
H@@if (in.heap_base == 0)@@if (false)
H@@(in.heap_first.attr & kAttrBorrowed) == 0@@false
H@@in.heap_first.end() < in.heap_base + size@@in.heap_first.end() < in.heap_base
H@@in.heap_first.addr > in.heap_base@@false
H@@p.lead = in.text_va & (kBlock - 1);@@p.lead = in.text_va & (kPage - 1);
H@@p.alloc_bytes = p.lead + size + kPage;@@p.alloc_bytes = p.lead + size;
H@@p.blocks = (align_down(end, kBlock) - first_block) / kBlock;@@p.blocks = (end - first_block) / kBlock + 1;
H@@p.old_src = in.heap_base;@@p.old_src = in.heap_first.addr;
H@@return raw + p.lead;@@return raw;
H@@((copy - p.va) & (kBlock - 1)) == 0@@((copy - p.va) & (kPage - 1)) == 0
H@@return {proc, 0, p.va, p.old_src, copy, p.size, kPermRx}; }@@return {proc, 0, p.va, copy, p.old_src, p.size, kPermRx}; }
H@@return {proc, 0, p.va, copy, p.old_src, p.size, kPermRx}; }@@return {proc, 0, p.va, p.old_src, copy, p.size, kPermRx}; }
H@@if (uint32_t rc = svc('U', false)) return rc;@@svc('U', false);
H@@if (rc == 0) return 0;@@if (rc != 0) return 0;
H@@if (svc('U', true)) { note('B'); return 0xFFFFFFFFu; }@@svc('U', true);
H@@if (svc('M', false)) { note('B'); return 0xFFFFFFFFu; }@@svc('M', false);
H@@if (svc('P', false)) { note('B'); return 0xFFFFFFFFu; }@@svc('P', false);
H@@t.wrong_rc == 0) return "FAIL";@@t.wrong_rc != 0) return "FAIL";
H@@t.v_second != 2@@t.v_second != 3
H@@if (emulator && t.v_swapped == 1 && t.v_after_wrong == 1)@@if (emulator && t.v_swapped == 1)
H@@if (emulator && t.v_swapped == 1 && t.v_after_wrong == 1)@@if (t.v_swapped == 1 && t.v_after_wrong == 1)
S@@"    cbnz w0, 2f\n"@@"    cbnz w0, 8f\n"
S@@"    ldr  x2, [x19, #24]\n"@@"    ldr  x2, [x19, #16]\n"
S@@"    cbz  w0, 9f\n"@@"    cbnz w0, 9f\n"
S@@"    svc  #0x73\n"@@"    svc  #0x74\n"
S@@"    mov  w0, w20\n"@@"    mov  w0, #0\n"
S@@"    ldr  x3, [x19, #40]\n"@@"    ldr  x3, [x19, #32]\n"
S@@"    cbnz w0, 9f\n"@@"    cbz  w0, 9f\n"
H@@kDefaultMaxBytes = uint64_t{64} << 20@@kDefaultMaxBytes = uint64_t{32} << 20
H@@in.heap_first.end() < in.heap_base + size@@in.heap_first.end() < in.heap_base + kBlock
MUT
echo "mut_code_blocks: caught=$caught missed=$missed"
echo "no match: $nomatch"
[ "$missed" = 0 ] && [ "$nomatch" = 0 ]
