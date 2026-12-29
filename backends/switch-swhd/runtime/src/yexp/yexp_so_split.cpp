// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
// yexp_so_split.h
#include "yexp_so_split.h"

#include <algorithm>
#include <chrono>

namespace yexp_so {

Splitter::Splitter(void (*place)(), uint64_t spinNs) : place_(place), spinNs_(spinNs) {
    thread_ = std::thread([this] { helper_main(); });
}

namespace {
inline void relax() {
#if defined(__aarch64__)
    __asm__ __volatile__("yield");
#elif defined(__x86_64__)
    __builtin_ia32_pause();
#endif
}
uint64_t now_ns() {
    return uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
}  // namespace

Splitter::~Splitter() {
    {
        std::lock_guard<std::mutex> l(mu_);
        state_.store(kQuit);
    }
    cv_.notify_one();
    if (thread_.joinable()) thread_.join();
}

void Splitter::work(Job& j, uint64_t* verts) {
    for (;;) {
        if (j.failed.load(std::memory_order_relaxed)) return;
        const uint64_t lo = j.next.fetch_add(j.grain, std::memory_order_relaxed);
        if (lo >= j.total) return;
        const uint64_t hi = std::min(j.total, lo + j.grain);
        Result r;
        std::string why;
        if (!run_part(*j.k, j.regs, j.attrs, j.attrCount, j.mem, j.d, lo, hi, &r, &why)) {
            // refusals come before any write and are the same for every range: stop everyone
            j.failed.store(true, std::memory_order_relaxed);
            j.next.store(j.total, std::memory_order_relaxed);
            return;
        }
        j.oob.fetch_add(r.oobFetches, std::memory_order_relaxed);
        if (verts) *verts += hi - lo;
        std::lock_guard<std::mutex> l(j.resMu);
        if (!j.haveRes) {
            j.res = r;
            j.haveRes = true;
        }
    }
}

void Splitter::helper_main() {
    if (place_) place_();
    bool worked = false;
    for (;;) {
        // (base/p8) after a draw: poll for the next post up to spinNs_ (seq_cst with run()'s post: either the poster sees
        // spinning_ and skips the wake while this still polls, or it wakes the wait below)
        if (worked && spinNs_) {
            spinning_.store(true);
            const uint64_t t0 = now_ns();
            bool seen = false;
            for (uint32_t i = 1;; i++) {
                const int s = state_.load();
                if (s == kPosted || s == kQuit) {
                    seen = s == kPosted;
                    break;
                }
                if ((i & 15) == 0 && now_ns() - t0 >= spinNs_) break;
                relax();
            }
            spinning_.store(false);
            if (seen) spinHits_.fetch_add(1, std::memory_order_relaxed);
        }
        worked = false;
        {
            std::unique_lock<std::mutex> l(mu_);
            cv_.wait(l, [this] {
                const int s = state_.load();
                return s == kPosted || s == kQuit;
            });
        }
        int expect = kPosted;
        if (!state_.compare_exchange_strong(expect, kRunning)) {
            if (expect == kQuit) return;
            continue;  // (the render thread finished alone and took the job back)
        }
        uint64_t verts = 0;
        work(job_, &verts);
        helperVerts_.fetch_add(verts, std::memory_order_relaxed);
        helperJobs_.fetch_add(1, std::memory_order_relaxed);
        state_.store(kDone, std::memory_order_release);
        worked = true;
    }
}

bool Splitter::run(const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
                   const Draw& d, uint32_t grain, Result* out, std::string* why) {
    const uint64_t total = vertex_total(d);
    const uint64_t g = std::max<uint64_t>(32, (uint64_t(grain) + 31) / 32 * 32);
    if (total < 2 * g || total > (1u << 24) || !split_safe(k, regs, attrs, attrCount, d)) {
        unsplit_.fetch_add(total >= 2 * g, std::memory_order_relaxed);
        return yexp_so::run(k, regs, attrs, attrCount, mem, d, out, why, Engine::kFast);
    }
    Job& j = job_;  // (only this thread posts; the helper is idle or done with the previous job here)
    j.k = &k;
    j.regs = regs;
    j.attrs = attrs;
    j.attrCount = attrCount;
    j.mem = mem;
    j.d = d;
    j.total = total;
    j.grain = g;
    j.next.store(0, std::memory_order_relaxed);
    j.oob.store(0, std::memory_order_relaxed);
    j.failed.store(false, std::memory_order_relaxed);
    j.haveRes = false;
    // (base/p8) a spinning helper sees the post itself; otherwise the lock (a helper between its wait check and the wait
    // gets the notify after it) and the wake. seq_cst against the helper's spinning_ store / state_ load.
    state_.store(kPosted);
    if (!spinning_.load()) {
        { std::lock_guard<std::mutex> l(mu_); }
        cv_.notify_one();
        wakes_.fetch_add(1, std::memory_order_relaxed);
    }
    work(j, nullptr);
    // the helper either never started (take the job back) or is running: wait for it to leave
    int expect = kPosted;
    if (!state_.compare_exchange_strong(expect, kIdle)) {
        while (state_.load(std::memory_order_acquire) != kDone) std::this_thread::yield();
        state_.store(kIdle, std::memory_order_relaxed);
    }
    if (j.failed.load() || !j.haveRes)  // (refused: nothing was written; run() gives the usual answer)
        return yexp_so::run(k, regs, attrs, attrCount, mem, d, out, why, Engine::kFast);
    Result r = j.res;
    r.oobFetches = j.oob.load();
    finish(k, regs, r);
    if (out) *out = r;
    return true;
}

}  // namespace yexp_so
