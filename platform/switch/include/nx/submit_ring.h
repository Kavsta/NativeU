#pragma once
// nxspeed2: async submit bookkeeping for the deko3d SDL_GPU shim (pure logic, unit-tested on the Mac).
//
// Legacy shim: every SDL submit waited for the whole queue to go idle (~106 submits per frame in the Yoshi menus,
// each a CPU<->GPU round trip). NWIIU_NX_ASYNC_SUBMIT=N keeps up to N submits in flight instead: each submit gets a
// serial and a fence; a command buffer (its command memory and uniform ring) is recycled only after its fence, and
// the CPU waits only when it needs results (SDL fences, WaitForGPUIdle, mapping a transfer buffer a pending submit
// still uses) or when more than N submits are in flight.
//
// Deferred releases (textures, buffers, transfer buffers, pipelines) were run once no command buffer was open and
// the queue was idle. Now: a release waits until no command buffer is open (every submit that can name the object is
// then known), is sealed with the newest serial, and runs once that serial has completed.
//
// Applies to the real Switch unchanged (deko3d fences); no Metal equivalent needed (Metal already pipelines).
#include <cstdint>
#include <cstdlib>
#include <deque>
#include <functional>
#include <utility>
#include <vector>

namespace nwii::nx::submit {

constexpr uint32_t kMaxDepth = 64;

// NWIIU_NX_ASYNC_SUBMIT: unset/empty -> `def`; "0" -> 0 (legacy: wait idle after every submit); N -> min(N, 64).
inline uint32_t depth_from_env(const char* v, uint32_t def) {
    if (v == nullptr || v[0] == '\0') return def;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v) return def;
    return n > kMaxDepth ? kMaxDepth : static_cast<uint32_t>(n);
}

// SDL transfer-buffer cycling without allocation churn (async submit): a cycled buffer keeps up to kMaxSpares earlier
// memories with the serial of the last submit that used them. Before allocating, cycling reuses an idle spare
// (its serial completed); at the cap it waits for the oldest spare. Without this every cycle of a large upload
// batch made a dedicated deko3d block and freed it later: the heap fragmented until dkMemBlockCreate aborted (f3).
constexpr size_t kMaxSpares = 3;
struct SpareChoice {
    enum Kind { reuse, allocate, wait_oldest } kind;
    size_t index;  // reuse / wait_oldest: the spare
};
template <class Spare, class Done>
SpareChoice choose_spare(const std::vector<Spare>& spares, Done&& done) {
    size_t oldest = 0;
    for (size_t i = 0; i < spares.size(); ++i) {
        if (done(spares[i].serial)) return {SpareChoice::reuse, i};
        if (spares[i].serial < spares[oldest].serial) oldest = i;
    }
    if (spares.size() < kMaxSpares) return {SpareChoice::allocate, 0};
    return {SpareChoice::wait_oldest, oldest};
}

template <class Item>
class Ring {
public:
    explicit Ring(uint32_t depth = 0) : depth_(depth) {}

    void set_depth(uint32_t d) { depth_ = d > kMaxDepth ? kMaxDepth : d; }
    uint32_t depth() const { return depth_; }
    bool async() const { return depth_ > 0; }

    // Records a submitted item and returns its serial (1, 2, ...). Serials complete in order (one queue).
    uint64_t push(Item it) {
        inflight_.push_back({++submitted_, std::move(it)});
        if (inflight_.size() > max_inflight_) max_inflight_ = inflight_.size();
        return submitted_;
    }
    uint64_t submitted() const { return submitted_; }
    uint64_t completed() const { return completed_; }
    size_t in_flight() const { return inflight_.size(); }
    size_t max_in_flight() const { return max_inflight_; }
    bool done(uint64_t serial) const { return serial <= completed_; }
    uint64_t blocking_waits() const { return waits_; }

    // Non-blocking: retires the oldest items whose `signalled(item)` is true, in order; `retire(item)` recycles.
    template <class Signalled, class Retire>
    size_t poll(Signalled&& signalled, Retire&& retire) {
        size_t n = 0;
        while (!inflight_.empty() && signalled(inflight_.front().item)) {
            retire_front(retire);
            ++n;
        }
        return n;
    }

    // Blocks until `serial` has completed: `wait(item)` blocks on one item's fence. Returns the items retired.
    template <class Wait, class Retire>
    size_t wait_for(uint64_t serial, Wait&& wait, Retire&& retire) {
        size_t n = 0;
        if (serial > submitted_) serial = submitted_;
        while (completed_ < serial && !inflight_.empty()) {
            wait(inflight_.front().item);
            ++waits_;
            retire_front(retire);
            ++n;
        }
        return n;
    }

    // Keeps at most depth() submits in flight (call after push): waits for the oldest ones.
    template <class Wait, class Retire>
    size_t throttle(Wait&& wait, Retire&& retire) {
        if (depth_ == 0 || inflight_.size() <= depth_) return 0;
        return wait_for(inflight_[inflight_.size() - depth_ - 1].serial, wait, retire);
    }

    // The queue went idle (dkQueueWaitIdle): everything in flight has completed.
    template <class Retire>
    size_t all_idle(Retire&& retire) {
        size_t n = 0;
        while (!inflight_.empty()) {
            retire_front(retire);
            ++n;
        }
        completed_ = submitted_;
        return n;
    }

    // ---- deferred releases
    void defer(std::function<void()> fn) { deferred_.push_back({0, false, std::move(fn)}); }
    // Call only while no command buffer is open: every unsealed release can be named at most by submits <= now.
    void seal() {
        for (auto& d : deferred_) {
            if (!d.sealed) {
                d.sealed = true;
                d.serial = submitted_;
            }
        }
    }
    // Runs sealed releases whose serial has completed, in release order; later ones stay queued.
    size_t run_ready() {
        size_t n = 0;
        std::vector<std::function<void()>> ready;
        for (auto it = deferred_.begin(); it != deferred_.end();) {
            if (it->sealed && it->serial <= completed_) {
                ready.push_back(std::move(it->fn));
                it = deferred_.erase(it);
            } else {
                ++it;
            }
        }
        for (auto& f : ready) {  // after the list edit: a release may defer more work
            f();
            ++n;
        }
        return n;
    }
    size_t deferred_pending() const { return deferred_.size(); }

private:
    struct Entry {
        uint64_t serial;
        Item item;
    };
    struct Deferred {
        uint64_t serial;
        bool sealed;
        std::function<void()> fn;
    };
    template <class Retire>
    void retire_front(Retire& retire) {
        Entry e = std::move(inflight_.front());
        inflight_.pop_front();
        completed_ = e.serial;
        retire(e.item);
    }

    uint32_t depth_;
    uint64_t submitted_{0}, completed_{0}, waits_{0};
    size_t max_inflight_{0};
    std::deque<Entry> inflight_;
    std::deque<Deferred> deferred_;
};

}  // namespace nwii::nx::submit
