#pragma once
// sogpu (2026-12-22): guest CPU access to stream-out targets while the render
// thread batches stream-out (NWIIU_SO_BATCH, NWIIU_SO_GPU).
//
// With batching the records of a queued stream-out draw reach guest memory
// later than with one round trip per draw: at the next reader the renderer
// sees, a non-draw command, or render-thread idle (so_batch.h). Readers on
// the render thread flush first. The guest CPU is not a render-thread reader:
// a load from a stream-out buffer after the draw was queued saw whatever had
// landed by then, and NWIIU_SO_GPU (chain) moves every landing to the end of
// the frame. NWIIU_SO_GUEST_SYNC=1 watches the pages of every stream-out
// target (memory_watch.h) and makes a guest access to a target
// whose newest producer has not landed wait until it has, so the guest sees
// the records of every stream-out draw it queued before the access - the
// synchronous renderer's (and the console's, after its sync) point of view.
// NWIIU_SO_AUDIT=1 only counts and logs those accesses (no waits).
//
// Pure logic (no SDL, no GX2): tests/so_guest_test.cpp.

#include <algorithm>
#include <cstdint>
#include <vector>

namespace nwii::runtime::soguest {

// NWIIU_SO_GUEST_SYNC: "1" = wait for pending records; anything else = off.
inline bool parse_sync(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// Guest-thread registry: stream-out target ranges and the ring ticket of the
// newest queued draw that writes each one. Entries not written for `keep`
// swaps are dropped; full -> the stalest goes.
class Targets {
public:
    struct Range {
        uint64_t begin{}, end{};  // [begin, end)
        uint64_t ticket{};        // newest queued producer
        uint64_t swap{};          // swap it was last noted in
    };
    explicit Targets(size_t max_ranges = 256, uint64_t keep = 600) : max_(max_ranges), keep_(keep) {}

    void note(uint32_t address, uint64_t bytes, uint64_t ticket, uint64_t swap) {
        if (bytes == 0) return;
        const uint64_t b = address, e = uint64_t{address} + bytes;
        for (auto& r : ranges_) {
            if (r.begin == b && r.end == e) {
                r.ticket = std::max(r.ticket, ticket);
                r.swap = swap;
                return;
            }
        }
        if (ranges_.size() >= max_) {
            ranges_.erase(std::remove_if(ranges_.begin(), ranges_.end(),
                                         [&](const Range& r) { return r.swap + keep_ < swap; }),
                          ranges_.end());
        }
        if (ranges_.size() >= max_) {
            ranges_.erase(std::min_element(ranges_.begin(), ranges_.end(),
                                           [](const Range& x, const Range& y) { return x.swap < y.swap; }));
        }
        ranges_.push_back({b, e, ticket, swap});
        lo_ = std::min(lo_, b);
        hi_ = std::max(hi_, e);
    }
    // Newest producer ticket of any target overlapping [address, address +
    // size), 0 = none.
    uint64_t newest(uint32_t address, uint64_t size) const {
        if (size == 0 || ranges_.empty()) return 0;
        const uint64_t b = address, e = uint64_t{address} + size;
        if (e <= lo_ || b >= hi_) return 0;
        uint64_t t = 0;
        for (const auto& r : ranges_)
            if (b < r.end && r.begin < e) t = std::max(t, r.ticket);
        return t;
    }
    // The overlapping range itself (first match), for logs.
    const Range* find(uint32_t address, uint64_t size) const {
        const uint64_t b = address, e = uint64_t{address} + size;
        for (const auto& r : ranges_)
            if (b < r.end && r.begin < e) return &r;
        return nullptr;
    }
    size_t size() const { return ranges_.size(); }

private:
    size_t max_;
    uint64_t keep_;
    std::vector<Range> ranges_;
    uint64_t lo_{~uint64_t{0}}, hi_{0};
};

// The records of the stream-out draw queued as `ticket` are in guest memory:
// the render thread completed that command and no job of a command at or
// before it is still pending. pending_min = ticket of the oldest pending job
// (0 = nothing pending). Jobs are queued in ticket order (no hoist).
inline bool landed(uint64_t ticket, uint64_t completed, uint64_t pending_min) {
    return ticket <= completed && (pending_min == 0 || ticket < pending_min);
}

// Guest thread: wait until `ticket` landed. Ops:
//   completed(), submitted(), pending_min()  - ring / render-thread state
//   request()        - ask the render thread to flush its batch before it
//                      completes the next command
//   wait(t) -> bool  - block until t commands are completed (false = failed)
// Returns false when it cannot land (ring failed, or the consumer is idle
// with the records still pending, which the Idle rule rules out).
template <class Ops>
bool sync_until_landed(uint64_t ticket, Ops& ops, uint32_t* rounds = nullptr) {
    for (uint32_t i = 0;; ++i) {
        if (rounds != nullptr) *rounds = i;
        uint64_t c = ops.completed();
        if (landed(ticket, c, ops.pending_min())) return true;
        if (c < ticket) {
            // the producer itself is still queued: the Idle rule flushes at
            // its completion when this thread waits for exactly it
            if (!ops.wait(ticket)) return false;
            continue;
        }
        ops.request();
        c = ops.completed();
        if (landed(ticket, c, ops.pending_min())) return true;
        const uint64_t s = ops.submitted();
        if (c >= s) return landed(ticket, ops.completed(), ops.pending_min());
        if (!ops.wait(c + 1)) return false;
        if (i > 1000000) return false;
    }
}

struct Stats {
    uint64_t reads{}, writes{};             // guest accesses to a target
    uint64_t pending_reads{}, pending_writes{};
    uint64_t waits{}, wait_ns{}, rounds{}, stuck{};
    uint64_t host{};                         // accesses with pc 0 (host code)
};

}  // namespace nwii::runtime::soguest
