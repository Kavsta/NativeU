#pragma once
// wiimetal: what happens to a draw whose pipeline is not there this frame (still
// building on a worker, or refused by the driver). Pure decisions, no GPU.
//
// NWIIU_SKIP_KEEPS_CLEAR=1  the draw that follows a depth/stencil clear carries it
//   as its pass's load action. When that draw is dropped (NWIIU_SHADER_ASYNC), the
//   clear must still be recorded, or the rest of the frame tests against the
//   previous frame's depth.
// NWIIU_PIPELINE_RETRY=1    a pipeline the driver refuses (the Metal compiler
//   service dropped its connection, out of memory) drops the draw and is tried
//   again after a growing pause, instead of ending the game.
#include "runtime/key_less.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <mutex>

namespace nwii::runtime::drawskip {

// Pause before the next try after the n-th failure in a row (n >= 1):
// 250 ms, 500 ms, 1 s ... capped at 30 s. A try stalls the render thread for
// one compile, so a pipeline that never builds costs at most one per 30 s.
inline uint64_t retry_pause_ms(uint32_t failures) {
    constexpr uint64_t kFirst = 250, kCap = 30000;
    if (failures == 0) return 0;
    const uint32_t shift = std::min<uint32_t>(failures - 1, 16);
    return std::min<uint64_t>(kFirst << shift, kCap);
}

// Failed pipelines by key (any ordered type). Thread-safe: draws and workers.
template <typename Key>
class PipelineRetry {
public:
    // True when `key` never failed or its pause is over.
    bool may_try(const Key& key, uint64_t now_ms) const {
        std::lock_guard lock(m_);
        const auto found = failed_.find(key);
        return found == failed_.end() || now_ms >= found->second.next_ms;
    }
    // Records a failure; returns the pause before the next try.
    uint64_t note_fail(const Key& key, uint64_t now_ms) {
        std::lock_guard lock(m_);
        auto& e = failed_[key];
        ++e.failures;
        const uint64_t pause = retry_pause_ms(e.failures);
        e.next_ms = now_ms + pause;
        return pause;
    }
    // The pipeline built: returns how many tries failed before (0 = never).
    uint32_t note_ok(const Key& key) {
        std::lock_guard lock(m_);
        const auto found = failed_.find(key);
        if (found == failed_.end()) return 0;
        const uint32_t failures = found->second.failures;
        failed_.erase(found);
        return failures;
    }
    size_t size() const {
        std::lock_guard lock(m_);
        return failed_.size();
    }

private:
    struct Entry {
        uint32_t failures{};
        uint64_t next_ms{};
    };
    mutable std::mutex m_;
    std::map<Key, Entry, KeyLess> failed_;
};

// NWIIU_PIPELINE_FAIL_TEST=n (diagnostic): every n-th build attempt fails.
class FailTest {
public:
    explicit FailTest(uint32_t every) : every_(every) {}
    bool hit() {
        if (every_ == 0) return false;
        std::lock_guard lock(m_);
        return ++count_ % every_ == 0;
    }

private:
    uint32_t every_;
    uint64_t count_{};
    std::mutex m_;
};

}  // namespace nwii::runtime::drawskip
