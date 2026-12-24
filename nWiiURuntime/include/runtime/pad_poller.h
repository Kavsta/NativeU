#pragma once

// nu-pad fast path: a dedicated host pad thread. Samples a pad source on its
// own clock (default 1 kHz, event-driven in spirit: the sample function also
// pumps the SDL gamepad driver) and publishes the newest state into a SeqLatch
// that the guest reads at its own read time. Idles at a slow rate while no pad
// is connected. No per-sample allocation; stop() joins.

#include "runtime/thread_role.h"
#include "runtime/pad_latch.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <functional>
#include <thread>

#if defined(__APPLE__)
#include <pthread.h>
#endif

namespace nwii::runtime {

class PadPoller {
public:
    // `sample` returns true when a pad is connected; it fills `out`.
    using Sample = std::function<bool(VpadInput& out)>;

    PadPoller() = default;
    ~PadPoller() { stop(); }
    PadPoller(const PadPoller&) = delete;
    PadPoller& operator=(const PadPoller&) = delete;

    void start(Sample sample, uint32_t period_us = 1000, uint32_t idle_us = 20000) {
        if (thread_.joinable()) return;
        sample_ = std::move(sample);
        period_ = std::chrono::microseconds(period_us == 0 ? 1000 : period_us);
        idle_ = std::chrono::microseconds(idle_us);
        quit_.store(false, std::memory_order_relaxed);
        thread_ = std::thread([this] { ::nwii::runtime::threadrole::apply(::nwii::runtime::threadrole::Role::worker); run(); });
    }

    void stop() {
        if (!thread_.joinable()) return;
        quit_.store(true, std::memory_order_relaxed);
        thread_.join();
    }

    bool running() const { return thread_.joinable(); }
    VpadInput latest() const { return latch_.load(); }
    const SeqLatch<VpadInput>& latch() const { return latch_; }
    // nxinput: press edges between guest reads (exchange(0) by the reader).
    std::atomic<uint32_t>& downs() { return downs_; }
    // nxlatch: press count per button bit since the reader last took it (exchange(0)).
    std::atomic<uint8_t>* down_counts() { return down_counts_; }
    uint64_t polls() const { return polls_.load(std::memory_order_relaxed); }
    // Longest gap between two polls, microseconds (diagnostic; the thread ran late).
    uint64_t max_gap_us() const { return max_gap_us_.load(std::memory_order_relaxed); }

private:
    void run() {
#if defined(__APPLE__)
        pthread_setname_np("nwiiu-pad");
        pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#endif
        using Clock = std::chrono::steady_clock;
        auto next = Clock::now();
        auto last = next;
        bool connected = false;
        while (!quit_.load(std::memory_order_relaxed)) {
            VpadInput in;
            connected = sample_(in);
            if (connected) {
                // nxinput: buttons that went down since the previous poll, kept until the guest takes them, so a
                // tap shorter than a guest frame still reaches VPADRead (used only with NWIIU_PAD_MIN_READS).
                const uint32_t down = in.buttons & ~last_buttons_;
                if (down != 0) {
                    // nxlatch: per-button press counts (before the downs / latch publish, so a press the reader
                    // sees in the sample is already counted)
                    for (uint32_t d = down; d != 0; d &= d - 1) {
                        down_counts_[static_cast<size_t>(__builtin_ctz(d))].fetch_add(1, std::memory_order_release);
                    }
                    downs_.fetch_or(down, std::memory_order_release);
                }
                last_buttons_ = in.buttons;
                latch_.publish(in);
            } else if (published_connected_) {
                last_buttons_ = 0;
                latch_.publish(VpadInput{});  // unplug: neutral, once
            }
            published_connected_ = connected;
            const auto now = Clock::now();
            polls_.fetch_add(1, std::memory_order_relaxed);
            const auto gap = std::chrono::duration_cast<std::chrono::microseconds>(now - last).count();
            if (gap > static_cast<int64_t>(max_gap_us_.load(std::memory_order_relaxed))) {
                max_gap_us_.store(static_cast<uint64_t>(gap), std::memory_order_relaxed);
            }
            last = now;
            next += connected ? period_ : idle_;
            if (next < now) next = now;  // never burst to catch up
            std::this_thread::sleep_until(next);
        }
    }

    Sample sample_;
    SeqLatch<VpadInput> latch_;
    std::chrono::microseconds period_{1000}, idle_{20000};
    std::thread thread_;
    std::atomic<bool> quit_{false};
    std::atomic<uint64_t> polls_{0};
    std::atomic<uint64_t> max_gap_us_{0};
    bool published_connected_{false};
    uint32_t last_buttons_{0};             // pad thread only
    std::atomic<uint32_t> downs_{0};
    std::atomic<uint8_t> down_counts_[32]{};
};

}  // namespace nwii::runtime
