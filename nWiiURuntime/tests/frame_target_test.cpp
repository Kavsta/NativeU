// nx30: NWIIU_NX_TARGET_FPS / NWIIU_FRAME_PIN_<fps> logic (runtime/frame_target.h), synthetic word store.
#include "runtime/frame_target.h"
#include "test_support.h"

#include <cmath>
#include <cstdint>
#include <cstring>
#include <string>
#include <map>

namespace {
namespace ft = nwii::runtime::frametarget;

// A Yoshi-like frame mode block: mode, fps, 1/fps, step (60/fps) as float bits; 60-fps mode values (OLD) and
// 30-fps mode values (NEW).
constexpr const char* kRow =
    "102C2074:0>1; 102C2078:42700000>41F00000; 102C2084:3C888889>3D088889; 0x102C2080:3F800000>40000000";

struct Store {
    std::map<uint32_t, uint32_t> words;
    std::map<uint32_t, int> written;
    bool read(uint32_t a, uint32_t& v) const {
        auto it = words.find(a);
        if (it == words.end()) return false;
        v = it->second;
        return true;
    }
    void write(uint32_t a, uint32_t v) {
        words[a] = v;
        ++written[a];
    }
    ft::Outcome apply(const std::vector<ft::Word>& pin, ft::Stats& st) {
        return ft::apply(pin, [this](uint32_t a, uint32_t& v) { return read(a, v); },
                         [this](uint32_t a, uint32_t v) { write(a, v); }, st);
    }
    void set_mode60() { words = {{0x102C2074, 0}, {0x102C2078, 0x42700000}, {0x102C2084, 0x3C888889}, {0x102C2080, 0x3F800000}}; }
    void set_mode30() { words = {{0x102C2074, 1}, {0x102C2078, 0x41F00000}, {0x102C2084, 0x3D088889}, {0x102C2080, 0x40000000}}; }
    bool is_mode30() const {
        return words.at(0x102C2074) == 1 && words.at(0x102C2078) == 0x41F00000 &&
               words.at(0x102C2084) == 0x3D088889 && words.at(0x102C2080) == 0x40000000;
    }
};

void test_parse_target_fps() {
    test::require(ft::parse_target_fps(nullptr) == 0 && ft::parse_target_fps("") == 0, "unset/empty = off");
    test::require(ft::parse_target_fps("0") == 0 && ft::parse_target_fps("60") == 0, "0 / 60 = off");
    test::require(ft::parse_target_fps("30") == 30 && ft::parse_target_fps("20") == 20, "30 and 20");
    test::require(ft::parse_target_fps("25") == 0 && ft::parse_target_fps("30x") == 0 && ft::parse_target_fps("x") == 0,
                  "no integer vblank interval / junk = off");
    test::require(ft::interval_floor(30) == 2 && ft::interval_floor(20) == 3 && ft::interval_floor(0) == 1, "floors");
}

void test_effective_interval() {
    test::require(ft::effective_interval(1, 2, false) == 1, "not pinned: game's interval");
    test::require(ft::effective_interval(1, 2, true) == 2, "pinned: floor");
    test::require(ft::effective_interval(3, 2, true) == 3, "pinned: a slower game interval stays");
    test::require(ft::effective_interval(0, 2, true) == 0, "immediate flip stays immediate");
}

void test_parse_pin() {
    const auto p = ft::parse_pin(kRow);
    test::require(p.size() == 4 && p[0].address == 0x102C2074 && p[0].old_value == 0 && p[0].new_value == 1 &&
                      p[3].address == 0x102C2080 && p[3].new_value == 0x40000000,
                  "row with spaces and 0x");
    test::require(ft::parse_pin("10000000:1>2,10000004:3>4;").size() == 2, "comma, trailing separator");
    test::require_throws([] { ft::parse_pin(""); }, "empty row", "empty");
    test::require_throws([] { ft::parse_pin("10000002:1>2"); }, "unaligned", "unaligned");
    test::require_throws([] { ft::parse_pin("10000000:1>1"); }, "OLD == NEW", "no-op word");
    test::require_throws([] { ft::parse_pin("10000000:1>2;10000000:3>4"); }, "repeats", "duplicate address");
    test::require_throws([] { ft::parse_pin("10000000=1>2"); }, "ADDR:OLD>NEW", "bad syntax");
    test::require_throws([] { ft::parse_pin("1000000G:1>2"); }, "bad hex", "bad hex");
}

void test_apply_pins_60_mode() {
    const auto pin = ft::parse_pin(kRow);
    Store s;
    ft::Stats st;
    s.set_mode60();
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.is_mode30(), "60-fps mode rewritten to 30");
    test::require(st.switched == 1 && st.writes == 4 && st.pinned == 1, "4 writes, 1 switch");
    // already pinned: no writes
    test::require(s.apply(pin, st) == ft::Outcome::pinned && st.writes == 4 && st.switched == 1, "steady: no writes");
    // the game's own 30 mode (world map): nothing to write
    s.set_mode30();
    s.written.clear();
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.written.empty(), "game in 30 mode: untouched");
    // the game switches back to 60 mid-run (level scene init): pinned again at the next swap
    s.set_mode60();
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.is_mode30() && st.switched == 2, "re-pin after switch");
    // half-switched (some words already written by the game): still all-or-nothing on OLD/NEW
    s.set_mode30();
    s.words[0x102C2080] = 0x3F800000;
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.is_mode30(), "mixed OLD/NEW words: OLD ones pinned");
}

void test_apply_foreign_untouched() {
    const auto pin = ft::parse_pin(kRow);
    Store s;
    ft::Stats st;
    // before the game initialised its frame mode (bss zero): fps word 0 is neither OLD nor NEW
    s.words = {{0x102C2074, 0}, {0x102C2078, 0}, {0x102C2084, 0}, {0x102C2080, 0}};
    test::require(s.apply(pin, st) == ft::Outcome::foreign && s.written.empty(), "uninitialised: no write");
    // a third mode the game chose (20 fps: mode 2, 20.0f): left alone
    s.words = {{0x102C2074, 2}, {0x102C2078, 0x41A00000}, {0x102C2084, 0x3D4CCCCD}, {0x102C2080, 0x40400000}};
    test::require(s.apply(pin, st) == ft::Outcome::foreign && s.written.empty(), "20-fps mode: no write");
    // another game version: one word differs -> nothing written at all
    s.set_mode60();
    s.words[0x102C2078] = 0x12345678;
    test::require(s.apply(pin, st) == ft::Outcome::foreign && s.written.empty(), "foreign word: all-or-nothing");
    // unmapped word
    s.set_mode60();
    s.words.erase(0x102C2080);
    test::require(s.apply(pin, st) == ft::Outcome::foreign && s.written.empty(), "unreadable word: no write");
    test::require(st.foreign == 4 && st.pinned == 0, "foreign counted");
}

void test_pace() {
    // 30 flips/s at interval 2 = real time; 60 flips/s at interval 1 = real time; 30 flips/s at interval 1 = half.
    ft::Pace a, b, c;
    for (int i = 0; i < 300; ++i) a.on_swap(2);
    for (int i = 0; i < 600; ++i) b.on_swap(1);
    for (int i = 0; i < 300; ++i) c.on_swap(1);
    test::require(a.pace(10.0) > 0.999 && a.pace(10.0) < 1.001, "30 fps pinned = 1.0");
    test::require(b.pace(10.0) > 0.999 && b.pace(10.0) < 1.001, "60 fps = 1.0");
    test::require(c.pace(10.0) > 0.499 && c.pace(10.0) < 0.501, "interval floor without the mode = slow motion 0.5");
    test::require(a.pace(0.0) == 0.0, "no wall time");
}

}  // namespace

// nxbounce: a constant-pool word (a gimmick's literal 1/60, never rewritten by the game) pinned with the mode words:
// written once, stays NEW while the game re-selects mode 0 / its own mode 1, and a launch computed from it after the
// pin gives the same per-second speed as the 60-fps mode (speed * k per frame at 60 == speed * k' per frame at 30
// over half the frames).
void test_apply_pins_constant_pool_word() {
    const auto pin = ft::parse_pin(std::string(kRow) + ";101EF910:3C888889>3D088889");
    Store s;
    ft::Stats st;
    s.set_mode60();
    s.words[0x101EF910] = 0x3C888889;
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.is_mode30() && s.words[0x101EF910] == 0x3D088889,
                  "literal pinned with the mode words");
    test::require(st.writes == 5, "5 writes");
    // level scene init: the game rewrites ONLY its mode words; the literal is not touched again
    s.words[0x102C2074] = 0; s.words[0x102C2078] = 0x42700000; s.words[0x102C2084] = 0x3C888889; s.words[0x102C2080] = 0x3F800000;
    s.written.clear();
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.is_mode30() && s.written.count(0x101EF910) == 0 &&
                      s.words[0x101EF910] == 0x3D088889,
                  "re-pin rewrites the mode words only");
    // per-second launch speed: 60 frames of v*(1/60) vs 30 frames of v*(1/30)
    auto bits = [](uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; };
    const float v = 7.5f;
    const float d60 = 60.0f * v * bits(0x3C888889), d30 = 30.0f * v * bits(s.words[0x101EF910]);
    test::require(std::fabs(d60 - d30) < 1e-4f, "launch distance per game second unchanged by the pin");
    // without the literal word the 30 mode moves half as far (the 1-2 leaf bug)
    const float d30_bug = 30.0f * v * bits(0x3C888889);
    test::require(std::fabs(d30_bug - 0.5f * d60) < 1e-4f, "unpinned literal = half launch speed");
    // a foreign literal (other game version) keeps the whole row off
    Store o;
    ft::Stats so;
    o.set_mode60();
    o.words[0x101EF910] = 0x12345678;
    test::require(o.apply(pin, so) == ft::Outcome::foreign && o.written.empty(), "foreign literal: nothing written");
}

// nxbounce2: extra groups after '|' are their own all-or-nothing sets, applied only while the mode group is pinned,
// and a foreign extra group (a param not loaded yet) never blocks the mode pin. Per-frame launch speed restored:
// height of a launch with per-frame velocity v and per-frame deceleration a is ~v^2/(2a); the 30 mode quadruples a,
// so v must double.
void test_apply_extra_groups() {
    const auto pin = ft::parse_pin(std::string(kRow) + "|30000000:3ECCCCCD>3F4CCCCD;30000004:3E800000>3F000000|30000010:1>2");
    test::require(pin.size() == 7 && pin[3].group == 0 && pin[4].group == 1 && pin[5].group == 1 && pin[6].group == 2,
                  "groups parsed");
    test::require_throws([] { ft::parse_pin("10000000:1>2||10000004:1>2"); }, "empty group", "empty group");
    test::require_throws([] { ft::parse_pin("10000000:1>2|"); }, "empty group", "trailing empty group");
    test::require_throws([] { ft::parse_pin("10000000:1>2|10000000:3>4"); }, "repeats", "address repeats across groups");
    Store s;
    ft::Stats st;
    // params not loaded yet (0): mode still pins, the group is skipped
    s.set_mode60();
    s.words[0x30000000] = 0; s.words[0x30000004] = 0; s.words[0x30000010] = 1;
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.is_mode30(), "mode pinned with a foreign extra group");
    test::require(s.words[0x30000000] == 0 && st.extra_foreign == 1 && s.words[0x30000010] == 2 && st.extra_writes == 1,
                  "foreign group untouched, the other group applied");
    // param file loads (OLD values): next swap pins the group
    s.words[0x30000000] = 0x3ECCCCCD; s.words[0x30000004] = 0x3E800000;
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.words[0x30000000] == 0x3F4CCCCD &&
                      s.words[0x30000004] == 0x3F000000 && st.extra_writes == 3,
                  "group pinned once its words read OLD");
    // a level reload rewrites one param to OLD: re-pinned
    s.words[0x30000004] = 0x3E800000;
    test::require(s.apply(pin, st) == ft::Outcome::pinned && s.words[0x30000004] == 0x3F000000, "group re-pinned");
    // mode foreign (game in a third mode): no extra group is touched
    s.words[0x102C2074] = 7; s.words[0x30000000] = 0x3ECCCCCD;
    const uint64_t xw = st.extra_writes;
    test::require(s.apply(pin, st) == ft::Outcome::foreign && s.words[0x30000000] == 0x3ECCCCCD && st.extra_writes == xw,
                  "extras wait for the mode pin");
    // launch height: v=0.56 decel a per frame at 60; at 30 decel 4a: unpinned v -> quarter-ish apex, doubled v -> same
    auto bits = [](uint32_t u) { float f; std::memcpy(&f, &u, 4); return f; };
    const float a = 0.0005f, v60 = 0.56f * 1.0f, k60 = bits(0x3ECCCCCD), k30 = bits(0x3F4CCCCD);
    auto apex = [](float v, float dec) { float h = 0; while (v > 0) { h += v; v -= dec; } return h; };
    const float h60 = apex(v60 / k60 * k60, a), h30_bug = apex(v60, 4 * a), h30_fix = apex(v60 / k60 * k30, 4 * a);
    test::require(h30_bug < 0.6f * h60, "unscaled launch speed loses height in the 30 mode");
    test::require(std::fabs(h30_fix - h60) < 0.1f * h60, "doubled launch speed keeps the 60-mode apex");
}

int main() {
    test_parse_target_fps();
    test_effective_interval();
    test_parse_pin();
    test_apply_pins_60_mode();
    test_apply_pins_constant_pool_word();
    test_apply_extra_groups();
    test_apply_foreign_untouched();
    test_pace();
    return 0;
}
