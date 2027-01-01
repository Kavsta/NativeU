#!/bin/bash
# SPDX-License-Identifier: MPL-2.0
# (swhd-base stubaudit) Host test (ASan+UBSan) of gfx/deko/latte_exact.h; --mutate: the mutants below must fail it.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
tmp=$(mktemp -d "${TMPDIR:-/tmp}/latteexact.XXXXXX"); trap 'rm -rf "$tmp"' EXIT
build() {  # $1 source tree with gfx/deko/, $2 output, [$3 extra flags]
  ${CXX:-clang++} -std=c++20 -O1 -g -Wall -Wextra -Werror ${3:-} -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$1" "$here/test_latte_exact.cpp" -o "$2"
}
build "$root/runtime/src" "$tmp/t"; "$tmp/t"
[ "${1:-}" = --mutate ] || exit 0
killed=0; total=0
mkdir -p "$tmp/m/gfx/deko"
while IFS='^' read -r name old new; do
  [ -z "$name" ] && continue
  total=$((total + 1))
  cp "$root/runtime/src/gfx/deko/latte_exact.h" "$tmp/m/gfx/deko/"
  python3 -I -c 'import sys; o, n = (a.replace("\\n", "\n") for a in sys.argv[2:4]); s=open(sys.argv[1]).read(); assert s.count(o)==1, "STALE"; open(sys.argv[1],"w").write(s.replace(o, n))' \
    "$tmp/m/gfx/deko/latte_exact.h" "$old" "$new" || { echo "STALE $name"; continue; }
  if build "$tmp/m" "$tmp/mt" "-Wno-unused-parameter -Wno-unused-variable -Wno-unused-but-set-variable" 2>/dev/null && "$tmp/mt" >/dev/null 2>&1; then echo "SURVIVED $name"; else killed=$((killed + 1)); fi
done <<'M'
word any value^return v && !strcmp(v, "1");^return v && *v;
legacy 4 exact^    default: return kClampToBorder;^    case 4: return kClamp;\n    default: return kClampToBorder;
legacy 5 border^    case 3: case 5: case 7: return kMirrorClampToEdge;^    case 3: case 7: return kMirrorClampToEdge;
exact 4 border^                                  kClamp,  kMirrorClamp,^                                  kClampToBorder,  kMirrorClamp,
exact 5 legacy^                                  kClamp,  kMirrorClamp,^                                  kClamp,  kMirrorClampToEdge,
exact 7 edge^kClampToBorder, kMirrorClampToBorder};^kClampToBorder, kMirrorClampToEdge};
exact 3 edge^kClampToEdge, kMirrorClampToEdge,^kClampToEdge, kClampToEdge,
wrap ignores exact^return exact ? wrap_exact(clamp) : wrap_legacy(clamp);^return wrap_legacy(clamp);
wrap always exact^return exact ? wrap_exact(clamp) : wrap_legacy(clamp);^return wrap_exact(clamp);
reads border from 3^return (clamp & 7) >= 4; }^return (clamp & 7) >= 3; }
reads border z missed^ || clamp_reads_border(clamp_z(w0));^;
clamp_y shift^return (w0 >> 3) & 7; }^return (w0 >> 4) & 7; }
clamp_z shift^return (w0 >> 6) & 7; }^return (w0 >> 7) & 7; }
mip shift^return (w0 >> 17) & 3; }^return (w0 >> 15) & 3; }
aniso shift^return (w0 >> 19) & 7; }^return (w0 >> 18) & 7; }
border shift^return (w0 >> 22) & 3; }^return (w0 >> 23) & 3; }
border register type^constexpr uint32_t kBorderRegister = 3;^constexpr uint32_t kBorderRegister = 2;
border reg ps base^stage == 0 ? 0x2980u : 0x2900u;^stage == 0 ? 0x2980u : 0x2904u;
border reg vs base^stage == 0 ? 0x2980u^stage == 0 ? 0x2900u
border reg gs base^stage == 2 ? 0x2A00u^stage == 2 ? 0x2980u
border reg stride^return base + samplerIndex * 4;^return base + samplerIndex * 3;
aniso cap low (r >= 5 is equivalent: 1 << 4 = 16)^return r >= 4 ? 16 : 1 << r;^return r >= 3 ? 16 : 1 << r;
aniso off by one^return r >= 4 ? 16 : 1 << r;^return r >= 4 ? 16 : 2 << r;
aniso game ignores word^const int g = gameOn ? game_aniso(w0) : 1;^const int g = game_aniso(w0);
aniso min^return g > user ? g : user;^return g < user ? g : user;
point exact height^const uint32_t v = exact ? reg >> 16 : reg & 0xFFFF;^const uint32_t v = reg & 0xFFFF;
point old width^const uint32_t v = exact ? reg >> 16 : reg & 0xFFFF;^const uint32_t v = reg >> 16;
point zero^return p == 0 ? 0.125f : p;^return p;
line scale^return v ? float(v) / 8.0f : 1.0f;^return v ? float(v) / 16.0f : 1.0f;
line zero^return v ? float(v) / 8.0f : 1.0f;^return float(v) / 8.0f;
line high half^const uint32_t v = reg & 0xFFFF;^const uint32_t v = reg;
line loop missed^prim == 2 || prim == 3 || prim == 0x12;^prim == 2 || prim == 3;
line strip missed^prim == 2 || prim == 3 || prim == 0x12;^prim == 2 || prim == 0x12;
census samplers^    c[kCensusSamplers]++;^
census border needs reads^if (reads_border(w0) && border_from_registers(w0)) {^if (border_from_registers(w0)) {
census border set any^if (border[0] | border[1] | border[2] | border[3]) c^if (border[0] | border[1] | border[2]) c
census border set always^if (border[0] | border[1] | border[2] | border[3]) c^if (true) c
census wrap^if (wrap_differs(w0)) c[kCensusWrapDiffers]++;^
census aniso^if (max_aniso_ratio(w0)) c[kCensusAnisoGame]++;^
census lod no mip check^if (mip_filter(w0) && (w1 & 0x3FF)^if ((w1 & 0x3FF)
census lod compare^(w1 & 0x3FF) > ((w1 >> 10) & 0x3FF)^(w1 & 0x3FF) >= ((w1 >> 10) & 0x3FF)
census draws^    c[kCensusDraws]++;^
census point any prim^if (prim == 1 && (r[kPaSuPointSize]^if ((r[kPaSuPointSize]
census line^if (line_prim(prim) && line_width(r[kPaSuLineCntl]) != 1.0f)^if (line_prim(prim))
census back culled ignored^if (tri && !backCulled && (back != front^if (tri && (back != front
census back values ignored^(back && (r[kPaSuPolyBackScale] != r[kPaSuPolyFrontScale] ||^(false && (r[kPaSuPolyBackScale] != r[kPaSuPolyFrontScale] ||
census back offset ignored^ ||\n                                                   r[kPaSuPolyBackOffset] != r[kPaSuPolyFrontOffset]))))^))))
census back culled bit^backCulled = (sc >> 1) & 1;^backCulled = sc & 1;
census alpha mask^if (r[kDbAlphaToMask] & 1) c^if (r[kDbAlphaToMask]) c
census ucp mask^if (clip & 0x3F) c^if (clip & 0x7F) c
census zclip^if (((clip >> 26) & 1) != ((clip >> 27) & 1)) c^if ((clip >> 26) & 1) c
census tri filter off^const bool tri = prim >= 4 && !line_prim(prim);^const bool tri = true;
census tri from 5^const bool tri = prim >= 4 && !line_prim(prim);^const bool tri = prim >= 5 && !line_prim(prim);
census clamp sign^(r[kPaSuPolyClamp] & 0x7FFFFFFFu)^r[kPaSuPolyClamp]
census clamp front^if (tri && front && (r[kPaSuPolyClamp]^if (tri && (r[kPaSuPolyClamp]
names order^"smp_border_register", "smp_border_register_set",^"smp_border_register_set", "smp_border_register",
M
echo "mutants: $killed of $total killed"; [ $killed = $total ]
