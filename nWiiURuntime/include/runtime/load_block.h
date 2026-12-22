#pragma once

// yoshitrans NWIIU_LOAD_BLOCK=1 (default off): during a loading window the shader-async queue
// is bypassed, so the pending translations are built in-line (blocking) and the level appears
// complete instead of filling in draw by draw. Gameplay keeps the async path.
//
// A window is open while the load card shows, or after a slow swap (>= slow_ms since the previous
// swap, a load/scene change stalls the game's own swaps) for linger_ms. One episode is bounded
// by max_ms; it re-arms only after a fast swap with no card. Pure logic: tests/load_block_test.cpp.
//
//   NWIIU_LOAD_BLOCK=1               on
//   NWIIU_LOAD_BLOCK_SLOW_MS=N       swap gap that opens a window (default 100)
//   NWIIU_LOAD_BLOCK_LINGER_MS=N     window kept open after the last slow swap/card (default 1500)
//   NWIIU_LOAD_BLOCK_MAX_MS=N        longest single window (default 20000)

#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>

namespace nwii::runtime::loadblock {

struct Config {
    bool enabled{false};
    uint64_t slow_ms{100};
    uint64_t linger_ms{1500};
    uint64_t max_ms{20000};
};

inline uint64_t parse_ms(const char* text, uint64_t fallback) {
    if (text == nullptr || text[0] == '\0' || text[0] < '0' || text[0] > '9') {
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
    const char* on = get("NWIIU_LOAD_BLOCK");
    c.enabled = on != nullptr && on[0] != '\0' && on[0] != '0';
    c.slow_ms = parse_ms(get("NWIIU_LOAD_BLOCK_SLOW_MS"), c.slow_ms);
    c.linger_ms = parse_ms(get("NWIIU_LOAD_BLOCK_LINGER_MS"), c.linger_ms);
    c.max_ms = parse_ms(get("NWIIU_LOAD_BLOCK_MAX_MS"), c.max_ms);
    return c;
}

class Window {
public:
    explicit Window(Config c = {}) : cfg_(c) {}
    const Config& config() const { return cfg_; }
    uint64_t episodes() const { return episodes_; }
    uint64_t expired() const { return expired_; }
    // Read from the render thread; written from the present step.
    bool active() const { return active_.load(std::memory_order_relaxed); }

    // One call per presented swap.
    void step(uint64_t now_ms, bool card_showing) {
        if (!cfg_.enabled) {
            return;
        }
        const bool slow = have_prev_ && now_ms >= prev_ms_ && now_ms - prev_ms_ >= cfg_.slow_ms;
        have_prev_ = true;
        prev_ms_ = now_ms;
        if ((card_showing || slow) && !spent_) {
            until_ms_ = now_ms + cfg_.linger_ms;
        }
        const bool open = !spent_ && now_ms < until_ms_;
        if (open && !was_open_) {
            start_ms_ = now_ms;
            ++episodes_;
        }
        if (open && now_ms - start_ms_ >= cfg_.max_ms) {
            spent_ = true;
            ++expired_;
        } else if (!open && !card_showing && !slow) {
            spent_ = false;
        }
        const bool now_open = open && !spent_;
        was_open_ = now_open;
        active_.store(now_open, std::memory_order_relaxed);
    }

private:
    Config cfg_;
    std::atomic<bool> active_{false};
    bool have_prev_{false};
    bool was_open_{false};
    bool spent_{false};
    uint64_t prev_ms_{0};
    uint64_t until_ms_{0};
    uint64_t start_ms_{0};
    uint64_t episodes_{0};
    uint64_t expired_{0};
};

}  // namespace nwii::runtime::loadblock
