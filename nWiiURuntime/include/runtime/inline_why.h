#pragma once

// inltrans: why a shader translation runs in-line on the render thread although
// NWIIU_SHADER_ASYNC is on, and the load-window async word.
//
//   NWIIU_SHADER_INLINE_WHY=1   (default off) count every in-line path of
//                                cached_shader_or_null by reason, with the live
//                                translates (disk-cache misses = real work) each
//                                reason caused. Line every kLiveCountSwaps swaps
//                                and at exit:
//     SHADER-INLINE-WHY calls=a,b,.. live=a,b,.. reasons=<names> swap=S
//   NWIIU_LOAD_BLOCK_ASYNC=1    (default off) inside a NWIIU_LOAD_BLOCK window a
//                                translation miss goes to the async pool like in
//                                gameplay (the draw is skipped; PRESENT_HOLD keeps
//                                the last complete frame) instead of translating
//                                in-line. Pipelines were already async there, so
//                                this adds no new class of skipped draw. Once the
//                                shader is ready the draw is exactly the in-line one.
//
// Cold Yoshi W1-1 (coldasync, 8 threads): all 99 live translates were the load
// window path (LOAD-BLOCK inline_builds 2 -> 745 in swaps 628-659, 37 stalls).

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::runtime::inlinewhy {

enum class Reason : uint8_t {
    async_off,    // NWIIU_SHADER_ASYNC off: every miss is in-line (by design)
    memo_cap,     // async memo at its cap (translation_cap) -> sync memo path
    load_block,   // NWIIU_LOAD_BLOCK window open (in-line so the level appears complete)
    skip_cap,     // queue verdict inline_build (MAX_SKIP_MS / failed key)
    ready_lost,   // queue said ready but the result was not adoptable
    count_
};

inline constexpr std::array<const char*, static_cast<size_t>(Reason::count_)> kNames{
    "async_off", "memo_cap", "load_block", "skip_cap", "ready_lost"};

inline const char* name(Reason r) {
    const auto i = static_cast<size_t>(r);
    return i < kNames.size() ? kNames[i] : "?";
}

inline bool flag_on(const char* v) { return v != nullptr && v[0] != '\0' && v[0] != '0'; }

// Render-thread only (no atomics needed).
class Counts {
public:
    void note(Reason r, uint64_t live_translates) {
        const auto i = static_cast<size_t>(r);
        if (i >= calls_.size()) return;
        ++calls_[i];
        live_[i] += live_translates;
    }
    uint64_t calls(Reason r) const { return calls_[static_cast<size_t>(r)]; }
    uint64_t live(Reason r) const { return live_[static_cast<size_t>(r)]; }
    uint64_t live_total() const {
        uint64_t t = 0;
        for (const auto v : live_) t += v;
        return t;
    }
    std::string line(uint64_t swap) const {
        std::string calls, live, names;
        for (size_t i = 0; i < calls_.size(); ++i) {
            const char* sep = i == 0 ? "" : ",";
            calls += sep + std::to_string(calls_[i]);
            live += sep + std::to_string(live_[i]);
            names += std::string(sep) + kNames[i];
        }
        return "SHADER-INLINE-WHY calls=" + calls + " live=" + live + " reasons=" + names +
               " swap=" + std::to_string(swap);
    }

private:
    std::array<uint64_t, static_cast<size_t>(Reason::count_)> calls_{};
    std::array<uint64_t, static_cast<size_t>(Reason::count_)> live_{};
};

// Pure decision for a translation miss inside cached_shader_or_null (async on,
// memo not full): true = translate in-line on the render thread for the load
// window, false = go to the async queue.
inline bool load_window_inline(bool load_window_active, bool load_block_async) {
    return load_window_active && !load_block_async;
}

}  // namespace nwii::runtime::inlinewhy
