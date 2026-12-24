// yoshicolour: NWIIU_SPECIAL_STATE decision logic (runtime/special_state.h),
// synthetic inputs only (no game data).
#include "runtime/gx2_prep_draw.h"
#include "runtime/special_state.h"
#include "test_support.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>

namespace ss = nwii::runtime::specialstate;

namespace {
uint32_t bits(float f) {
    uint32_t u;
    std::memcpy(&u, &f, sizeof u);
    return u;
}
uint64_t key_of(bool word, uint16_t flags) {
    nwii::runtime::prepdraw::KeyBuilder k;
    k.word(0x50D0'0001ull);
    k.word(0x1234);
    if (uint64_t sw = 0; ss::prep_key_word(word, flags, sw)) k.word(sw);
    return k.digest().a;
}
}  // namespace

int main() {
    // Flag tracking: enable/disable per id, order independent, unknown ids ignored.
    uint16_t f = 0;
    f = ss::apply(f, 8, 1);
    test::require(ss::on(f, 8) && !ss::on(f, 0), "enable 8");
    f = ss::apply(f, 0, 1);
    test::require(ss::on(f, 0) && ss::on(f, 8), "enable 0 keeps 8");
    f = ss::apply(f, 8, 0);
    test::require(!ss::on(f, 8) && ss::on(f, 0), "disable 8 keeps 0");
    f = ss::apply(f, 8, 0);
    test::require(!ss::on(f, 8), "double disable stays off");
    test::require(ss::apply(f, 9, 1) == f && ss::apply(f, 0xFFFFFFFFu, 1) == f,
                  "unknown ids leave the flags");
    test::require(ss::apply(0, 2, 0x100) == 4, "any non-zero enable value turns the state on");
    f = ss::apply(f, 0, 0);
    test::require(f == 0, "all off");

    // Draw action: only state 8 with the word on is a clear.
    test::require(ss::draw_action(false, 1u << 8) == ss::DrawAction::normal, "word off: legacy draw");
    test::require(ss::draw_action(true, 1u << 8) == ss::DrawAction::clear_as_depth, "state 8: clear");
    test::require(ss::draw_action(true, (1u << 0) | (1u << 1) | (1u << 2)) == ss::DrawAction::normal,
                  "states 0/1/2: census only, draw unchanged");
    test::require(ss::draw_action(true, 0) == ss::DrawAction::normal, "no state: normal");

    // Clear value: pixel uniform register 0.
    std::array<uint32_t, 8> bank{bits(0.f), bits(0.25f), bits(1.f), bits(0.5f), bits(9.f)};
    const auto v = ss::clear_value(bank.data(), true);
    test::require(v[0] == 0.f && v[1] == 0.25f && v[2] == 1.f && v[3] == 0.5f, "value from reg 0");
    const auto z = ss::clear_value(bank.data(), false);
    test::require(z[0] == 0.f && z[1] == 0.f && z[2] == 0.f && z[3] == 0.f, "empty bank clears to 0");

    // Targets: a colour target at the depth base -> one clear plan, full surface.
    const std::vector<ss::TargetRef> targets{
        {0x10000000, 1280, 720, 0},  // scene
        {0x20000000, 320, 180, 0},   // the aliased post target
        {0x20000000, 320, 180, 2},   // an array slice view at the same base: not whole-surface
        {0x30000000, 160, 90, 0},
    };
    const auto picks = ss::clear_targets(0x20000000, targets);
    test::require(picks.size() == 1 && picks[0] == 1, "one clear plan for the aliased target");
    test::require(targets[picks[0]].width == 320 && targets[picks[0]].height == 180, "full size");
    test::require(ss::clear_targets(0x40000000, targets).empty(), "no colour target at base: no-op");
    test::require(ss::clear_targets(0, targets).empty(), "no depth bound: no-op");
    const std::vector<ss::TargetRef> twins{{0x20000000, 320, 180, 0}, {0x20000000, 640, 360, 0}};
    test::require(ss::clear_targets(0x20000000, twins).size() == 2, "every target at the base clears");

    // Missing target: created from the bound alias colour buffer only.
    test::require(ss::create_from_bound(0x20000000, 0x20000000, 0, 854, 480), "alias bound: create");
    test::require(!ss::create_from_bound(0x20000000, 0x30000000, 0, 854, 480), "other colour: no-op");
    test::require(!ss::create_from_bound(0x20000000, 0x20000000, 1, 854, 480), "slice view: no-op");
    test::require(!ss::create_from_bound(0, 0, 0, 854, 480), "nothing bound: no-op");
    test::require(!ss::create_from_bound(0x20000000, 0x20000000, 0, 0, 0), "empty surface: no-op");

    // Depth alias drop.
    const std::array<uint32_t, 2> colours{0x20000000, 0x30000000};
    test::require(ss::depth_aliases_color(true, 0x20000000, colours.data(), colours.size()),
                  "depth = colour image: dropped");
    test::require(!ss::depth_aliases_color(false, 0x20000000, colours.data(), colours.size()),
                  "word off: never dropped");
    test::require(!ss::depth_aliases_color(true, 0x50000000, colours.data(), colours.size()),
                  "separate depth: kept");
    test::require(!ss::depth_aliases_color(true, 0, colours.data(), colours.size()), "no depth");

    // PREP-DRAW key: word off = legacy key regardless of flags; word on = flags split keys.
    test::require(key_of(false, 0) == key_of(false, 1u << 0), "word off: key unchanged by flags");
    uint64_t sw = 0;
    test::require(!ss::prep_key_word(false, 1, sw), "word off: no key word");
    test::require(key_of(true, 0) != key_of(true, 1u << 0), "state toggled: different keys");
    test::require(key_of(true, 1u << 0) == key_of(true, 1u << 0), "same state: same key");

    // Census: per id, every 600 swaps, reset after a report.
    ss::Census c;
    c.add(1u << 0);
    c.add((1u << 0) | (1u << 8));
    c.add(0);
    test::require(c.lines(599).empty(), "no line inside the window");
    const auto lines = c.lines(600);
    test::require(lines.size() == 2, "two ids reported");
    test::require(lines[0] == "SPECIAL-STATE census swap=600 id=0 draws=2", "id 0 line");
    test::require(lines[1] == "SPECIAL-STATE census swap=600 id=8 draws=1", "id 8 line");
    test::require(c.lines(1200).empty(), "counts reset after the report");
    // seamfable: state-0 window-space rect -> clip-space perimeter quad.
    test::require(ss::window_rect_draw(true, 1u << 0, 0x11, 4, false, 0, 0, 0), "clear rect handled");
    test::require(!ss::window_rect_draw(false, 1u << 0, 0x11, 4, false, 0, 0, 0), "word off");
    test::require(!ss::window_rect_draw(true, 0, 0x11, 4, false, 0, 0, 0), "state 0 off");
    test::require(!ss::window_rect_draw(true, (1u << 0) | (1u << 8), 0x11, 4, false, 0, 0, 0), "state 8 wins");
    test::require(!ss::window_rect_draw(true, 1u << 0, 0x13, 4, false, 0, 0, 0), "quads stay legacy");
    test::require(!ss::window_rect_draw(true, 1u << 0, 0x11, 3, false, 0, 0, 0) &&
                  !ss::window_rect_draw(true, 1u << 0, 0x11, 4, true, 0, 0, 0) &&
                  !ss::window_rect_draw(true, 1u << 0, 0x11, 4, false, 4, 0, 0) &&
                  !ss::window_rect_draw(true, 1u << 0, 0x11, 4, false, 0, 1, 0) &&
                  !ss::window_rect_draw(true, 1u << 0, 0x11, 4, false, 0, 0, 1),
                  "other draw shapes stay legacy");
    const auto quad = [](const float (&v)[4][4], float w, float h, bool& ok) {
        std::array<uint32_t, 20> words{};
        std::memcpy(words.data(), v, sizeof v);
        words[16] = 0xDEADBEEFu;
        ok = ss::window_rect_to_clip(words.data(), 16, w, h) && words[16] == 0xDEADBEEFu;
        std::array<float, 16> out{};
        std::memcpy(out.data(), words.data(), sizeof(float) * 16);
        return out;
    };
    const auto area = [](const std::array<float, 16>& q, unsigned a, unsigned b, unsigned c) {
        return (q[b * 4] - q[a * 4]) * (q[c * 4 + 1] - q[a * 4 + 1]) -
               (q[c * 4] - q[a * 4]) * (q[b * 4 + 1] - q[a * 4 + 1]);
    };
    bool ok = false;
    // Full 1280x720 target, 4th vertex stale: the whole clip square, z kept, w 1.
    const float full[4][4] = {{0, 0, 0.25f, 7}, {1280, 0, 0.25f, 7}, {1280, 720, 0.25f, 7}, {9e9f, -3, 5, 5}};
    auto q = quad(full, 1280, 720, ok);
    test::require(ok, "full rect converts");
    float lo[2] = {9, 9}, hi[2] = {-9, -9};
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned k = 0; k < 2; ++k) {
            lo[k] = std::min(lo[k], q[i * 4 + k]);
            hi[k] = std::max(hi[k], q[i * 4 + k]);
        }
        test::require(q[i * 4 + 2] == 0.25f && q[i * 4 + 3] == 1.0f, "z kept, w one");
    }
    test::require(lo[0] == -1 && lo[1] == -1 && hi[0] == 1 && hi[1] == 1, "covers the whole target");
    // Both triangles of the (0,1,2)(0,2,3) expansion keep the input winding.
    const float raw = (full[1][0] - full[0][0]) * (full[2][1] - full[0][1]) -
                      (full[2][0] - full[0][0]) * (full[1][1] - full[0][1]);
    test::require(area(q, 0, 1, 2) * raw > 0 && area(q, 0, 2, 3) * raw > 0, "winding kept");
    const float rev[4][4] = {{0, 0, 0, 1}, {0, 720, 0, 1}, {1280, 720, 0, 1}, {1280, 0, 0, 1}};
    q = quad(rev, 1280, 720, ok);
    test::require(ok && area(q, 0, 1, 2) < 0 && area(q, 0, 2, 3) < 0, "opposite winding kept");
    // Partial rect: pixels from the top-left -> clip y up.
    const float part[4][4] = {{320, 0, 1, 1}, {640, 0, 1, 1}, {320, 180, 1, 1}, {0, 0, 0, 0}};
    q = quad(part, 1280, 720, ok);
    lo[0] = lo[1] = 9; hi[0] = hi[1] = -9;
    for (unsigned i = 0; i < 4; ++i) {
        for (unsigned k = 0; k < 2; ++k) {
            lo[k] = std::min(lo[k], q[i * 4 + k]);
            hi[k] = std::max(hi[k], q[i * 4 + k]);
        }
    }
    test::require(ok && lo[0] == -0.5f && hi[0] == 0.0f && lo[1] == 0.5f && hi[1] == 1.0f, "partial rect");
    // Refused (words untouched): not axis aligned, degenerate, NaN, short buffer, no target.
    const float tri[4][4] = {{0, 0, 0, 1}, {100, 10, 0, 1}, {0, 50, 0, 1}, {0, 0, 0, 1}};
    const float flat[4][4] = {{0, 0, 0, 1}, {100, 0, 0, 1}, {50, 0, 0, 1}, {0, 0, 0, 1}};
    const float dup[4][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}, {10, 10, 0, 1}, {0, 0, 0, 1}};
    const float nan[4][4] = {{0, 0, 0, 1}, {std::nanf(""), 0, 0, 1}, {10, 10, 0, 1}, {0, 0, 0, 1}};
    for (const auto* bad : {&tri, &flat, &dup, &nan}) {
        std::array<uint32_t, 16> words{}, copy{};
        std::memcpy(words.data(), *bad, sizeof *bad);
        copy = words;
        test::require(!ss::window_rect_to_clip(words.data(), 16, 1280, 720) && words == copy, "refused, untouched");
    }
    std::array<uint32_t, 16> words{};
    std::memcpy(words.data(), full, sizeof full);
    test::require(!ss::window_rect_to_clip(words.data(), 12, 1280, 720) &&
                  !ss::window_rect_to_clip(words.data(), 16, 0, 720) &&
                  !ss::window_rect_to_clip(nullptr, 16, 1280, 720), "bad arguments refused");
    std::puts("special_state_test OK");
    return 0;
}
