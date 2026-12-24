#include "runtime/present_hold.h"
#include "test_support.h"

#include <map>
#include <string>
#include <vector>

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

// nucps2/yoshiload: NWIIU_SCAN_DIRECT=1 copies the scan buffer on the shared GPU queue at copy
// time (scan lag 0: the picture of swap N is the frame drawn in swap N); the async scan ring
// shows the frame drawn in swap N-1 (lag 1). A held swap keeps the last presented picture. Model
// both: every picture that reaches the window must be a complete frame.
bool every_shown_complete(uint32_t lag, uint32_t tail, uint64_t* held_out = nullptr) {
    Gate g(make(tail, 100000));
    // frames drawn per swap: true = complete; bursts of partial frames like a scene change
    std::vector<bool> drawn;
    for (int i = 0; i < 400; ++i) {
        const bool partial = (i >= 50 && i < 53) || i == 120 || (i >= 200 && i < 230) ||
                             i == 231 || i == 300;
        drawn.push_back(!partial);
    }
    bool shown_any = false;
    bool ok = true;
    for (size_t n = 0; n < drawn.size(); ++n) {
        const uint32_t skipped = drawn[n] ? 0 : 7;  // the swap's own skipped draws
        const bool hold = g.step(n * 16, skipped, shown_any);
        if (hold) {
            continue;  // window keeps the last presented picture (complete by induction)
        }
        if (n < lag) {
            continue;  // nothing in the ring yet
        }
        const size_t picture = n - lag;
        if (!drawn[picture]) {
            ok = false;
        }
        shown_any = true;
    }
    if (held_out != nullptr) *held_out = g.held_swaps();
    return ok;
}

void test_scan_direct_and_ring_lag() {
    uint64_t held_direct = 0, held_ring = 0;
    test::require(every_shown_complete(0, 1, &held_direct),
                  "SCAN_DIRECT (lag 0) + default tail: only complete pictures shown");
    test::require(every_shown_complete(0, 0), "SCAN_DIRECT (lag 0) needs no tail");
    test::require(every_shown_complete(1, 1, &held_ring),
                  "async scan ring (lag 1) + default tail: only complete pictures shown");
    test::require(!every_shown_complete(1, 0),
                  "async scan ring without a tail leaks the late partial picture");
    test::require(held_direct == held_ring, "same holds for both scan paths at tail 1");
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
    test_scan_direct_and_ring_lag();
    return 0;
}
