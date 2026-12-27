#pragma once

// Shader-compile progress state (no SDL, no GPU: unit tested in
// tests/shader_cache_test.cpp). Design ported from the nativeps5 Kyty
// compileProgress.h / progressOverlay.h:
//  - relaxed atomic counters fed by the prewarm workers (replay work) and by
//    live compiles (a compile on the render thread that is not replay work);
//  - a pure state machine (`Overlay`) that, given the counters and a clock,
//    decides between Hidden / Card (full screen, prewarm in progress) and
//    Badge (small panel: a live compile stalled a frame by more than
//    kStallMs; shown at least kBadgeHoldMs after the stall).
// The drawing lives in compile_card.h (SDL_Renderer), this file only decides.
//
//   NWIIU_PROGRESS_CARD=0   turns the card/badge off (default on, always on
//                           when something compiles)
//   NWIIU_COMPILE_OVERLAY=0 yoshiload: no corner badge for ASYNC builds (default on). Async
//                           shader/pipeline builds run on worker threads (not live compiles,
//                           no stall), so the badge above never showed for them; with this
//                           word the badge shows "COMPILING n" + a bar while the async queue
//                           has work (kAsyncHoldMs minimum so one quick build does not flash).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::progress {

inline constexpr uint64_t kStallMs = 16;        // a live compile longer than this stalls a frame
inline constexpr uint64_t kBadgeHoldMs = 1200;  // minimum time the badge stays after a stall
inline constexpr uint64_t kCardHoldMs = 250;
inline constexpr uint64_t kAsyncHoldMs = 400;   // async badge stays this long after the queue empties    // card lingers after the work ends
inline constexpr uint64_t kSpinnerMs = 900;     // one spinner revolution

// nxcard: steady card animation. The card frames are drawn by the thread that holds the start behind the
// card (or by the boot-card idle redraw); how often is decided here, not by how long the draw took.
//   NWIIU_CARD_HZ=N  target card rate (default 30, 5..60). The thread sleeps period - cost, never less than
//   `cost` (duty <= 50 %: where the draw is slow, e.g. the Switch CPU canvas, the prewarm threads keep half a
//   core) and never more than kCardMaxDelayMs.
inline constexpr uint64_t kCardDefaultHz = 30;
inline constexpr uint64_t kCardMaxDelayMs = 100;
inline uint64_t card_period_ms(const char* hz_env) {
    uint64_t hz = kCardDefaultHz;
    if (hz_env != nullptr && hz_env[0] != '\0') {
        const uint64_t v = std::strtoull(hz_env, nullptr, 10);
        if (v != 0) hz = std::min<uint64_t>(std::max<uint64_t>(v, 5), 60);
    }
    return 1000 / hz;
}
inline uint64_t card_period_ms() {
    static const uint64_t p = card_period_ms(std::getenv("NWIIU_CARD_HZ"));
    return p;
}
// Milliseconds to sleep after a card frame that took `cost_ms` to draw and present.
inline uint64_t card_delay_ms(uint64_t cost_ms, uint64_t period_ms) {
    const uint64_t d = cost_ms >= period_ms ? cost_ms : std::max(period_ms - cost_ms, cost_ms);
    return std::min<uint64_t>(std::max<uint64_t>(d, 1), kCardMaxDelayMs);
}
// Remaining time of a counted job: linear in the work done so far, shown only once there is a measurement
// (some work done and at least kEtaMinMs elapsed); 0 = unknown. Never grows when the job runs fast.
inline constexpr uint64_t kEtaMinMs = 1500;
inline uint64_t eta_ms(uint64_t done, uint64_t total, uint64_t elapsed_ms) {
    if (total == 0 || done == 0 || done >= total || elapsed_ms < kEtaMinMs) return 0;
    return static_cast<uint64_t>(static_cast<double>(elapsed_ms) * static_cast<double>(total - done) /
                                 static_cast<double>(done));
}
// "0:42", "12:05", "1:02:09"; "" for 0 (unknown).
inline std::string format_eta(uint64_t ms) {
    if (ms == 0) return {};
    const uint64_t s = (ms + 999) / 1000;
    char b[32];
    if (s >= 3600) {
        std::snprintf(b, sizeof b, "%llu:%02llu:%02llu", static_cast<unsigned long long>(s / 3600),
                      static_cast<unsigned long long>(s / 60 % 60), static_cast<unsigned long long>(s % 60));
    } else {
        std::snprintf(b, sizeof b, "%llu:%02llu", static_cast<unsigned long long>(s / 60),
                      static_cast<unsigned long long>(s % 60));
    }
    return b;
}

// csshaderlist R diag NWIIU_SHADER_LIVE_ALL=1 (default off): log every live
// compile as a SHADER-LIVE line, not only the stalls over kStallMs, so a
// rehearsal names each record the shipped list missed.
inline bool should_log_live(uint64_t ms, bool all) { return all || ms > kStallMs; }
inline bool log_live(uint64_t ms) {
    static const bool all = [] {
        const char* v = std::getenv("NWIIU_SHADER_LIVE_ALL");
        return v != nullptr && v[0] == '1';
    }();
    return should_log_live(ms, all);
}

struct Counters {
    // Prewarm (replay of the journal): done counts finished entries (built,
    // skipped or failed alike, so the card always completes).
    std::atomic<uint64_t> replay_total{0}, replay_done{0};
    // Tiered prewarm (default off): tier 1 is built, the rest of the replay runs behind the game.
    std::atomic<bool> replay_bg{false};
    // Tail guard (ShaderCache::hold_for_prewarm_tail): a draw is held until the tail finishes.
    std::atomic<bool> tail_hold{false};
    std::atomic<bool> tail_hold_possible{false};
    // Live compiles (render thread, not replay work).
    std::atomic<int32_t> live{0};
    std::atomic<uint64_t> live_started{0}, live_finished{0};
    // Live compiles that exceeded kStallMs, and their summed milliseconds.
    std::atomic<uint64_t> stalls{0}, stall_ms{0};
    // Monotonic ms stamp of the end of the most recent stalling compile
    // (0 = none yet).
    std::atomic<uint64_t> last_stall_end_ms{0};
    // csshaderlist S0: every live compile by kind, whatever it took (the
    // SHADER-LIVE lines only show the ones over kStallMs). `async` = pipeline
    // builds a draw handed to the NWIIU_SHADER_ASYNC workers (the draw was
    // skipped: pop-in, not a stall, but still a compile the list missed).
    std::atomic<uint64_t> live_translate{0}, live_pipeline{0}, live_async{0};
    // csshaderlist S2: first-launch card phases. phase 1 = scanning the
    // player's shader archives (scan_done / scan_total), 2 = building
    // pipelines (the replay counters above). 0 = no phase card.
    std::atomic<uint32_t> phase{0};
    std::atomic<uint64_t> scan_done{0}, scan_total{0};
    // NWIIU_SHADER_PRETRANSLATE: phase 3 = translating every scanned program
    // the list did not cover (pretr_done / pretr_total).
    std::atomic<uint64_t> pretr_done{0}, pretr_total{0};
};

inline constexpr uint32_t kPhaseNone = 0, kPhaseScan = 1, kPhaseBuild = 2, kPhasePretranslate = 3;
inline constexpr uint32_t kPhaseBackground = 4;  // View only: tiered prewarm finishing behind the game
inline constexpr uint32_t kPhaseAsync = 5;       // View only: async shader/pipeline builds pending

inline bool async_overlay_enabled(const char* v) { return v == nullptr || v[0] != '0'; }
inline bool async_overlay_enabled() {
    static const bool on = async_overlay_enabled(std::getenv("NWIIU_COMPILE_OVERLAY"));
    return on;
}

// What a LiveScope compiles (S0 split of the total live counter).
enum class LiveKind : uint8_t { other, translate, pipeline };

inline Counters& counters() {
    static Counters instance;
    return instance;
}

inline uint64_t now_ms() {
    using namespace std::chrono;
    return static_cast<uint64_t>(
        duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
            .count());
}

// True on the prewarm worker threads: their compiles are not "live".
inline thread_local bool t_replay_thread = false;

inline bool card_enabled() {
    static const bool enabled = [] {
        const char* v = std::getenv("NWIIU_PROGRESS_CARD");
        return v == nullptr || v[0] != '0';
    }();
    return enabled;
}

// RAII: a compile in flight on a non-replay thread. If it takes longer than
// kStallMs it counts as a stall (stutter) and arms the badge.
class LiveScope {
public:
    explicit LiveScope(Counters& c = counters())
        : LiveScope(LiveKind::other, c) {}
    explicit LiveScope(LiveKind kind, Counters& c = counters())
        : c_(c), counted_(!t_replay_thread), start_(now_ms()) {
        if (counted_) {
            c_.live_started.fetch_add(1, std::memory_order_relaxed);
            c_.live.fetch_add(1, std::memory_order_relaxed);
            if (kind == LiveKind::translate) {
                c_.live_translate.fetch_add(1, std::memory_order_relaxed);
            } else if (kind == LiveKind::pipeline) {
                c_.live_pipeline.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
    ~LiveScope() {
        if (!counted_) {
            return;
        }
        const uint64_t end = now_ms();
        const uint64_t took = end - start_;
        if (took > kStallMs) {
            c_.stalls.fetch_add(1, std::memory_order_relaxed);
            c_.stall_ms.fetch_add(took, std::memory_order_relaxed);
            c_.last_stall_end_ms.store(end, std::memory_order_relaxed);
        }
        c_.live.fetch_sub(1, std::memory_order_relaxed);
        c_.live_finished.fetch_add(1, std::memory_order_relaxed);
    }
    LiveScope(const LiveScope&) = delete;
    LiveScope& operator=(const LiveScope&) = delete;

    uint64_t elapsed_ms() const { return now_ms() - start_; }

private:
    Counters& c_;
    bool counted_;
    uint64_t start_;
};

struct Snapshot {
    uint64_t replay_done = 0, replay_total = 0;
    bool replay_bg = false;
    bool tail_hold = false;  // a draw waits for the background tail (ShaderCache::hold_for_prewarm_tail)
    int32_t live = 0;
    uint64_t stalls = 0, stall_ms = 0, last_stall_end_ms = 0;
    uint64_t live_translate = 0, live_pipeline = 0, live_async = 0;
    uint32_t phase = 0;
    uint64_t scan_done = 0, scan_total = 0;
    uint64_t pretr_done = 0, pretr_total = 0;
    // Filled by the caller from shader_async::queue().stats() (not a progress counter).
    uint64_t async_queued = 0, async_finished = 0;  // finished = built + failed
};

inline Snapshot read(const Counters& c = counters()) {
    Snapshot s;
    s.replay_total = c.replay_total.load(std::memory_order_relaxed);
    s.replay_done =
        std::min(c.replay_done.load(std::memory_order_relaxed), s.replay_total);
    s.replay_bg = c.replay_bg.load(std::memory_order_relaxed);
    s.tail_hold = c.tail_hold.load(std::memory_order_relaxed);
    s.live = c.live.load(std::memory_order_relaxed);
    s.stalls = c.stalls.load(std::memory_order_relaxed);
    s.stall_ms = c.stall_ms.load(std::memory_order_relaxed);
    s.last_stall_end_ms = c.last_stall_end_ms.load(std::memory_order_relaxed);
    s.live_translate = c.live_translate.load(std::memory_order_relaxed);
    s.live_pipeline = c.live_pipeline.load(std::memory_order_relaxed);
    s.live_async = c.live_async.load(std::memory_order_relaxed);
    s.phase = c.phase.load(std::memory_order_relaxed);
    s.scan_total = c.scan_total.load(std::memory_order_relaxed);
    s.scan_done = std::min(c.scan_done.load(std::memory_order_relaxed), s.scan_total);
    s.pretr_total = c.pretr_total.load(std::memory_order_relaxed);
    s.pretr_done = std::min(c.pretr_done.load(std::memory_order_relaxed), s.pretr_total);
    return s;
}

// csshaderlist S0: the total live-compile line (every kLiveCountSwaps swaps,
// at NWIIU_EXIT_SWAP and at clean exit), read by tools/pm_shadergate.sh game.
//   SHADER-LIVE-COUNT translate=N pipeline=M async=A stalls=K stall_ms=T swap=S at=<why>
inline constexpr uint64_t kLiveCountSwaps = 600;
inline std::string live_count_line(const Snapshot& s, uint64_t swap, const char* at) {
    char line[256];
    std::snprintf(line, sizeof line,
                  "SHADER-LIVE-COUNT translate=%llu pipeline=%llu async=%llu "
                  "stalls=%llu stall_ms=%llu swap=%llu at=%s",
                  static_cast<unsigned long long>(s.live_translate),
                  static_cast<unsigned long long>(s.live_pipeline),
                  static_cast<unsigned long long>(s.live_async),
                  static_cast<unsigned long long>(s.stalls),
                  static_cast<unsigned long long>(s.stall_ms),
                  static_cast<unsigned long long>(swap), at != nullptr ? at : "");
    return line;
}

enum class Mode : uint8_t { Hidden, Card, Badge };

inline const char* mode_name(Mode m) {
    return m == Mode::Card ? "card" : m == Mode::Badge ? "badge" : "hidden";
}

// What the overlay shows. `fraction` is count based (no ETA): done / total.
struct View {
    Mode mode = Mode::Hidden;
    float fraction = 0.0f;
    uint64_t done = 0, total = 0;
    int32_t live = 0;
    uint64_t stalls = 0;
    uint32_t phase = 0;  // kPhaseScan: "SCANNING SHADERS" card
    uint64_t eta_ms = 0;  // nxcard: remaining time of the counted phase (0 = unknown)
};

// Pure decision: Card while the prewarm replay has work left (or finished
// within kCardHoldMs), else Badge while a live compile is in flight past the
// stall threshold or within kBadgeHoldMs after the last stalling compile.
// `live_since_ms` is the start of the oldest in-flight live compile when
// known (0 = unknown, the badge then waits for the stall to end).
class Overlay {
public:
    explicit Overlay(bool async_badge = false) : async_badge_(async_badge) {}

    View step(const Snapshot& s, uint64_t now) {
        View v;
        v.done = s.replay_done;
        v.total = s.replay_total;
        v.live = s.live;
        v.stalls = s.stalls;
        v.phase = s.phase;
        // nxcard: the ETA clock of the phase on screen starts at its first frame (a phase change restarts it).
        if (s.phase != eta_phase_ || eta_t0_ == 0) {
            eta_phase_ = s.phase;
            eta_t0_ = now;
        }
        if (s.phase == kPhaseScan) {
            // The scan learns its total as it goes (files, then VS jobs), so
            // its raw fraction can step back: the bar never does.
            v.mode = Mode::Card;
            v.done = s.scan_done;
            v.total = s.scan_total;
            const float f = s.scan_total == 0 ? 0.0f
                                              : static_cast<float>(s.scan_done) /
                                                    static_cast<float>(s.scan_total);
            scan_fraction_ = std::max(scan_fraction_, f);
            v.fraction = scan_fraction_;
            v.eta_ms = eta_ms(v.done, v.total, now - eta_t0_);
            card_until_ = now + kCardHoldMs;
            return v;
        }
        if (s.phase == kPhasePretranslate) {
            v.mode = Mode::Card;
            v.done = s.pretr_done;
            v.total = s.pretr_total;
            const float f = s.pretr_total == 0 ? 0.0f
                                               : static_cast<float>(s.pretr_done) /
                                                     static_cast<float>(s.pretr_total);
            pretr_fraction_ = std::max(pretr_fraction_, f);
            v.fraction = pretr_fraction_;
            v.eta_ms = eta_ms(v.done, v.total, now - eta_t0_);
            card_until_ = now + kCardHoldMs;
            return v;
        }
        const bool replaying = s.replay_total != 0 && s.replay_done < s.replay_total;
        if (replaying && s.replay_bg && s.tail_hold) {
            // A draw (room load) is held until the tail is built: the full card, bar = whole list.
            v.mode = Mode::Card;
            v.fraction = static_cast<float>(s.replay_done) / static_cast<float>(s.replay_total);
            v.eta_ms = eta_ms(s.replay_done, s.replay_total, now - eta_t0_);
            card_until_ = now + kCardHoldMs;
            return v;
        }
        if (replaying && s.replay_bg) {
            // Tier 1 is built and the game runs: the remaining records show as the small badge.
            v.mode = Mode::Badge;
            v.phase = kPhaseBackground;
            return v;
        }
        if (replaying) {
            card_until_ = now + kCardHoldMs;
        }
        if (replaying || now < card_until_) {
            v.mode = Mode::Card;
            v.fraction = s.replay_total == 0
                             ? 0.0f
                             : static_cast<float>(s.replay_done) /
                                   static_cast<float>(s.replay_total);
            v.eta_ms = replaying ? eta_ms(s.replay_done, s.replay_total, now - eta_t0_) : 0;
            return v;
        }
        if (s.last_stall_end_ms != 0 && s.last_stall_end_ms != seen_stall_end_) {
            seen_stall_end_ = s.last_stall_end_ms;
            badge_until_ = std::max(badge_until_, now + kBadgeHoldMs);
        }
        if (async_badge_) {
            // Episode = from the first pending async build until the queue is empty again;
            // the bar is built/queued within the episode.
            const uint64_t pending =
                s.async_queued > s.async_finished ? s.async_queued - s.async_finished : 0;
            if (pending > 0) {
                if (!async_open_) {
                    async_open_ = true;
                    async_q0_ = s.async_queued - pending;
                    async_f0_ = s.async_finished;
                }
                async_until_ = now + kAsyncHoldMs;
            }
            if (async_open_ && (pending > 0 || now < async_until_)) {
                v.mode = Mode::Badge;
                v.phase = kPhaseAsync;
                v.total = s.async_queued - async_q0_;
                v.done = std::min(s.async_finished - async_f0_, v.total);
                v.live = static_cast<int32_t>(std::min<uint64_t>(pending, 1u << 30));
                v.fraction = v.total == 0 ? 1.0f
                                          : static_cast<float>(v.done) / static_cast<float>(v.total);
                return v;
            }
            async_open_ = false;
        }
        if (s.live > 0 || now < badge_until_) {
            v.mode = Mode::Badge;
        }
        return v;
    }

private:
    bool async_badge_ = false, async_open_ = false;
    uint64_t async_until_ = 0, async_q0_ = 0, async_f0_ = 0;
    uint64_t card_until_ = 0, badge_until_ = 0, seen_stall_end_ = 0;
    float scan_fraction_ = 0.0f, pretr_fraction_ = 0.0f;
    uint32_t eta_phase_ = ~0u;
    uint64_t eta_t0_ = 0;
};

// "compiling shaders 312/510", "compiling shader (live) 3", "" when idle.
inline std::string format_status(const View& v) {
    if (v.mode == Mode::Card) {
        return std::string(v.phase == kPhaseScan          ? "scanning shaders "
                           : v.phase == kPhasePretranslate ? "translating shaders "
                                                           : "compiling shaders ") +
               std::to_string(v.done) + "/" + std::to_string(v.total);
    }
    if (v.mode == Mode::Badge && v.phase == kPhaseAsync) {
        return "compiling " + std::to_string(v.live) + " (" + std::to_string(v.done) + "/" +
               std::to_string(v.total) + ")";
    }
    if (v.mode == Mode::Badge && v.phase == kPhaseBackground) {
        return "compiling shaders (background) " + std::to_string(v.done) + "/" + std::to_string(v.total);
    }
    if (v.mode == Mode::Badge) {
        return "compiling shader (live) " + std::to_string(v.stalls);
    }
    return {};
}

}  // namespace nwii::runtime::progress
