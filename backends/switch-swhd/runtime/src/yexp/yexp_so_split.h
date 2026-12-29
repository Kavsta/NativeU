// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
//
// One stream-out draw shared between the render thread and a helper thread on another core (YEXP_SO_HELPER):
// both take ranges of vertices from one counter and run them with yexp_so::run_part (disjoint ranges, regs read
// only), and the render thread returns only after the helper has left the draw. A helper that wakes late finds no
// range left and touches nothing, so the render thread never waits for a wake-up, only for a range in flight.
// Pure logic + std threads; `place` runs first on the helper thread (the glue pins it to a core there).
#pragma once
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

#include "yexp_so_cpu.h"

namespace yexp_so {

class Splitter {
public:
    explicit Splitter(void (*place)() = nullptr);
    ~Splitter();
    Splitter(const Splitter&) = delete;
    Splitter& operator=(const Splitter&) = delete;
    // As run(..., Engine::kFast) (same bytes, same offsets advance, same Result), the vertices split with the
    // helper in ranges of `grain` (rounded up to 32). Draws of fewer than 2 * grain vertices, and draws that are not
    // split_safe (yexp_so_cpu.h), run here alone.
    bool run(const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem, const Draw& d,
             uint32_t grain, Result* out, std::string* why);
    uint64_t helper_vertices() const { return helperVerts_.load(std::memory_order_relaxed); }
    uint64_t helper_jobs() const { return helperJobs_.load(std::memory_order_relaxed); }
    uint64_t unsplit() const { return unsplit_.load(std::memory_order_relaxed); }  // large draws run whole (overlap)

private:
    enum : int { kIdle = 0, kPosted = 1, kRunning = 2, kDone = 3, kQuit = 4 };
    struct Job {
        const Kernel* k = nullptr;
        const uint32_t* regs = nullptr;
        const Attr* attrs = nullptr;
        uint32_t attrCount = 0;
        Memory mem;
        Draw d;
        uint64_t total = 0, grain = 0;
        std::atomic<uint64_t> next{0};
        std::atomic<uint32_t> oob{0};
        std::atomic<bool> failed{false};
        std::mutex resMu;
        bool haveRes = false;
        Result res;
    };
    // takes ranges until none is left; false: a range was refused (then nothing is left to take)
    static void work(Job& j, uint64_t* verts);
    void helper_main();

    void (*place_)();
    Job job_;
    std::atomic<int> state_{kIdle};
    std::mutex mu_;
    std::condition_variable cv_;
    std::atomic<uint64_t> helperVerts_{0}, helperJobs_{0}, unsplit_{0};
    std::thread thread_;
};

}  // namespace yexp_so
