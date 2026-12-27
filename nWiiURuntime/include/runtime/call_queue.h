#pragma once

// nxmalloc (2026-12-23): FIFO of synchronous guest calls (function, argument) for Machine::SynchronousCallbacks.
// It replaces a std::deque, whose libstdc++ constructor allocates a map + a 512-byte node even for one entry
// and whose move allocates again for the moved-from side. Every default-heap hook and every MP task run went
// through it (Switch census nxgate-b8B: ~223 deque constructions/f on each guest thread). One or two calls are
// stored inline; more spill into a vector. Only the operations the machine uses (front / pop_front / empty /
// size) exist; their results are the deque's.
#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <utility>
#include <vector>

namespace nwii::runtime {

class CallQueue {
public:
    using value_type = std::pair<uint32_t, uint32_t>;

    CallQueue() = default;
    CallQueue(std::initializer_list<value_type> calls) {
        for (const auto& c : calls) push_back(c);
    }
    template <std::input_iterator It>
    CallQueue(It begin, It end) {
        for (; begin != end; ++begin) push_back(*begin);
    }

    void push_back(const value_type& v) {
        if (count_ < kInline)
            inline_[count_] = v;
        else
            spill_.push_back(v);
        ++count_;
    }
    const value_type& front() const { return at(head_); }
    void pop_front() { ++head_; }
    bool empty() const { return head_ == count_; }
    size_t size() const { return count_ - head_; }

private:
    static constexpr size_t kInline = 2;
    const value_type& at(size_t i) const { return i < kInline ? inline_[i] : spill_[i - kInline]; }

    std::array<value_type, kInline> inline_{};
    std::vector<value_type> spill_;
    size_t head_{}, count_{};
};

}  // namespace nwii::runtime
