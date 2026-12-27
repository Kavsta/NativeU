// nxpadref: overlay text rasteriser + line store (nx/overlay_text.h), synthetic data.
#include "nx/overlay_text.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

using namespace nwii::nx::overlay;

static int g_fail = 0;
#define CHECK(c) do { if (!(c)) { std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, #c); ++g_fail; } } while (0)

int main() {
    // 'A' row 0 = 0x0C: bits 2,3 set -> pixels x 2..3 lit (scale 2 -> x 4..7), x 0..3 background
    CHECK(glyph('A')[0] == 0x0C);
    CHECK(glyph('\x01') == glyph('?'));  // unprintable -> '?'
    constexpr uint32_t W = 64, H = kStripH;
    std::vector<uint8_t> img(W * H * 4, 0xAB);
    char lines[kLines][kCols + 1]{};
    std::snprintf(lines[1], sizeof lines[1], "A");
    std::snprintf(lines[2], sizeof lines[2], "!A");
    render(img.data(), W, W, H, lines, kLines);
    auto px = [&](uint32_t x, uint32_t y) { return &img[(size_t{y} * W + x) * 4]; };
    const uint32_t y1 = 2 + kLineH;  // line 1 top
    CHECK(px(0, y1)[0] == 8 && px(0, y1)[3] == 255);           // background
    CHECK(px(4, y1)[0] == 235 && px(7, y1 + 1)[1] == 235);      // lit, white
    CHECK(px(3, y1)[0] == 8 && px(8, y1)[0] == 8);              // neighbours unlit
    const uint32_t y2 = 2 + 2 * kLineH;                          // "!A": 'A' in column 1, red
    CHECK(px(16 + 4, y2)[0] == 255 && px(16 + 4, y2)[1] == 70);
    CHECK(px(0, 0)[0] == 8);                                     // every byte rewritten
    for (size_t i = 3; i < img.size(); i += 4) CHECK(img[i] == 255);
    // 80 columns fill 1280 px exactly at scale 2
    CHECK(kCols * 8 * kScale == 1280);
    // store: version moves only on a change; long text truncated
    Store s;
    char out[kLines][kCols + 1];
    const uint64_t v0 = s.copy(out);
    s.set(0, "x");
    const uint64_t v1 = s.copy(out);
    s.set(0, "x");
    CHECK(v1 == v0 + 1 && s.copy(out) == v1);
    std::string big(200, 'z');
    s.set(3, big.c_str());
    s.copy(out);
    CHECK(std::strlen(out[3]) == size_t(kCols));
    s.set(9, "ignored");
    // best6b build tag at the start of line 0
    char t[kCols + 8];
    tagged(t, sizeof t, "6b 3c443c4f", "PAD hid=0000");
    CHECK(std::strcmp(t, "[6b 3c443c4f] PAD hid=0000") == 0);
    tagged(t, sizeof t, "", "PAD");
    CHECK(std::strcmp(t, "PAD") == 0);
    tagged(t, sizeof t, nullptr, "PAD");
    CHECK(std::strcmp(t, "PAD") == 0);
    tagged(t, 6, "6b", "PAD hid");
    CHECK(std::strcmp(t, "[6b] ") == 0);
    s.set(0, t);
    // nxcard: glyph_runs = the same lit pixels as the bitmap, as horizontal runs (SDL_RenderDebugText on the shim)
    for (int c = 0x20; c <= 0x7E; ++c) {
        GlyphRun runs[32];
        const int n = glyph_runs(char(c), runs);
        uint8_t rebuilt[8] = {};
        bool ok = n <= 32;
        for (int i = 0; ok && i < n; ++i) {
            ok = runs[i].y < 8 && runs[i].len >= 1 && runs[i].x + runs[i].len <= 8;
            for (int k = 0; ok && k < runs[i].len; ++k) rebuilt[runs[i].y] |= uint8_t(1u << (runs[i].x + k));
        }
        CHECK(ok);
        CHECK(std::memcmp(rebuilt, glyph(char(c)), 8) == 0);
    }
    { GlyphRun r[32]; CHECK(glyph_runs(' ', r) == 0); CHECK(glyph_runs('I', r) > 0); }
    std::printf(g_fail ? "nx_overlay_text_test FAILED\n" : "nx_overlay_text_test ok\n");
    return g_fail ? 1 : 0;
}
