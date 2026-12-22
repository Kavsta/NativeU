#include "runtime/present_hold.h"
#include "test_support.h"

#include <map>
#include <string>

namespace {
using namespace nwii::runtime::presenthold;

Config make(uint32_t tail = 1, uint64_t max_ms = 1500) {
    Config c;
    c.enabled = true;
    c.tail = tail;
    c.max_ms = max_ms;
    return c;
}

void test_off_never_holds() {
    Gate g(Config{});
    for (uint64_t t = 0; t < 100; ++t) {
        test::require(!g.step(t * 16, 50, true), "disabled gate never holds");
    }
    test::require(g.episodes() == 0, "no episodes when off");
}

void test_clean_frames_present() {
    Gate g(make());
    for (uint64_t t = 0; t < 200; ++t) {
        test::require(!g.step(t * 16, 0, true), "clean swaps present");
    }
    test::require(g.held_swaps() == 0, "nothing held");
}

void test_partial_frame_held_with_tail() {
    Gate g(make(1));
    test::require(!g.step(0, 0, true), "clean");
    test::require(g.step(16, 3, true), "partial swap held");
    test::require(g.step(32, 0, true), "tail swap held (async scan shows the previous draw)");
    test::require(!g.step(48, 0, true), "clean after the tail presents");
    test::require(g.episodes() == 1 && g.held_swaps() == 2, "one episode, two held swaps");
}

void test_tail_zero() {
    Gate g(make(0));
    test::require(g.step(0, 1, true), "bad held");
    test::require(!g.step(16, 0, true), "no tail: clean presents at once");
}

void test_long_episode_one_hold() {
    Gate g(make(1));
    for (uint64_t t = 0; t < 10; ++t) test::require(g.step(t * 16, 5, true), "stays held");
    test::require(g.episodes() == 1, "consecutive bad swaps are one episode");
}

void test_max_ms_releases_until_clean() {
    Gate g(make(1, 100));
    test::require(g.step(0, 4, true), "held");
    test::require(g.step(50, 4, true), "still held");
    test::require(!g.step(100, 4, true), "budget spent: present");
    test::require(!g.step(116, 4, true), "stays presenting while bad swaps continue");
    test::require(g.expired() == 1, "one expiry");
    test::require(!g.step(132, 0, true), "clean swap");
    test::require(!g.step(148, 0, true), "clean swap resets the episode");
    test::require(g.step(164, 4, true), "a new episode may hold again");
    test::require(g.episodes() == 2, "second episode");
}

void test_nothing_to_hold_before_first_frame() {
    Gate g(make());
    test::require(!g.step(0, 9, false), "no shown frame: present what exists");
    test::require(g.step(16, 9, true), "held once a frame was shown");
}

void test_threshold() {
    Config c = make();
    c.skipped_min = 4;
    Gate g(c);
    test::require(!g.step(0, 3, true), "below threshold presents");
    test::require(g.step(16, 4, true), "at threshold holds");
    Config z = make();
    z.skipped_min = 0;
    Gate gz(z);
    test::require(!gz.step(0, 100, true), "threshold 0 disables");
}

void test_env_parse() {
    std::map<std::string, std::string> env;
    auto get = [&](const char* n) -> const char* {
        auto it = env.find(n);
        return it == env.end() ? nullptr : it->second.c_str();
    };
    Config d = config_from_env(get);
    test::require(!d.enabled && d.skipped_min == 1 && d.tail == 1 && d.max_ms == 1500, "defaults");
    env["NWIIU_PRESENT_HOLD"] = "1";
    env["NWIIU_PRESENT_HOLD_SKIPPED"] = "5";
    env["NWIIU_PRESENT_HOLD_TAIL"] = "2";
    env["NWIIU_PRESENT_HOLD_MAX_MS"] = "900";
    Config c = config_from_env(get);
    test::require(c.enabled && c.skipped_min == 5 && c.tail == 2 && c.max_ms == 900, "parsed");
    env["NWIIU_PRESENT_HOLD_MAX_MS"] = "-3";
    env["NWIIU_PRESENT_HOLD_TAIL"] = "x";
    c = config_from_env(get);
    test::require(c.max_ms == 1500 && c.tail == 1, "garbage keeps defaults");
    env["NWIIU_PRESENT_HOLD"] = "0";
    test::require(!config_from_env(get).enabled, "0 is off");
}
}  // namespace

int main() {
    test_off_never_holds();
    test_clean_frames_present();
    test_partial_frame_held_with_tail();
    test_tail_zero();
    test_long_episode_one_hold();
    test_max_ms_releases_until_clean();
    test_nothing_to_hold_before_first_frame();
    test_threshold();
    test_env_parse();
    return 0;
}
