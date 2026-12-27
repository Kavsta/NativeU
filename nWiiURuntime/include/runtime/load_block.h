#pragma once

// NWIIU_LOAD_BLOCK=1 (default off): during a loading window the shader-async queue is bypassed,
// so the pending translations are built in-line (blocking) and the level appears complete
// instead of filling in draw by draw. Gameplay keeps the async path.
//
// yoshiload: the window is driven by what the game's code does, not by frame timing.
// Load start = a burst of distinct content-file opens (coreinit FSOpenFile, read mode,
// success; repeats of a recently opened path do not count), or the load card showing.
// Load end   = no such open (and no card) for quiet_ms; the window then stays open for
// tail_frames more presented swaps (the first frames of the new scene draw with new shaders).
// One episode is bounded by max_ms; after the cap it re-arms only once the signals go quiet.
// Slow frames never open a window (the old swap-gap trigger fed back on gameplay slowdowns);
// it is kept only as a fallback behind NWIIU_LOAD_BLOCK_GAP=1 (default off).
// Pure logic: tests/load_block_test.cpp.
//
//   NWIIU_LOAD_BLOCK=1                 on
//   NWIIU_LOAD_BLOCK_BURST_OPENS=N     distinct opens that start a load (default 4)
//   NWIIU_LOAD_BLOCK_BURST_MS=N        ... within this many ms (default 1000)
//   NWIIU_LOAD_BLOCK_QUIET_MS=N        no open/card for this long = load end (default 750)
//   NWIIU_LOAD_BLOCK_TAIL_FRAMES=N     presented swaps kept after the load end (default 30)
//   NWIIU_LOAD_BLOCK_MAX_MS=N          longest single window (default 20000)
//   NWIIU_LOAD_BLOCK_CARD=0            ignore the load card as a trigger (default 1)
//   NWIIU_LOAD_BLOCK_GAP=1             legacy swap-gap trigger (default 0)
//   NWIIU_LOAD_BLOCK_SLOW_MS=N         gap that counts as a load (legacy, default 100)

#include <array>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <mutex>
#include <string_view>

namespace nwii::runtime::loadblock {

struct Config {
    bool enabled{false};
    uint64_t burst_opens{4};
    uint64_t burst_ms{1000};
    uint64_t quiet_ms{750};
    uint64_t tail_frames{30};
    uint64_t max_ms{20000};
    bool card{true};
    bool gap{false};
    uint64_t slow_ms{100};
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

inline bool parse_flag(const char* text, bool fallback) {
    if (text == nullptr || text[0] == '\0') {
        return fallback;
    }
    return text[0] != '0';
}

template <class Getenv>
inline Config config_from_env(Getenv&& get) {
    Config c;
    c.enabled = parse_flag(get("NWIIU_LOAD_BLOCK"), false);
    c.burst_opens = parse_ms(get("NWIIU_LOAD_BLOCK_BURST_OPENS"), c.burst_opens);
    if (c.burst_opens == 0) {
        c.burst_opens = 1;
    }
    c.burst_ms = parse_ms(get("NWIIU_LOAD_BLOCK_BURST_MS"), c.burst_ms);
    c.quiet_ms = parse_ms(get("NWIIU_LOAD_BLOCK_QUIET_MS"), c.quiet_ms);
    c.tail_frames = parse_ms(get("NWIIU_LOAD_BLOCK_TAIL_FRAMES"), c.tail_frames);
    c.max_ms = parse_ms(get("NWIIU_LOAD_BLOCK_MAX_MS"), c.max_ms);
    c.card = parse_flag(get("NWIIU_LOAD_BLOCK_CARD"), c.card);
    c.gap = parse_flag(get("NWIIU_LOAD_BLOCK_GAP"), c.gap);
    c.slow_ms = parse_ms(get("NWIIU_LOAD_BLOCK_SLOW_MS"), c.slow_ms);
    return c;
}

// Fed by the FS HLE (guest threads), read once per swap by the renderer. A path opened again
// while it is still among the last kRecent distinct paths is a repeat (streams, re-reads of
// one archive) and is not a load signal.
class OpenFeed {
public:
    static constexpr size_t kRecent = 8;

    static uint64_t hash(std::string_view path) {
        uint64_t h = 1469598103934665603ull;
        for (const char ch : path) {
            h = (h ^ static_cast<unsigned char>(ch)) * 1099511628211ull;
        }
        return h == 0 ? 1 : h;
    }

    void note_open(std::string_view path) {
        const uint64_t h = hash(path);
        std::lock_guard lock(mutex_);
        ++raw_;
        for (const uint64_t r : recent_) {
            if (r == h) {
                return;
            }
        }
        recent_[pos_] = h;
        pos_ = (pos_ + 1) % kRecent;
        distinct_.fetch_add(1, std::memory_order_relaxed);
    }

    uint64_t distinct() const { return distinct_.load(std::memory_order_relaxed); }

private:
    std::mutex mutex_;
    std::array<uint64_t, kRecent> recent_{};
    size_t pos_{0};
    uint64_t raw_{0};
    std::atomic<uint64_t> distinct_{0};
};

inline OpenFeed& open_feed() {
    static OpenFeed feed;
    return feed;
}

// nxboost: mirror of the renderer's LOAD-BLOCK episode (true while an episode is open); read by the Switch
// platform loop to turn the console's load boost on/off. Written by the present path only.
// best5 (Switch splash): true while the frame being presented is a runtime card (boot / prewarm / load card), not a
// plain game picture. Set by the renderer before each present; the splash neither captures nor ends its hold on one.
// best5d: guest (GX2) swaps so far, published by the renderer at each guest swap (runtime cards are not counted);
// the Switch load boost counts these, not SDL presents (a runtime load-card frame ended the boost mid-stall).
inline std::atomic<uint64_t>& guest_swap_count() {
    static std::atomic<uint64_t> n{0};
    return n;
}
// best5d: the CPU boost (FastLoad: GPU at minimum) is on; the splash stall spinner pauses so it never waits on the
// shared GPU queue under g_present_mutex (that blocked the game's own present on HW 12-23).
inline std::atomic<bool>& cpu_boost_flag() {
    static std::atomic<bool> flag{false};
    return flag;
}
inline std::atomic<bool>& card_in_frame_flag() {
    static std::atomic<bool> flag{false};
    return flag;
}
// nxcard: steady_clock ms (progress::now_ms) of the last frame the runtime presented as its own card (shader
// compile card, boot loading card). The Switch splash layer reads it: while cards are being presented the
// card owns the screen (no splash picture over it, no stall spinner over it); a plain game picture clears it.
inline std::atomic<uint64_t>& runtime_card_ms() {
    static std::atomic<uint64_t> ms{0};
    return ms;
}
inline std::atomic<bool>& episode_open_flag() {
    static std::atomic<bool> flag{false};
    return flag;
}

// Read mode, success: the opens that load content (writes are saves, not loads).
inline void note_fs_open(std::string_view path, std::string_view mode, int32_t result) {
    if (result < 0 || mode.empty() || mode[0] != 'r') {
        return;
    }
    open_feed().note_open(path);
}

enum class Reason : uint8_t { none, fs_burst, card, gap, quiet, cap };

inline const char* reason_name(Reason r) {
    switch (r) {
        case Reason::fs_burst: return "fs_burst";
        case Reason::card: return "card";
        case Reason::gap: return "gap";
        case Reason::quiet: return "quiet+tail";
        case Reason::cap: return "cap";
        default: return "none";
    }
}

struct Evidence {
    uint64_t now_ms{0};
    uint64_t opens{0};  // distinct content opens since the previous swap
    bool card{false};
};

class Window {
public:
    explicit Window(Config c = {}) : cfg_(c) {}
    const Config& config() const { return cfg_; }
    uint64_t episodes() const { return episodes_; }
    uint64_t expired() const { return expired_; }
    uint64_t episode_opens() const { return episode_opens_; }
    Reason open_reason() const { return open_reason_; }
    Reason close_reason() const { return close_reason_; }
    // Read from the render thread; written from the present step.
    bool active() const { return active_.load(std::memory_order_relaxed); }

    // One call per presented swap.
    void step(const Evidence& e) {
        if (!cfg_.enabled) {
            return;
        }
        const uint64_t now = e.now_ms;
        // Sliding burst window over the per-swap open counts.
        for (uint64_t i = 0; i < e.opens; ++i) {
            stamps_[stamp_pos_] = now;
            stamp_pos_ = (stamp_pos_ + 1) % kStamps;
            if (stamp_count_ < kStamps) {
                ++stamp_count_;
            }
        }
        uint64_t in_burst = 0;
        for (size_t i = 0; i < stamp_count_; ++i) {
            if (now - stamps_[i] <= cfg_.burst_ms) {
                ++in_burst;
            }
        }
        const bool burst = e.opens > 0 && in_burst >= cfg_.burst_opens;
        const bool card = cfg_.card && e.card;
        const bool slow = cfg_.gap && have_prev_ && now >= prev_ms_ && now - prev_ms_ >= cfg_.slow_ms;
        have_prev_ = true;
        prev_ms_ = now;

        if (loading_) {
            // While loading any content open (or the card) keeps it going.
            if (e.opens > 0 || card || slow) {
                last_trigger_ms_ = now;
            }
            episode_opens_ += e.opens;
        } else if (burst || card || slow) {
            if (!spent_) {
                if (!was_active_) {
                    start_ms_ = now;
                    ++episodes_;
                    episode_opens_ = 0;
                    open_reason_ = burst ? Reason::fs_burst : card ? Reason::card : Reason::gap;
                }
                loading_ = true;
                tail_left_ = 0;
                episode_opens_ += e.opens;
            }
            last_trigger_ms_ = now;
        } else if (e.opens > 0 && spent_) {
            last_trigger_ms_ = now;
        }

        if (loading_ && now - last_trigger_ms_ >= cfg_.quiet_ms) {
            loading_ = false;
            tail_left_ = cfg_.tail_frames;
            close_reason_ = Reason::quiet;
        } else if (!loading_ && tail_left_ > 0) {
            --tail_left_;
        }

        bool on = loading_ || tail_left_ > 0;
        if (on && now - start_ms_ >= cfg_.max_ms) {
            spent_ = true;
            ++expired_;
            loading_ = false;
            tail_left_ = 0;
            close_reason_ = Reason::cap;
            on = false;
        }
        if (spent_ && now - last_trigger_ms_ >= cfg_.quiet_ms) {
            spent_ = false;  // re-arm once the signals have gone quiet
        }
        was_active_ = on;
        active_.store(on, std::memory_order_relaxed);
    }

private:
    static constexpr size_t kStamps = 64;
    Config cfg_;
    std::atomic<bool> active_{false};
    std::array<uint64_t, kStamps> stamps_{};
    size_t stamp_pos_{0};
    size_t stamp_count_{0};
    bool have_prev_{false};
    bool loading_{false};
    bool was_active_{false};
    bool spent_{false};
    uint64_t prev_ms_{0};
    uint64_t last_trigger_ms_{0};
    uint64_t start_ms_{0};
    uint64_t tail_left_{0};
    uint64_t episodes_{0};
    uint64_t expired_{0};
    uint64_t episode_opens_{0};
    Reason open_reason_{Reason::none};
    Reason close_reason_{Reason::none};
};

}  // namespace nwii::runtime::loadblock
