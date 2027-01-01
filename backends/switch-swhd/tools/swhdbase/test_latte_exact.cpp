// SPDX-License-Identifier: MPL-2.0
// (swhd-base stubaudit) host test of runtime/src/gfx/deko/latte_exact.h: sampler wrap / border / anisotropy, point and
// line sizes, the state census. Synthetic register values only.
#include <cstdio>
#include <cstring>

#include "gfx/deko/latte_exact.h"

namespace le = gfxdk::latte_exact;
static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        g_checks++;                                                      \
        if (!(c)) {                                                      \
            g_fail++;                                                    \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                \
    } while (0)

static uint32_t w0(uint32_t cx, uint32_t cy, uint32_t cz, uint32_t mip, uint32_t aniso, uint32_t border) {
    return cx | cy << 3 | cz << 6 | mip << 17 | aniso << 19 | border << 22;
}

int main() {
    // ---- words
    CHECK(le::word_on("1"));
    CHECK(!le::word_on("0"));
    CHECK(!le::word_on(nullptr));
    CHECK(!le::word_on("11"));
    CHECK(!le::word_on(""));

    // ---- wrap: the old table exactly as before (gfx/gl)
    const uint32_t legacy[8] = {le::kRepeat,       le::kMirroredRepeat, le::kClampToEdge,   le::kMirrorClampToEdge,
                                le::kClampToBorder, le::kMirrorClampToEdge, le::kClampToBorder, le::kMirrorClampToEdge};
    const uint32_t exact[8] = {le::kRepeat, le::kMirroredRepeat, le::kClampToEdge,   le::kMirrorClampToEdge,
                               le::kClamp,  le::kMirrorClamp,    le::kClampToBorder, le::kMirrorClampToBorder};
    for (uint32_t c = 0; c < 8; c++) {
        CHECK(le::wrap_legacy(c) == legacy[c]);
        CHECK(le::wrap_exact(c) == exact[c]);
        CHECK(le::wrap(c, false) == legacy[c]);
        CHECK(le::wrap(c, true) == exact[c]);
        CHECK(le::clamp_reads_border(c) == (c >= 4));
    }
    CHECK(le::kClamp == 4 && le::kMirrorClamp == 7 && le::kMirrorClampToBorder == 6 && le::kClampToBorder == 3);
    // only 4, 5, 7 differ
    CHECK(!le::wrap_differs(w0(0, 1, 2, 0, 0, 0)));
    CHECK(!le::wrap_differs(w0(3, 6, 0, 0, 0, 0)));
    CHECK(le::wrap_differs(w0(4, 0, 0, 0, 0, 0)));
    CHECK(le::wrap_differs(w0(0, 5, 0, 0, 0, 0)));
    CHECK(le::wrap_differs(w0(0, 0, 7, 0, 0, 0)));
    // fields
    CHECK(le::clamp_x(w0(5, 2, 7, 0, 0, 0)) == 5 && le::clamp_y(w0(5, 2, 7, 0, 0, 0)) == 2 && le::clamp_z(w0(5, 2, 7, 0, 0, 0)) == 7);
    CHECK(le::mip_filter(w0(0, 0, 0, 2, 0, 0)) == 2);
    CHECK(le::max_aniso_ratio(w0(0, 0, 0, 0, 3, 0)) == 3);
    CHECK(le::border_type(w0(0, 0, 0, 0, 0, 3)) == 3);
    CHECK(le::border_from_registers(w0(0, 0, 0, 0, 0, 3)));
    CHECK(!le::border_from_registers(w0(0, 0, 0, 0, 0, 2)));
    CHECK(!le::border_from_registers(w0(7, 7, 7, 3, 7, 1)));
    CHECK(le::reads_border(w0(0, 0, 6, 0, 0, 0)));
    CHECK(le::reads_border(w0(0, 4, 0, 0, 0, 0)));
    CHECK(!le::reads_border(w0(3, 2, 1, 0, 0, 3)));
    // the stage's border registers (LatteReg.h TD_*_SAMPLER0_BORDER_RED, 4 words per sampler)
    CHECK(le::border_reg(1, 0) == 0x2900);
    CHECK(le::border_reg(1, 17) == 0x2900 + 68);
    CHECK(le::border_reg(0, 0) == 0x2980);
    CHECK(le::border_reg(0, 3) == 0x298C);
    CHECK(le::border_reg(2, 0) == 0x2A00);
    CHECK(le::border_reg(2, 1) == 0x2A04);

    // ---- anisotropy: 1 << ratio, at most 16
    const int g[8] = {1, 2, 4, 8, 16, 16, 16, 16};
    for (uint32_t r = 0; r < 8; r++) CHECK(le::game_aniso(w0(0, 0, 0, 0, r, 0)) == g[r]);
    CHECK(le::aniso_level(1, w0(0, 0, 0, 0, 3, 0), false) == 1);   // word off: the user's level
    CHECK(le::aniso_level(4, w0(0, 0, 0, 0, 4, 0), false) == 4);
    CHECK(le::aniso_level(1, w0(0, 0, 0, 0, 3, 0), true) == 8);    // the game asks for more
    CHECK(le::aniso_level(16, w0(0, 0, 0, 0, 1, 0), true) == 16);  // the user's is larger
    CHECK(le::aniso_level(4, w0(0, 0, 0, 0, 0, 0), true) == 4);

    // ---- points: HEIGHT (old) / WIDTH (exact), 1/8 pixel, 0 -> 1/8
    const uint32_t ps = (24u << 16) | 8u;  // width 3, height 1
    CHECK(le::point_size(ps, false) == 1.0f);
    CHECK(le::point_size(ps, true) == 3.0f);
    CHECK(le::point_size(0, false) == 0.125f && le::point_size(0, true) == 0.125f);
    CHECK(le::point_size(8u << 16, false) == 0.125f);  // height 0
    CHECK(le::point_size(0xFFFFu << 16, true) == 65535.0f / 8.0f);
    // ---- lines
    CHECK(le::line_width(0) == 1.0f);
    CHECK(le::line_width(8) == 1.0f);
    CHECK(le::line_width(20) == 2.5f);
    CHECK(le::line_width(0xFFFF0010u) == 2.0f);  // high half ignored
    CHECK(le::line_prim(2) && le::line_prim(3) && le::line_prim(0x12));
    CHECK(!le::line_prim(1) && !le::line_prim(4) && !le::line_prim(0x11) && !le::line_prim(0x0A));

    // ---- census: samplers
    {
        uint64_t c[le::kCensusCount] = {};
        const uint32_t zero[4] = {0, 0, 0, 0}, grey[4] = {0x3F000000, 0x3F000000, 0x3F000000, 0x3F800000};
        uint32_t s[3] = {w0(6, 6, 0, 0, 0, 3), 0, 0};
        le::census_sampler(s, zero, c);  // register border, colour transparent black
        CHECK(c[le::kCensusSamplers] == 1 && c[le::kCensusBorderRegister] == 1 && c[le::kCensusBorderRegisterSet] == 0);
        le::census_sampler(s, grey, c);
        CHECK(c[le::kCensusBorderRegister] == 2 && c[le::kCensusBorderRegisterSet] == 1);
        s[0] = w0(2, 2, 2, 0, 0, 3);  // type 3 but never reads the border
        le::census_sampler(s, grey, c);
        CHECK(c[le::kCensusBorderRegister] == 2 && c[le::kCensusBorderRegisterSet] == 1 && c[le::kCensusSamplers] == 3);
        s[0] = w0(0, 0, 0, 0, 0, 3);
        const uint32_t alphaOnly[4] = {0, 0, 0, 0x3F800000};
        s[0] = w0(4, 0, 0, 0, 0, 3);
        le::census_sampler(s, alphaOnly, c);  // any non-zero word counts
        CHECK(c[le::kCensusBorderRegisterSet] == 2 && c[le::kCensusWrapDiffers] == 1);
        s[0] = w0(0, 0, 0, 0, 2, 0);
        le::census_sampler(s, zero, c);
        CHECK(c[le::kCensusAnisoGame] == 1 && c[le::kCensusWrapDiffers] == 1);
        // LOD inverted: MIN_LOD (bits 0-9) > MAX_LOD (10-19), mipmapped only
        s[0] = w0(0, 0, 0, 1, 0, 0);
        s[1] = 64u | (32u << 10);
        le::census_sampler(s, zero, c);
        CHECK(c[le::kCensusLodInverted] == 1);
        s[1] = 32u | (64u << 10);
        le::census_sampler(s, zero, c);
        CHECK(c[le::kCensusLodInverted] == 1);
        s[1] = 48u | (48u << 10);  // equal: not inverted
        le::census_sampler(s, zero, c);
        CHECK(c[le::kCensusLodInverted] == 1);
        s[0] = w0(0, 0, 0, 0, 0, 0);
        s[1] = 64u | (32u << 10);
        le::census_sampler(s, zero, c);  // no mipmapping: not inverted
        CHECK(c[le::kCensusLodInverted] == 1 && c[le::kCensusSamplers] == 9);
        CHECK(c[le::kCensusDraws] == 0);
    }
    // ---- census: draws
    {
        static uint32_t r[0x10000];
        uint64_t c[le::kCensusCount] = {};
        le::census_draw(r, 4, c);
        for (uint32_t i = 1; i < le::kCensusCount; i++) CHECK(c[i] == 0);
        CHECK(c[le::kCensusDraws] == 1);
        r[le::kPaSuPointSize] = (16u << 16) | 8u;
        le::census_draw(r, 4, c);  // not points
        CHECK(c[le::kCensusPointWh] == 0);
        le::census_draw(r, 1, c);
        CHECK(c[le::kCensusPointWh] == 1);
        r[le::kPaSuPointSize] = (8u << 16) | 8u;
        le::census_draw(r, 1, c);
        CHECK(c[le::kCensusPointWh] == 1);
        r[le::kPaSuLineCntl] = 16;
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusLineWide] == 0);
        le::census_draw(r, 3, c);
        CHECK(c[le::kCensusLineWide] == 1);
        r[le::kPaSuLineCntl] = 8;
        le::census_draw(r, 2, c);
        CHECK(c[le::kCensusLineWide] == 1);
        // polygon offset: front only + back not culled -> the back face is drawn with an offset Latte does not give it
        r[le::kPaSuScModeCntl] = 1u << 11;
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyBack] == 1);
        le::census_draw(r, 1, c);  // points: no polygon offset
        le::census_draw(r, 3, c);  // line strip
        CHECK(c[le::kCensusPolyBack] == 1);
        le::census_draw(r, 6, c);  // triangle strip
        CHECK(c[le::kCensusPolyBack] == 2);
        c[le::kCensusPolyBack] = 1;
        r[le::kPaSuScModeCntl] = (1u << 11) | 2u;  // back culled
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyBack] == 1);
        r[le::kPaSuScModeCntl] = (1u << 11) | (1u << 12);  // both, same values
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyBack] == 1);
        r[le::kPaSuPolyBackOffset] = 0x40000000;  // both, back offset differs
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyBack] == 2);
        r[le::kPaSuPolyBackOffset] = 0;
        r[le::kPaSuPolyBackScale] = 0x3F800000;  // back scale differs
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyBack] == 3);
        r[le::kPaSuPolyBackScale] = 0;
        r[le::kPaSuScModeCntl] = 1u << 12;  // back only
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyBack] == 4);
        // the offset clamp: triangles with OFFSET_FRONT and a non-zero clamp (either sign)
        r[le::kPaSuScModeCntl] = 1u << 11;
        r[le::kPaSuPolyClamp] = 0x80000000u;  // -0.0
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyClamp] == 0);
        r[le::kPaSuPolyClamp] = 0x3F000000u;
        le::census_draw(r, 1, c);  // points
        CHECK(c[le::kCensusPolyClamp] == 0);
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyClamp] == 1);
        r[le::kPaSuScModeCntl] = 1u << 12;  // back only
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusPolyClamp] == 1);
        r[le::kPaSuPolyClamp] = 0;
        c[le::kCensusPolyBack] = 4;
        r[le::kPaSuScModeCntl] = 0;
        r[le::kDbAlphaToMask] = 1;
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusAlphaToMask] == 1);
        r[le::kDbAlphaToMask] = 0xAA00;  // offsets only, off
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusAlphaToMask] == 1);
        r[le::kPaClClipCntl] = 0x20;  // UCP 5
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusUserClip] == 1);
        r[le::kPaClClipCntl] = 0x40;  // bit 6: not a UCP
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusUserClip] == 1);
        r[le::kPaClClipCntl] = 1u << 26;
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusZClipSplit] == 1);
        r[le::kPaClClipCntl] = 3u << 26;
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusZClipSplit] == 1);
        r[le::kPaClClipCntl] = 1u << 27;
        le::census_draw(r, 4, c);
        CHECK(c[le::kCensusZClipSplit] == 2);
        CHECK(c[le::kCensusSamplers] == 0);
    }
    // register offsets (LatteReg.h REGADDR / RegDefines.h)
    CHECK(le::kPaClClipCntl == 0xA204 && le::kPaSuScModeCntl == 0xA205 && le::kPaSuPointSize == 0xA280);
    CHECK(le::kPaSuLineCntl == 0xA282 && le::kDbAlphaToMask == 0xA351 && le::kPaSuPolyClamp == 0xA37F);
    CHECK(le::kPaSuPolyFrontScale == 0xA380 && le::kPaSuPolyFrontOffset == 0xA381 && le::kPaSuPolyBackScale == 0xA382 &&
          le::kPaSuPolyBackOffset == 0xA383);
    // names: one per row, distinct
    for (uint32_t i = 0; i < le::kCensusCount; i++) {
        CHECK(le::kCensusNames[i] && *le::kCensusNames[i]);
        for (uint32_t j = 0; j < i; j++) CHECK(strcmp(le::kCensusNames[i], le::kCensusNames[j]) != 0);
    }
    CHECK(!strcmp(le::kCensusNames[le::kCensusDraws], "draws"));
    CHECK(!strcmp(le::kCensusNames[le::kCensusZClipSplit], "zclip_split"));
    CHECK(!strcmp(le::kCensusNames[le::kCensusPolyClamp], "poly_offset_clamp"));
    CHECK(!strcmp(le::kCensusNames[le::kCensusBorderRegisterSet], "smp_border_register_set"));

    printf("test_latte_exact: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
