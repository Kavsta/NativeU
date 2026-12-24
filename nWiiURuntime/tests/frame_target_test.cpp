// nx30: NWIIU_NX_TARGET_FPS / NWIIU_FRAME_PIN_<fps> logic (runtime/frame_target.h), synthetic word store.
#include "runtime/frame_target.h"
#include "test_support.h"

#include <cstdint>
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

int main() {
    test_parse_target_fps();
    test_effective_interval();
    test_parse_pin();
    test_apply_pins_60_mode();
    test_apply_foreign_untouched();
    test_pace();
    return 0;
}
