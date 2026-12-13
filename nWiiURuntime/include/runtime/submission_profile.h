#pragma once

#include <array>
#include <mutex>
#include <thread>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <string_view>

namespace nwii::runtime::submission_profile {

// CPU scopes are inclusive. A producer handoff can overlap worker encoding.
// A fence wait measures host blocking, never device execution time.
enum Kind { Draw, Encode, InlineEncode, Reserve, Drain, Scan, Fence, Present, Callback, Count };
inline const bool enabled = [] {
    auto* value = std::getenv("NWIIU_MP10_PROFILE");
    return value && std::string_view(value) == "1";
}();
struct alignas(64) Total {
    std::mutex mutex;
    uint64_t samples{}, cpu{}, elapsed{};
};
inline std::array<Total, Count> totals{};

inline uint64_t cpu_ns() noexcept {
#if defined(CLOCK_THREAD_CPUTIME_ID)
    timespec t{};
    if (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t) == 0)
        return uint64_t(t.tv_sec) * 1000000000 + t.tv_nsec;
#endif
    return 0;
}

struct Stamp {
    using Clock = std::chrono::steady_clock;
    Clock::time_point wall{};
    uint64_t cpu{};
    std::thread::id thread{};
    static Stamp start() noexcept {
        return {Clock::now(), cpu_ns(), std::this_thread::get_id()};
    }
    void record(Kind kind) const noexcept {
        if (thread != std::this_thread::get_id()) return;
        const auto end = cpu_ns();
        const auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(
            Clock::now() - wall).count();
        auto& total = totals[kind];
        std::lock_guard lock(total.mutex);
        ++total.samples;
        total.elapsed += ns;
        if (cpu && end >= cpu) total.cpu += end - cpu;
    }
};

template<Kind K>
struct Scope {
    static constexpr unsigned stride = K == Draw || K == Encode || K == InlineEncode ? 32 : K == Reserve ? 8 : 1;
    Stamp stamp;
    bool active = false;
    Scope() noexcept {
        if (!enabled) return;
        if constexpr (stride > 1) {
            // Vary the phase to avoid repeatedly sampling the same batch slot.
            static thread_local uint32_t phase = 1;
            phase = phase * 1664525u + 1013904223u;
            if (phase >= (uint64_t{1} << 32) / stride) return;
        }
        stamp = Stamp::start();
        active = true;
    }
    ~Scope() { if (active) stamp.record(K); }
};

inline bool boundary(uint64_t swap) {
    const char* cursor = std::getenv("NWIIU_PROFILE_BOUNDARIES");
    while (cursor && *cursor) {
        char* end = nullptr;
        const auto number = std::strtoull(cursor, &end, 10);
        if (cursor == end || (*end && *end != ',')) return false;
        if (number == swap) return true;
        cursor = *end ? end + 1 : nullptr;
    }
    return false;
}

inline void flush(uint64_t swap) {
    constexpr std::array names{"draw", "worker_encode", "inline_encode", "reserve", "drain", "scan",
                               "fence", "present", "task_callback"};
    constexpr std::array<unsigned, Count> stride{Scope<Draw>::stride, Scope<Encode>::stride,
                                                Scope<InlineEncode>::stride, Scope<Reserve>::stride, 1, 1, 1, 1, 1};
    for (size_t k = 0; k < Count; ++k) {
        auto& t = totals[k];
        uint64_t samples, cpu, elapsed;
        {
            // Publish a coherent sample even if a worker straddles the swap.
            std::lock_guard lock(t.mutex);
            samples = t.samples;
            cpu = t.cpu;
            elapsed = t.elapsed;
            t.samples = t.cpu = t.elapsed = 0;
        }
        std::fprintf(stderr, "SUBMIT-PROFILE swap=%llu scope=%s stride=%u samples=%llu cpu_ns=%llu elapsed_ns=%llu\n",
                     (unsigned long long)swap, names[k], stride[k],
                     (unsigned long long)samples,
                     (unsigned long long)cpu,
                     (unsigned long long)elapsed);
    }
}

} // namespace nwii::runtime::submission_profile
