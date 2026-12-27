#include "runtime/res_scale.h"
#include "runtime/rt_scale.h"
#include "test_support.h"

namespace {
using namespace nwii::runtime::rtscale;
namespace rs = nwii::runtime::resscale;

void test_parse() {
    test::require(parse_rules(nullptr).empty(), "unset = no rules (default off)");
    test::require(parse_rules("").empty(), "empty = no rules");
    auto r = parse_rules("1024x1024:5:0.5");
    test::require(r.size() == 1 && r[0].w == 1024 && r[0].h == 1024 && r[0].fmt == 5 &&
                      r[0].down == 2 && r[0].up == 1 && r[0].usage == Usage::all,
                  "the Yoshi shadow word");
    r = parse_rules("1024x1024:0x5:0.25:color,1280x720:*:2,512X512::0.33:depth");
    test::require(r.size() == 3, "three rules");
    test::require(r[0].fmt == 5 && r[0].down == 4 && r[0].usage == Usage::color, "hex fmt, quarter, color");
    test::require(r[1].fmt == -1 && r[1].up == 2 && r[1].down == 1, "any fmt, 2x up");
    test::require(r[2].fmt == -1 && r[2].down == 3 && r[2].usage == Usage::depth, "0.33 -> 1/3, depth only");
    r = parse_rules("junk,1024x1024:5,1024x1024:5:0.4,1024x1024:5:5,1024x1024:5:0.1,0x5:5:0.5,"
                    "1024x1024:zz:0.5,1024x1024:5:0.5:bogus,-4x4:5:0.5,1024x1024:5:0.5");
    test::require(r.size() == 1 && r[0].down == 2, "malformed / unsupported factors dropped, good one kept");
    r = parse_rules("1024x1024:5:1");
    test::require(r.size() == 1 && !match(r, 1024, 1024, 5, Usage::color).changed(), "factor 1 is identity");
}

void test_match() {
    const auto r = parse_rules("1024x1024:5:0.5");
    // synthetic surfaces
    auto m = match(r, 1024, 1024, 5, Usage::color);
    test::require(m.down == 2 && m.up == 1 && m.changed(), "1024x1024 fmt 5 colour matches");
    test::require(!match(r, 1024, 1024, 0x1A, Usage::color).changed(), "same size other format untouched");
    test::require(!match(r, 1280, 720, 5, Usage::color).changed(), "other size untouched");
    test::require(!match(r, 1024, 512, 5, Usage::color).changed(), "other aspect untouched");
    test::require(match(r, 1024, 1024, 5, Usage::depth).down == 2, "D16 (fmt 5) depth of that size matches");
    test::require(!match(r, 1024, 1024, 0x11, Usage::depth).changed(), "D24S8 depth of that size untouched");
    test::require(match(r, 1024, 1024, -1, Usage::depth).down == 2, "unknown format (placeholder) follows on size");
    test::require(!match(r, 512, 512, -1, Usage::depth).changed(), "depth of other size untouched");
    const auto c = parse_rules("1024x1024:5:0.5:color");
    test::require(!match(c, 1024, 1024, -1, Usage::depth).changed(), "color-only rule leaves depth");
    const auto d = parse_rules("1024x1024:5:0.5:depth");
    test::require(!match(d, 1024, 1024, 5, Usage::color).changed(), "depth-only rule leaves colour");
    test::require(!match(parse_rules("1001x1001:*:0.5"), 1001, 1001, 5, Usage::color).changed(),
                  "odd size cannot halve exactly: untouched");
    const auto two = parse_rules("1024x1024:5:0.5,1024x1024:*:0.25");
    test::require(match(two, 1024, 1024, 5, Usage::color).down == 2, "first match wins");
    test::require(match(two, 1024, 1024, 7, Usage::color).down == 4, "falls through to the any-format rule");
    test::require(match(parse_rules("1280x720:*:2"), 1280, 720, 0x1A, Usage::color).up == 2,
                  "an integer factor is the NWIIU_RES_SCALE upscale");
}

void test_geometry() {
    test::require(rs::gpu_dim(1024, 1, 2) == 512 && rs::gpu_dim(1024, 2, 1) == 2048 &&
                      rs::gpu_dim(1024, 1, 1) == 1024 && rs::gpu_dim(1, 1, 4) == 1,
                  "gpu extent, never below 1");
    // viewport: the guest's full 1024 viewport covers the 512 target exactly
    auto v = rs::scale_rect_f({0, 0, 1024, 1024}, 1, 2);
    test::require(v.x == 0 && v.y == 0 && v.w == 512 && v.h == 512, "full viewport halves");
    v = rs::scale_rect_f({256, 128, 512, 256}, 1, 2);
    test::require(v.x == 128 && v.y == 64 && v.w == 256 && v.h == 128, "sub viewport halves");
    v = rs::scale_rect_f({100, 100, 50, 50}, 2, 1);
    test::require(v.x == 200 && v.w == 100, "up factor still doubles");
    // scissor: floor the origin, ceil the far edge, never empty a row
    auto q = rs::scale_scissor_f({0, 0, 1024, 1024}, 1, 2);
    test::require(q == rs::RectI{0, 0, 512, 512}, "full scissor halves");
    q = rs::scale_scissor_f({3, 5, 7, 9}, 1, 2);  // x 3..10 -> 1..5, y 5..14 -> 2..7
    test::require(q == rs::RectI{1, 2, 4, 5}, "odd scissor edges widen, not shrink");
    q = rs::scale_scissor_f({10, 10, 1, 1}, 1, 4);  // 2..3 (floor) .. ceil(11/4)=3
    test::require(q.w >= 1 && q.h >= 1, "1-pixel scissor survives a 4x reduction");
    test::require(rs::scale_scissor_f({4, 4, 8, 8}, 2, 1) == rs::scale_scissor({4, 4, 8, 8}, 2),
                  "up path equals the integer helper");
}

void test_readback() {
    // 4x4 guest, 2x2 GPU texture of 2-byte texels; expanding then decimating returns it
    const std::vector<uint8_t> gpu{1, 1, 2, 2, 3, 3, 4, 4};
    const auto up = rs::upsample_nearest(gpu.data(), 2, 2, 2, 2);
    test::require(up.size() == 4 * 4 * 2 && up[0] == 1 && up[2] == 1 && up[4] == 2 && up[8] == 1 &&
                      up[16] == 3 && up[16 + 4] == 4,
                  "downscaled target reads back nearest-expanded to guest size");
    test::require(rs::reduce_point(up.data(), 2, 2, 2, 2) == gpu, "decimate undoes the expand");
    // crop: GPU 3x3 expanded x2 = 6 wide, guest 5x5 keeps the top-left
    std::vector<uint8_t> wide(6 * 6, 7);
    wide[4] = 9;
    wide[5] = 8;
    const auto c = rs::crop_rows(wide, 6, 5, 5, 1);
    test::require(c.size() == 25 && c[4] == 9, "crop keeps the top-left guest area");
}
void test_render_scale() {
    std::vector<Rule> r;
    add_render_scale(r, nullptr);
    add_render_scale(r, "1");
    add_render_scale(r, "1.0");
    add_render_scale(r, "0.6");
    add_render_scale(r, "junk");
    test::require(r.empty(), "off unless exactly 0.75 or 0.5");
    add_render_scale(r, "0.75");
    auto m = match(r, 1280, 720, 0x1A, Usage::color);
    test::require(m.up == 3 && m.down == 4, "540p rule, colour");
    test::require(match(r, 1280, 720, 0x816, Usage::color).down == 4 &&
                      match(r, 1280, 720, -1, Usage::depth).down == 4,
                  "any format, and the depth buffer");
    test::require(!match(r, 854, 480, 0x1A, Usage::color).changed() &&
                      !match(r, 640, 360, 0x816, Usage::color).changed() &&
                      !match(r, 1024, 1024, 5, Usage::depth).changed(),
                  "GamePad, half-size effects and shadow map untouched");
    test::require(!match(parse_rules("1282x720:*:0.75"), 1282, 720, 1, Usage::color).changed(),
                  "3/4 needs sizes divisible by 4");
    r.clear();
    add_render_scale(r, "0.5");
    test::require(match(r, 1280, 720, 0x1A, Usage::color).down == 2, "360p rule");
    r = parse_rules("1280x720:*:0.5");
    add_render_scale(r, "0.75");
    test::require(match(r, 1280, 720, 0x1A, Usage::color).down == 2, "NWIIU_RT_SCALE wins");
    // copy / target extents and viewport at 3/4
    test::require(rs::gpu_dim(1280, 3, 4) == 960 && rs::gpu_dim(720, 3, 4) == 540, "960x540");
    const auto v = rs::scale_rect_f({0, 0, 1280, 720}, 3, 4);
    test::require(v.w == 960 && v.h == 540, "full viewport");
    test::require(rs::scale_scissor_f({0, 0, 1280, 720}, 3, 4) == rs::RectI{0, 0, 960, 540},
                  "full scissor");
    test::require(rs::scale_scissor_f({1, 3, 5, 7}, 3, 4) == rs::RectI{0, 2, 5, 6},
                  "odd scissor edges widen");  // x .75..4.5 -> 0..5, y 2.25..7.5 -> 2..8
}

void test_resample() {
    // 8x4 guest of 2-byte texels -> 6x3 -> back to 8x4
    std::vector<uint8_t> g(8 * 4 * 2);
    for (size_t i = 0; i < g.size(); ++i) g[i] = static_cast<uint8_t>(i);
    const auto d = rs::resample_nearest(g.data(), 8, 4, 6, 3, 2);
    test::require(d.size() == 6 * 3 * 2 && d[0] == g[0] && d[2] == g[2] && d[4] == g[4] &&
                      d[6] == g[8] && d[12] == g[16],
                  "3/4 point downsample");
    const auto u = rs::resample_nearest(d.data(), 6, 3, 8, 4, 2);
    test::require(u.size() == g.size() && u[0] == d[0] && u[14] == d[10], "expand to guest size");
    // whole factors match the old expand
    const std::vector<uint8_t> s{1, 2, 3, 4};
    test::require(rs::resample_nearest(s.data(), 2, 2, 4, 4, 1) ==
                      rs::upsample_nearest(s.data(), 2, 2, 1, 2),
                  "2x equals upsample_nearest");
    // odd guest sizes never read out of bounds
    const std::vector<uint8_t> o(3 * 5, 9);
    test::require(rs::resample_nearest(o.data(), 3, 5, 7, 11, 1) == std::vector<uint8_t>(77, 9),
                  "odd sizes");
}
}  // namespace

int main() {
    test_parse();
    test_match();
    test_geometry();
    test_readback();
    test_render_scale();
    test_resample();
    return 0;
}
