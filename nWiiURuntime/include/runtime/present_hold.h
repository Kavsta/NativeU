#pragma once

// yoshiseam NWIIU_PRESENT_HOLD=1 (default off): do not present a frame whose draws were dropped
// while their shader builds were still pending (NWIIU_SHADER_ASYNC). The window keeps showing the
// last complete frame instead, so a scene change never flashes a half-drawn picture that the next
// frame then completes. The game keeps running; only the window update is skipped.
//
// A hold is bounded: after max_ms in one episode frames present again (a shader that never
// builds must not freeze the window), and a new episode only starts after a clean swap.
// `tail` extra swaps are held after the last bad one: with the async scan ring (NWIIU_SCAN_ASYNC)
// the picture shown at swap N+1 is the frame drawn in swap N.
// Pure logic, no SDL/GPU: tests/present_hold_test.cpp.
//
//   NWIIU_PRESENT_HOLD=1             on
//   NWIIU_PRESENT_HOLD_SKIPPED=N     skipped draws per swap that make a frame partial (default 1)
//   NWIIU_PRESENT_HOLD_TAIL=N        swaps held after the last partial one (default 1)
//   NWIIU_PRESENT_HOLD_MAX_MS=N      longest single hold (default 1500)

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>

namespace nwii::runtime::presenthold {

struct Config {
    bool enabled{false};
    uint32_t skipped_min{1};
    uint32_t tail{1};
    uint64_t max_ms{1500};
};

inline uint64_t parse_count(const char* text, uint64_t fallback) {
    if (text == nullptr || text[0] == '\0' || text[0] == '-' || text[0] == '+' ||
        text[0] == ' ') {
        return fallback;
    }
    char* end = nullptr;
    errno = 0;
    const unsigned long long v = std::strtoull(text, &end, 10);
    if (end == text || *end != '\0' || errno == ERANGE) {
        return fallback;
    }
    return v;
}

template <class Getenv>
inline Config config_from_env(Getenv&& get) {
    Config c;
    const char* on = get("NWIIU_PRESENT_HOLD");
    c.enabled = on != nullptr && on[0] != '\0' && on[0] != '0';
    c.skipped_min = static_cast<uint32_t>(std::min<uint64_t>(
        parse_count(get("NWIIU_PRESENT_HOLD_SKIPPED"), c.skipped_min), 1u << 30));
    c.tail = static_cast<uint32_t>(std::min<uint64_t>(
        parse_count(get("NWIIU_PRESENT_HOLD_TAIL"), c.tail), 1u << 20));
    c.max_ms = parse_count(get("NWIIU_PRESENT_HOLD_MAX_MS"), c.max_ms);
    return c;
}

class Gate {
public:
    explicit Gate(Config c = {}) : cfg_(c) {}
    const Config& config() const { return cfg_; }
    uint64_t episodes() const { return episodes_; }
    uint64_t held_swaps() const { return held_; }
    uint64_t expired() const { return expired_; }
    bool holding() const { return holding_; }

    // One call per swap that has a frame to show. `skipped` = draws dropped for pending builds
    // since the previous call. Returns true when the previous picture must stay on screen.
    // A hold needs a picture to hold: `have_shown` is false until the first frame presented.
    bool step(uint64_t now_ms, uint32_t skipped, bool have_shown) {
        if (!cfg_.enabled || cfg_.skipped_min == 0) {
            return false;
        }
        const bool bad = skipped >= cfg_.skipped_min;
        if (bad) {
            tail_left_ = cfg_.tail;
        } else if (tail_left_ != 0 && !spent_) {
            --tail_left_;
        } else {
            // clean swap with no tail left: a new episode may start later
            holding_ = false;
            spent_ = false;
            tail_left_ = 0;
            return false;
        }
        if (spent_) {
            return false;  // this episode already used its time budget
        }
        if (!have_shown) {
            return false;
        }
        if (!holding_) {
            holding_ = true;
            since_ms_ = now_ms;
            ++episodes_;
        }
        if (now_ms >= since_ms_ && now_ms - since_ms_ >= cfg_.max_ms) {
            holding_ = false;
            spent_ = true;
            ++expired_;
            return false;
        }
        ++held_;
        return true;
    }

private:
    Config cfg_;
    bool holding_{false};
    bool spent_{false};
    uint32_t tail_left_{0};
    uint64_t since_ms_{0};
    uint64_t episodes_{0};
    uint64_t held_{0};
    uint64_t expired_{0};
};

}  // namespace nwii::runtime::presenthold
