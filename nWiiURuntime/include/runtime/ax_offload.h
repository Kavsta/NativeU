// fable-L2 (2026-12-23) NWIIU_NX_AUDIO_OFFLOAD: the hand-off between the guest thread and the AX mix worker.
//
// One producer (the thread that runs the guest's AX "begin" stage; AX stages are serialised by the scheduler, the
// host thread may change between frames) and one worker thread. Jobs live in a fixed ring of N slots and are
// numbered 0, 1, 2 ...:
//   producer:  fill slot(seq) -> post() -> ... -> wait(seq) -> read the results in slot(seq)
//   worker:    run(slot(seq)) in order
// A slot is reused N jobs later, so the producer must have finished with job seq - N before it fills job seq (the
// AX pipeline consumes job seq - delay at frame seq, delay < N - 1).
//
// The producer never takes a syscall when the worker keeps up: post() signals only an idle worker, wait() checks
// an atomic, spins briefly, and only then blocks. Pure C++ (no platform headers); the worker announces the audio
// thread role (Switch: worker core, above the pool workers). Tested under TSan in tests/ax_offload_test.cpp.
#pragma once

#include "runtime/thread_cpu.h"
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>

#include "runtime/thread_role.h"

namespace nwii::runtime::axoff {

enum class Mode : uint8_t { off = 0, thread = 1, lean = 2 };

// NWIIU_NX_AUDIO_OFFLOAD: unset / "" / "0" / "off" = off; "1" / "thread" = mix on the worker thread;
// "2" / "lean" / "inline" = the same lean mix on the guest thread (no thread, no delay). Anything else = off.
inline Mode parse_mode(const char* value) {
    if (value == nullptr) return Mode::off;
    if (std::strcmp(value, "1") == 0 || std::strcmp(value, "thread") == 0) return Mode::thread;
    if (std::strcmp(value, "2") == 0 || std::strcmp(value, "lean") == 0 || std::strcmp(value, "inline") == 0)
        return Mode::lean;
    return Mode::off;
}

inline constexpr uint32_t kDefaultDelay = 2;
inline constexpr uint32_t kMaxDelay = 12;
inline constexpr size_t kRing = 16;  // > kMaxDelay + 1

// NWIIU_NX_AUDIO_OFFLOAD_DELAY: AX frames (3 ms each) between a frame's voice snapshot and the frame that carries
// its mix, 1..kMaxDelay. Unset or malformed = kDefaultDelay.
inline uint32_t parse_delay(const char* value) {
    if (value == nullptr || value[0] == '\0') return kDefaultDelay;
    char* end = nullptr;
    const long v = std::strtol(value, &end, 10);
    if (end == value || *end != '\0' || v < 1 || v > static_cast<long>(kMaxDelay)) return kDefaultDelay;
    return static_cast<uint32_t>(v);
}

inline const char* mode_name(Mode mode) {
    return mode == Mode::thread ? "thread" : mode == Mode::lean ? "lean" : "off";
}

template <class Job, size_t N>
class Pipeline {
public:
    using Run = void (*)(void* context, Job& job);

    Pipeline() : jobs_(new Job[N]) {}
    ~Pipeline() { stop(); }
    Pipeline(const Pipeline&) = delete;
    Pipeline& operator=(const Pipeline&) = delete;

    bool started() const { return thread_.joinable(); }

    void start(Run run, void* context, threadrole::Role role = threadrole::Role::audio) {
        if (started()) return;
        run_ = run;
        context_ = context;
        stop_ = false;
        thread_ = std::thread([this, role] {
            threadrole::apply(role);
            work();
        });
    }

    // Finishes every posted job, then joins the worker.
    void stop() {
        if (!started()) return;
        {
            std::lock_guard lock(mutex_);
            stop_ = true;
        }
        work_cv_.notify_all();
        thread_.join();
    }

    Job& slot(uint64_t seq) { return jobs_[seq % N]; }
    const Job& slot(uint64_t seq) const { return jobs_[seq % N]; }

    uint64_t posted() const { return posted_.load(std::memory_order_relaxed); }
    uint64_t done() const { return done_.load(std::memory_order_acquire); }

    // Publishes the job the producer just filled (its number = posted()).
    void post() {
        bool wake;
        {
            std::lock_guard lock(mutex_);
            posted_.store(posted_.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            wake = idle_;
        }
        if (wake) work_cv_.notify_one();
    }

    // Returns once job `seq` (already posted) has run. True when the producer had to block.
    bool wait(uint64_t seq, uint32_t spins = 2000) {
        if (done_.load(std::memory_order_acquire) > seq) return false;
        for (uint32_t i = 0; i < spins; ++i) {
            relax();
            if (done_.load(std::memory_order_acquire) > seq) return false;
        }
        const thrcensus::Scope census(thrcensus::kOther);
        std::unique_lock lock(mutex_);
        ++waiters_;
        done_cv_.wait(lock, [&] { return done_.load(std::memory_order_relaxed) > seq; });
        --waiters_;
        return true;
    }

    // Every posted job has run.
    void drain() {
        const uint64_t posted = posted_.load(std::memory_order_relaxed);
        if (posted != 0) wait(posted - 1, 0);
    }

private:
    static void relax() {
#if defined(__aarch64__)
        __asm__ __volatile__("yield");
#elif defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#endif
    }

    void work() {
        uint64_t next = done_.load(std::memory_order_relaxed);
        std::unique_lock lock(mutex_);
        for (;;) {
            while (!stop_ && posted_.load(std::memory_order_relaxed) == next) {
                idle_ = true;
                work_cv_.wait(lock);
            }
            idle_ = false;
            if (posted_.load(std::memory_order_relaxed) == next) return;  // stop requested, nothing left
            lock.unlock();
            run_(context_, jobs_[next % N]);
            thrcensus::beat();
            lock.lock();
            ++next;
            done_.store(next, std::memory_order_release);
            if (waiters_ != 0) done_cv_.notify_all();
        }
    }

    std::unique_ptr<Job[]> jobs_;
    Run run_{};
    void* context_{};
    std::mutex mutex_;
    std::condition_variable work_cv_;
    std::condition_variable done_cv_;
    std::atomic<uint64_t> posted_{0};  // written under mutex_ by the producer
    std::atomic<uint64_t> done_{0};    // written under mutex_ by the worker
    uint32_t waiters_{};               // mutex_
    bool idle_{};                      // mutex_
    bool stop_{};                      // mutex_
    std::thread thread_;
};

}  // namespace nwii::runtime::axoff
