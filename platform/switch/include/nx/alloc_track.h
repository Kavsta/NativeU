// nxm4: live large-allocation tracker (pure logic, no libnx): which call sites hold the host heap.
// Fixed open-addressing table (no allocation of its own, safe inside operator new). Entries below `min_size`
// are not tracked. The caller serialises access.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace nwii::nx {

struct AllocSite {
    uintptr_t caller{};
    uint64_t bytes{};
    uint32_t count{};
};

template <size_t N>
class AllocTracker {
public:
    static_assert((N & (N - 1)) == 0, "N must be a power of two");
    explicit AllocTracker(size_t min_size) : min_size_(min_size) {}

    void record(const void* p, size_t size, uintptr_t caller) {
        if (size < min_size_ || p == nullptr) return;
        size_t i = slot(p);
        for (size_t n = 0; n < N; ++n, i = (i + 1) & (N - 1)) {
            if (table_[i].ptr == nullptr || table_[i].ptr == kTomb) {
                table_[i] = {p, size, caller};
                ++live_;
                return;
            }
        }
        ++overflow_;
    }
    void erase(const void* p) {
        if (p == nullptr) return;
        size_t i = slot(p);
        for (size_t n = 0; n < N; ++n, i = (i + 1) & (N - 1)) {
            if (table_[i].ptr == nullptr) return;  // never recorded (below min_size)
            if (table_[i].ptr == p) {
                table_[i].ptr = kTomb;
                --live_;
                return;
            }
        }
    }
    size_t live() const { return live_; }
    size_t overflow() const { return overflow_; }
    uint64_t live_bytes() const {
        uint64_t total = 0;
        for (const auto& e : table_)
            if (e.ptr != nullptr && e.ptr != kTomb) total += e.size;
        return total;
    }
    // Top `k` call sites by live bytes into out[0..k); returns how many were filled.
    size_t top(AllocSite* out, size_t k) const {
        size_t filled = 0;
        for (const auto& e : table_) {
            if (e.ptr == nullptr || e.ptr == kTomb) continue;
            size_t j = 0;
            for (; j < filled; ++j)
                if (out[j].caller == e.caller) break;
            if (j == filled) {
                if (filled == k) {  // full: replace the smallest only if this single entry beats it
                    size_t smallest = 0;
                    for (size_t m = 1; m < filled; ++m)
                        if (out[m].bytes < out[smallest].bytes) smallest = m;
                    if (e.size <= out[smallest].bytes) continue;
                    j = smallest;
                    out[j] = {e.caller, 0, 0};
                } else {
                    out[filled++] = {e.caller, 0, 0};
                }
            }
            out[j].bytes += e.size;
            ++out[j].count;
        }
        std::sort(out, out + filled, [](const AllocSite& a, const AllocSite& b) { return a.bytes > b.bytes; });
        return filled;
    }

private:
    struct Entry {
        const void* ptr{};
        size_t size{};
        uintptr_t caller{};
    };
    static inline const void* const kTomb = reinterpret_cast<const void*>(uintptr_t{1});
    static size_t slot(const void* p) {
        uint64_t x = reinterpret_cast<uintptr_t>(p) >> 4;
        x *= 0x9e3779b97f4a7c15ull;
        return size_t(x >> 40) & (N - 1);
    }
    size_t min_size_;
    size_t live_{0}, overflow_{0};
    Entry table_[N]{};
};

}  // namespace nwii::nx
