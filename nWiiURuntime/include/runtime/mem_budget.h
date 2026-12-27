#pragma once

// nxmembudget (2026-12-23): runtime memory governor, generic (Switch + Mac), header-only.
//
// Word NWIIU_MEMBUDGET: unset/0 = off (nothing runs, nothing logged); census = sources are sampled and logged,
// no trimming; 1/govern = census + trimming under pressure.
// NWIIU_MEMBUDGET_LEVELS=<low>,<mid>,<high>[,<hysteresis>] in MiB of headroom (default 400,200,100,48).
//
// The platform supplies "headroom" (bytes the process can still allocate: on the Switch the libnx heap capacity
// minus the malloc arena, on the Mac a budget minus the physical footprint). The governor turns it into a
// pressure level with hysteresis and, at low/mid/high, asks the registered trimmers in registration order
// (= priority: cold staging first, then re-loadable caches, then rings) to free the missing bytes. Trimmers only
// free what is re-loadable and idle: pick_lru() never returns a pinned entry, one younger than min_age, or one
// whose GPU fence has not completed.
//
// Census: sources are named byte counters, sampled on demand (pull, no per-allocation cost); push counters
// (charge/credit) exist for code that wants to account at allocation time.

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <chrono>
#include <vector>

#if defined(__APPLE__) && !defined(NWIIU_PLATFORM_SWITCH)
#include <mach/mach.h>
#include <sys/sysctl.h>
#endif

namespace nwii::runtime::membudget {

inline constexpr uint64_t kMiB = uint64_t{1} << 20;

enum class Level : uint8_t { ok = 0, low = 1, mid = 2, high = 3 };

inline const char* level_name(Level l) {
    switch (l) {
    case Level::ok: return "ok";
    case Level::low: return "low";
    case Level::mid: return "mid";
    case Level::high: return "high";
    }
    return "?";
}

enum class Mode : uint8_t { off = 0, census = 1, govern = 2 };

inline Mode mode_from(const char* v) {
    if (v == nullptr || v[0] == '\0' || std::strcmp(v, "0") == 0) return Mode::off;
    if (std::strcmp(v, "census") == 0) return Mode::census;
    if (std::strcmp(v, "1") == 0 || std::strcmp(v, "govern") == 0) return Mode::govern;
    return Mode::off;
}

struct Thresholds {
    uint64_t low{400 * kMiB};
    uint64_t mid{200 * kMiB};
    uint64_t high{100 * kMiB};
    uint64_t hysteresis{48 * kMiB};
    uint64_t of(Level l) const { return l == Level::low ? low : l == Level::mid ? mid : l == Level::high ? high : 0; }
};

// "400,200,100[,48]" (MiB). Malformed or non-decreasing input keeps the defaults.
inline Thresholds thresholds_from(const char* v) {
    Thresholds t;
    if (v == nullptr || v[0] == '\0') return t;
    unsigned long long a = 0, b = 0, c = 0, h = 48;
    const int n = std::sscanf(v, "%llu,%llu,%llu,%llu", &a, &b, &c, &h);
    if (n < 3 || !(a > b && b > c)) return t;
    return {a * kMiB, b * kMiB, c * kMiB, h * kMiB};
}

// A worse level is entered as soon as headroom falls below its threshold; a better level only once headroom is
// above the current level's threshold + hysteresis (no flapping around a threshold).
inline Level next_level(uint64_t headroom, Level prev, const Thresholds& t) {
    Level raw = Level::ok;
    if (headroom < t.high) raw = Level::high;
    else if (headroom < t.mid) raw = Level::mid;
    else if (headroom < t.low) raw = Level::low;
    if (raw >= prev) return raw;
    // improving: step down one level at a time, each only past its threshold + hysteresis
    Level l = prev;
    while (l > raw && headroom >= t.of(l) + t.hysteresis) l = static_cast<Level>(static_cast<uint8_t>(l) - 1);
    return l;
}

// ---------------------------------------------------------------- eviction picking (generic LRU)
struct Candidate {
    uint64_t id{};          // caller's handle
    uint64_t bytes{};
    uint64_t last_use{};    // swap / tick of last use (same clock as `now`)
    uint64_t fence{};       // newest GPU submit that reads it (0 = none)
    bool pinned{false};     // in use by an open command buffer / mapped / locked by the owner
};

// Least recently used first, until `want` bytes are picked. Never picks: pinned entries, entries used within the
// last `min_age` (now - last_use < min_age), entries whose fence is newer than `completed_fence`.
inline std::vector<uint64_t> pick_lru(std::vector<Candidate> c, uint64_t want, uint64_t now, uint64_t min_age,
                                      uint64_t completed_fence) {
    std::vector<uint64_t> out;
    if (want == 0) return out;
    std::sort(c.begin(), c.end(), [](const Candidate& a, const Candidate& b) {
        return a.last_use != b.last_use ? a.last_use < b.last_use : a.id < b.id;
    });
    uint64_t got = 0;
    for (const auto& e : c) {
        if (got >= want) break;
        if (e.pinned) continue;
        if (e.fence > completed_fence) continue;
        if (now < e.last_use + min_age) break;  // sorted by age: everything after is younger
        out.push_back(e.id);
        got += e.bytes;
    }
    return out;
}

// Minimum age (in the owner's use clock) that a trim may evict at a given level: the deeper the pressure, the
// younger the entries that may go (high = anything not used in the last couple of frames).
inline uint64_t min_age_for(Level l, uint64_t normal_age) {
    switch (l) {
    case Level::ok: return normal_age;
    case Level::low: return std::max<uint64_t>(normal_age / 2, 2);
    case Level::mid: return std::max<uint64_t>(normal_age / 8, 2);
    case Level::high: return 2;
    }
    return normal_age;
}

// ---------------------------------------------------------------- governor
class Governor {
public:
    using BytesFn = std::function<uint64_t()>;
    // want = bytes still missing; returns the bytes it released (or scheduled for release once fences pass).
    using TrimFn = std::function<uint64_t(uint64_t want, Level level)>;

    struct Step {
        Level level{Level::ok};
        Level prev{Level::ok};
        uint64_t headroom{};
        uint64_t want{};
        uint64_t freed{};
        int trimmers_run{};
        bool trimmed{false};
    };

    void set_thresholds(const Thresholds& t) { thr_ = t; }
    const Thresholds& thresholds() const { return thr_; }
    void set_mode(Mode m) { mode_ = m; }
    Mode mode() const { return mode_; }
    // Trimming at the same or a better level runs at most once per interval; a worse level trims at once.
    void set_min_interval_ms(uint64_t ms) { min_interval_ms_ = ms; }

    size_t add_source(std::string name, BytesFn fn) {
        std::lock_guard g(mu_);
        sources_.push_back({std::move(name), std::move(fn)});
        return sources_.size() - 1;
    }
    size_t add_trimmer(std::string name, Level min_level, TrimFn fn) {
        std::lock_guard g(mu_);
        trimmers_.push_back({std::move(name), min_level, std::move(fn), 0, 0});
        return trimmers_.size() - 1;
    }
    // push accounting (any thread)
    size_t add_counter(std::string name) {
        std::lock_guard g(mu_);
        counters_.push_back(std::make_unique<Counter>());
        counters_.back()->name = std::move(name);
        const size_t id = counters_.size() - 1;
        Counter* c = counters_.back().get();
        sources_.push_back({counters_.back()->name, [c] { return c->bytes.load(std::memory_order_relaxed); }});
        return id;
    }
    void charge(size_t id, uint64_t bytes) { counter(id).bytes.fetch_add(bytes, std::memory_order_relaxed); }
    void credit(size_t id, uint64_t bytes) {
        auto& b = counter(id).bytes;
        uint64_t cur = b.load(std::memory_order_relaxed);
        while (!b.compare_exchange_weak(cur, cur > bytes ? cur - bytes : 0, std::memory_order_relaxed)) {
        }
    }

    // One governor step with the current headroom. In census mode only the level is tracked.
    Step step(uint64_t headroom, uint64_t now_ms) {
        std::lock_guard g(mu_);
        Step s;
        s.prev = level_.load(std::memory_order_relaxed);
        s.headroom = headroom;
        s.level = next_level(headroom, s.prev, thr_);
        level_.store(s.level, std::memory_order_relaxed);
        if (s.level < s.prev) ++improvements_;
        if (s.level > s.prev) ++escalations_;
        if (s.level == Level::ok || mode_ != Mode::govern) return s;
        const bool worse = s.level > s.prev;
        if (!worse && last_trim_ms_ != 0 && now_ms < last_trim_ms_ + min_interval_ms_) return s;
        const uint64_t target = thr_.low + thr_.hysteresis;
        s.want = target > headroom ? target - headroom : 0;
        uint64_t left = s.want;
        for (auto& t : trimmers_) {
            if (left == 0) break;
            if (t.min_level > s.level) continue;
            const uint64_t got = t.fn(left, s.level);
            ++t.calls;
            t.freed += got;
            s.freed += got;
            ++s.trimmers_run;
            left = got >= left ? 0 : left - got;
        }
        s.trimmed = true;
        last_trim_ms_ = now_ms == 0 ? 1 : now_ms;
        ++trim_steps_;
        freed_total_ += s.freed;
        return s;
    }

    Level level() const { return level_.load(std::memory_order_relaxed); }

    // "name=<MiB> ..." of every source (sampled now) + "sum=<MiB>"; MiB with one decimal.
    std::string census_line() const {
        std::lock_guard g(mu_);
        std::string out;
        uint64_t sum = 0;
        char buf[96];
        for (const auto& s : sources_) {
            const uint64_t b = s.fn ? s.fn() : 0;
            sum += b;
            std::snprintf(buf, sizeof buf, "%s%s=%.1f", out.empty() ? "" : " ", s.name.c_str(), double(b) / double(kMiB));
            out += buf;
        }
        std::snprintf(buf, sizeof buf, " sum=%.1f", double(sum) / double(kMiB));
        out += buf;
        return out;
    }
    // "trims=<steps> freed=<MiB> up=<n> down=<n> <name>:<calls>/<MiB> ..."
    std::string trim_line() const {
        std::lock_guard g(mu_);
        char buf[96];
        std::snprintf(buf, sizeof buf, "trims=%llu freed=%.1f up=%llu down=%llu", (unsigned long long)trim_steps_,
                      double(freed_total_) / double(kMiB), (unsigned long long)escalations_,
                      (unsigned long long)improvements_);
        std::string out = buf;
        for (const auto& t : trimmers_) {
            std::snprintf(buf, sizeof buf, " %s:%llu/%.1f", t.name.c_str(), (unsigned long long)t.calls,
                          double(t.freed) / double(kMiB));
            out += buf;
        }
        return out;
    }
    uint64_t source_bytes(const std::string& name) const {
        std::lock_guard g(mu_);
        for (const auto& s : sources_)
            if (s.name == name) return s.fn ? s.fn() : 0;
        return 0;
    }
    void reset() {
        std::lock_guard g(mu_);
        sources_.clear();
        trimmers_.clear();
        counters_.clear();
        level_.store(Level::ok);
        last_trim_ms_ = trim_steps_ = freed_total_ = escalations_ = improvements_ = 0;
    }

private:
    struct Source {
        std::string name;
        BytesFn fn;
    };
    struct Trimmer {
        std::string name;
        Level min_level;
        TrimFn fn;
        uint64_t calls;
        uint64_t freed;
    };
    struct Counter {
        std::string name;
        std::atomic<uint64_t> bytes{0};
    };
    Counter& counter(size_t id) { return *counters_.at(id); }

    mutable std::mutex mu_;
    Thresholds thr_{};
    Mode mode_{Mode::off};
    uint64_t min_interval_ms_{250};
    std::vector<Source> sources_;
    std::vector<Trimmer> trimmers_;
    std::vector<std::unique_ptr<Counter>> counters_;
    std::atomic<Level> level_{Level::ok};
    uint64_t last_trim_ms_{0}, trim_steps_{0}, freed_total_{0}, escalations_{0}, improvements_{0};
};

inline Governor& global() {
    static Governor g;
    return g;
}

// ---------------------------------------------------------------- cross-thread trim requests
// A trimmer on the governor's thread cannot touch a cache owned by another thread (the renderer's textures live
// on the render thread). It posts a request (bytes wanted + level); the owner takes it at its next safe point,
// evicts with pick_lru(), and reports what it released.
class TrimRequest {
public:
    void post(uint64_t want, Level level) {
        want_.store(want, std::memory_order_relaxed);
        level_.store(static_cast<uint8_t>(level), std::memory_order_release);
    }
    // Owner side: returns true (and the request) once; clears it.
    bool take(uint64_t& want, Level& level) {
        const uint8_t l = level_.exchange(0, std::memory_order_acq_rel);
        if (l == 0) return false;
        level = static_cast<Level>(l);
        want = want_.load(std::memory_order_relaxed);
        return true;
    }
    bool pending() const { return level_.load(std::memory_order_acquire) != 0; }
    void report_released(uint64_t bytes) { released_.fetch_add(bytes, std::memory_order_relaxed); }
    uint64_t released() const { return released_.load(std::memory_order_relaxed); }
    // owner publishes its current resident bytes for the census
    void publish_bytes(uint64_t b) { bytes_.store(b, std::memory_order_relaxed); }
    uint64_t bytes() const { return bytes_.load(std::memory_order_relaxed); }

private:
    std::atomic<uint64_t> want_{0};
    std::atomic<uint8_t> level_{0};
    std::atomic<uint64_t> released_{0};
    std::atomic<uint64_t> bytes_{0};
};

// The renderer's decoded-texture cache (wiiu_renderer.h tex_budget_sweep).
inline TrimRequest& textures() {
    static TrimRequest r;
    return r;
}

inline Mode env_mode() {
    static const Mode m = mode_from(std::getenv("NWIIU_MEMBUDGET"));
    return m;
}

// ---------------------------------------------------------------- Mac host governor
// NWIIU_MEMBUDGET_MB=<n>: the process budget on the Mac (default: half the physical memory). Headroom = budget -
// physical footprint (what Activity Monitor shows as Memory). The renderer starts it (wiiu_renderer.h) with the
// texture trimmer; the Switch drives the governor from nx_main with the libnx heap instead.
inline uint64_t budget_from(const char* mb, uint64_t physical) {
    if (mb != nullptr && mb[0] != '\0') {
        const unsigned long long v = std::strtoull(mb, nullptr, 10);
        if (v > 0) return uint64_t{v} * kMiB;
    }
    return physical / 2;
}
inline uint64_t headroom_of(uint64_t budget, uint64_t footprint) { return budget > footprint ? budget - footprint : 0; }

#if defined(__APPLE__) && !defined(NWIIU_PLATFORM_SWITCH)
inline uint64_t host_footprint() {
    task_vm_info_data_t info{};
    mach_msg_type_number_t n = TASK_VM_INFO_COUNT;
    if (task_info(mach_task_self(), TASK_VM_INFO, reinterpret_cast<task_info_t>(&info), &n) != KERN_SUCCESS) return 0;
    return info.phys_footprint;
}
inline uint64_t host_physical() {
    uint64_t mem = 0;
    size_t len = sizeof mem;
    return sysctlbyname("hw.memsize", &mem, &len, nullptr, 0) == 0 ? mem : 0;
}
// Starts once (idempotent). Samples every 250 ms; logs "nxmb:" to stderr every 10 s and at level changes.
inline void start_host_governor() {
    static std::once_flag once;
    std::call_once(once, [] {
        if (env_mode() == Mode::off) return;
        auto& g = global();
        g.set_mode(env_mode());
        g.set_thresholds(thresholds_from(std::getenv("NWIIU_MEMBUDGET_LEVELS")));
        g.add_source("footprint", [] { return host_footprint(); });
        g.add_source("tex", [] { return textures().bytes(); });
        g.add_trimmer("tex", Level::low, [](uint64_t want, Level level) {
            const uint64_t have = textures().bytes();
            if (have == 0) return uint64_t{0};
            textures().post(want, level);
            return std::min(want, have);
        });
        const uint64_t budget = budget_from(std::getenv("NWIIU_MEMBUDGET_MB"), host_physical());
        std::thread([budget] {
            const auto t0 = std::chrono::steady_clock::now();
            Level logged = Level::ok;
            uint64_t min_h = ~uint64_t{0}, last_log = 0;
            for (;;) {
                const uint64_t ms = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now() - t0).count()) + 1;
                const uint64_t h = headroom_of(budget, host_footprint());
                min_h = std::min(min_h, h);
                const auto st = global().step(h, ms);
                if (st.level != logged || ms >= last_log + 10000) {
                    logged = st.level;
                    last_log = ms;
                    std::fprintf(stderr, "nxmb: level=%s headroom=%llu min=%llu budget=%llu MiB | %s | %s tex_released=%.1f\n",
                                 level_name(st.level), (unsigned long long)(h >> 20), (unsigned long long)(min_h >> 20),
                                 (unsigned long long)(budget >> 20), global().census_line().c_str(),
                                 global().trim_line().c_str(), double(textures().released()) / double(kMiB));
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(250));
            }
        }).detach();
    });
}
#endif

}  // namespace nwii::runtime::membudget
