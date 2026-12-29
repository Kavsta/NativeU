#pragma once
#include <cstdint>
#include <mutex>
namespace pmcsclock {
// Only the backend's own completed sequence is used. A missed record or a
// delayed consumer always falls back to the observation time.
struct History {
    struct Entry { uint64_t id = 0; int64_t ns = 0; };
    std::mutex lock;
    Entry ring[8]{};
    void publish(uint64_t id, int64_t ns) {
        std::lock_guard<std::mutex> guard(lock);
        ring[id%8] = {id,ns};
    }
    int64_t time_of(uint64_t id, int64_t issued, int64_t due, int64_t observed, int64_t period) {
        if (!id || observed < due || observed-due < period) return observed;
        std::lock_guard<std::mutex> guard(lock);
        const auto stamp = ring[id%8];
        // Ignore stale frames (pauses, reset, captures). Never credit more
        // than one 30 Hz period. The due tick and the swap remain lower bounds.
        if (stamp.id != id || stamp.ns < issued || stamp.ns > observed ||
            observed-stamp.ns > 6*period) return observed;
        const auto eligible = stamp.ns < due ? due : stamp.ns;
        return eligible < observed - 2*period ? observed - 2*period : eligible;
    }
};
}
