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
        // nxseqlock: count inside the write window, so a load() that returns this value (acquire on seq_) is
        // always followed by publishes() >= its count (was stored after seq_: a reader could see the new data
        // and the old count -- pad_fast_test 'no publishes while no pad is connected' flaked under load/TSan)
        stamp_.store(++count_, std::memory_order_relaxed);
        seq_.store(s + 2, std::memory_order_release);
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

// nxinput: press stretch (NWIIU_PAD_MIN_READS=n, 0/unset = off). At low frame rates (Switch NRO: 5-20 fps on the
// title) a normal tap lasts one VPADRead or falls between two reads, and the title ignores it (Ryujinx: single-read
// A presses never left the boot screen; the pad script holds A for 4 swaps). Every button that went down -- seen by
// the guest read (held now, not held at the previous read) or caught between reads by the pad thread (`downs`) --
// is reported held for at least n consecutive reads. Pure; unit tested (pad_press_stretch_test).
struct PressStretch {
    uint8_t left[32]{};
    uint32_t prev{0};
    uint32_t apply(uint32_t held, uint32_t downs, unsigned min_reads) {
        const uint32_t start = downs | (held & ~prev);
        prev = held;
        if (min_reads == 0) return held;
        const uint8_t n = static_cast<uint8_t>(min_reads > 255 ? 255 : min_reads);
        uint32_t out = held;
        for (int b = 0; b < 32; ++b) {
            const uint32_t m = 1u << b;
            if (start & m) left[b] = n;
            if (left[b] != 0) {
                out |= m;
                --left[b];
            }
        }
        return out;
    }
};

// nxlatch: frame-based press latch (NWIIU_PAD_LATCH_FRAMES=n, 0/unset = off). The title detects a press as an edge
// between its own frames, so at 5-6 fps a frame lasts ~200 ms and a tap that is released before the game's next
// poll, or that only the pad thread saw, is lost. PressStretch counts reads (a game that reads VPAD three times
// per frame burns its latch inside one frame). Here every press edge becomes a queued press that is reported held
// for at least n whole game frames (frame = swap count change, with a read-count fallback for loops that do not
// swap) and is followed by at least one released frame; further queued presses play out one per held+release
// frame pair, so press-release-press inside one slow frame gives two presses over successive frames. Physical
// holds longer than that stay held and release at once. Pure; unit tested (pad_frame_latch_test).
struct FrameLatch {
    static constexpr unsigned kMaxQueue = 4;
    static constexpr unsigned kMaxReadsPerFrame = 24;  // no swap for this many reads: treat as a new frame
    // nxreview: an edge seen without its pad-thread count waits this many reads for the count (a game may read VPAD
    // several times within microseconds, before the 1 ms pad thread has counted the press the sample already shows)
    static constexpr uint8_t kUncountedReads = 16;
    enum Phase : uint8_t { idle, hold, gap };
    struct Btn {
        Phase phase{idle};
        uint8_t q{0};
        uint8_t adv{0};
        uint8_t pend{0};      // nxreview: queued edges not matched by a pad-thread count yet
        uint8_t pend_age{0};  // reads since the last such edge
    };
    Btn btn[32]{};
    uint32_t prev{0};
    uint32_t frame{0};
    bool have_frame{false};
    unsigned reads_in_frame{0};

    // held: host buttons now; counts: pad-thread press counts since the previous read (nullable); frame: guest swap
    // count; min_frames: hold length (>=1).
    uint32_t apply(uint32_t held, const uint8_t* counts, uint32_t frame_id, unsigned min_frames) {
        if (min_frames == 0) { prev = held; return held; }
        const bool advanced = !have_frame || frame_id != frame || reads_in_frame >= kMaxReadsPerFrame;
        if (advanced) { frame = frame_id; reads_in_frame = 0; }
        have_frame = true;
        ++reads_in_frame;
        const uint8_t nf = static_cast<uint8_t>(min_frames > 255 ? 255 : min_frames);
        uint32_t out = 0;
        for (int b = 0; b < 32; ++b) {
            const uint32_t m = 1u << b;
            Btn& s = btn[b];
            const bool h = (held & m) != 0;
            const bool edge = h && !(prev & m);
            const unsigned n = counts != nullptr ? counts[b] : 0u;
            unsigned add = 0;
            if (counts == nullptr) {
                add = edge ? 1u : 0u;
            } else if (n > 0) {
                // nxreview: the first counts of presses whose held edges already went by without a count (queued
                // then) are those presses - held or already released now; any further count is a further press
                const unsigned matched = n < s.pend ? n : s.pend;
                add = n - matched;
                s.pend = static_cast<uint8_t>(s.pend - matched);
                s.pend_age = 0;
            } else if (edge) {
                add = 1;
                if (s.pend < kMaxQueue) ++s.pend;
                s.pend_age = 0;
            } else if (s.pend > 0 && ++s.pend_age >= kUncountedReads) {
                s.pend = 0;  // the pad thread never counted it (a tap shorter than its poll): forget
                s.pend_age = 0;
            }
            if (add != 0) s.q = static_cast<uint8_t>(s.q + add > kMaxQueue ? kMaxQueue : s.q + add);
            const bool was_hold = s.phase == hold;
            if (s.phase == gap && advanced) s.phase = idle;
            if (s.phase == idle) {
                if (s.q > 0) { --s.q; s.phase = hold; s.adv = 0; }
                else if (h) out |= m;  // a hold that started before the latch saw an edge
            }
            if (s.phase == hold) {
                if (was_hold && advanced && s.adv < 255) ++s.adv;
                if (s.adv < nf || (h && s.q == 0)) {
                    out |= m;
                } else {
                    s.phase = s.q > 0 ? gap : idle;
                    s.adv = 0;
                }
            }
        }
        prev = held;
        return out;
    }
};

}  // namespace nwii::runtime
