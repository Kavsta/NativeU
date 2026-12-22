#pragma once

// nu-pad fast path: lock-free latest-state handoff for the host pad.
//
// One writer (the pad poll thread, or the SDL main thread for keyboard / DSU),
// any number of readers (the guest thread inside VPADRead / KPADRead). A
// seqlock over relaxed 32-bit words: the writer never waits, a reader retries
// only while a publish is in flight (a few words), nothing allocates, and the
// guest read never takes a mutex or waits for the SDL main thread. The same
// design as nativeps5's Keel pad thread (published state read at the guest's
// read time, work/research/padbench-2026-12-19.md): the poll cadence of the
// producer is decoupled from the render / present cadence of the main thread,
// so a 10 fps hub no longer means 100 ms-old stick data.

#include "runtime/vpad_input.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace nwii::runtime {

template <class T>
class SeqLatch {
    static_assert(std::is_trivially_copyable_v<T>);
    static constexpr size_t kWords = (sizeof(T) + 3) / 4;

public:
    // Single writer at a time (callers serialise multiple writers themselves).
    void publish(const T& value) {
        uint32_t words[kWords]{};
        std::memcpy(words, &value, sizeof(T));
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1, std::memory_order_relaxed);  // odd = write in flight
        std::atomic_thread_fence(std::memory_order_release);
        for (size_t i = 0; i < kWords; ++i) words_[i].store(words[i], std::memory_order_relaxed);
        seq_.store(s + 2, std::memory_order_release);
        stamp_.store(++count_, std::memory_order_relaxed);
    }

    T load() const {
        uint32_t words[kWords];
        for (;;) {
            const uint32_t s0 = seq_.load(std::memory_order_acquire);
            if (s0 & 1u) continue;
            for (size_t i = 0; i < kWords; ++i) words[i] = words_[i].load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq_.load(std::memory_order_relaxed) == s0) break;
        }
        T value;
        std::memcpy(&value, words, sizeof(T));
        return value;
    }

    uint64_t publishes() const { return stamp_.load(std::memory_order_relaxed); }

private:
    std::atomic<uint32_t> seq_{0};
    std::atomic<uint32_t> words_[kWords]{};
    uint64_t count_{};  // writer-owned
    std::atomic<uint64_t> stamp_{0};
};

// Combine the main-thread sample (keyboard + DSU) with the fast gamepad
// sample. Same rules the main thread used when it read both itself: buttons
// OR; per stick the larger magnitude wins; a pressed keyboard stick beats both
// (the keyboard magnitude is 1, a gamepad stick never exceeds 1, so ties go to
// the main sample).
inline VpadInput merge_pad_samples(const VpadInput& main, const VpadInput& pad) {
    VpadInput out = main;
    out.buttons |= pad.buttons;
    for (size_t i = 0; i < out.sticks.size(); i += 2) {
        const float m = main.sticks[i] * main.sticks[i] + main.sticks[i + 1] * main.sticks[i + 1];
        const float p = pad.sticks[i] * pad.sticks[i] + pad.sticks[i + 1] * pad.sticks[i + 1];
        if (p > m) {
            out.sticks[i] = pad.sticks[i];
            out.sticks[i + 1] = pad.sticks[i + 1];
        }
    }
    return out;
}

}  // namespace nwii::runtime
