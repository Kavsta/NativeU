#pragma once

// inltrans2 (2026-12-22) NWIIU_SHADER_ASYNC_DEDUPE=1 (default off): one async
// translate job per shader *content*, fanned out to every descriptor address
// that uses it.
//
// The async translate job key holds the guest descriptor addresses (vs, ps, fs)
// plus the content hash. A level load in Yoshi binds the same ~100 programs at
// many per-instance descriptor copies, so a cold load queued ~700 jobs for
// ~100 different translations (queue 542): the queue then crossed the 2 s skip
// cap and 14 pipelines were built in-line (inltrans, ia_cf8).
//
// The translation reads only the copied program bytes (OwnedShaderInput: both
// programs' registers + bytes, the fetch shader, the cube mask), never a guest
// address, so one translation is exact for every address with the same bytes.
// Exactness does not rest on the 64-bit hash: a published result keeps the
// input it was translated from, and an address only adopts it when its own
// input is byte-identical. A mismatch (hash collision) marks the content and
// that address falls back to the legacy per-address job.
//
// This header holds the shared-result table (thread safe: workers publish,
// the render thread looks up) and the job-key rule; it knows nothing about
// Latte, so it is unit-tested with synthetic inputs (translate_dedupe_test).

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

namespace nwii::runtime::transdedupe {

inline bool flag_on(const char* v) {
    return v != nullptr && v[0] != '\0' && v[0] != '0';
}

// shader_async::Key layout {kind, a, b, c, d}. Legacy: a = vs | ps << 32,
// b = fs, c = content, d = 0. Deduped: a = b = 0, c = content, d = kTag, so a
// deduped key never equals a legacy key (d differs) and all addresses of one
// content share one queue entry (one job, one skip clock).
inline constexpr uint64_t kTag = 0xDED0u;
inline std::array<uint64_t, 5> job_key(uint64_t kind, bool dedupe, uint32_t vs, uint32_t ps,
                                       uint32_t fs, uint64_t content) {
    if (dedupe) return {kind, 0, 0, content, kTag};
    return {kind, static_cast<uint64_t>(vs) | static_cast<uint64_t>(ps) << 32, fs, content, 0};
}

enum class Find { none, match, collision };

template <class Input, class Result>
class Table {
public:
    static constexpr size_t kDefaultCap = 1024;
    explicit Table(size_t cap = kDefaultCap) : cap_(cap == 0 ? 1 : cap) {}

    struct Hit {
        Find what{Find::none};
        std::shared_ptr<const Result> result;
    };

    // Worker: the translation of `input` (content hash `content`) is ready.
    // The oldest entries go past the cap; an address that still needs an
    // evicted one queues it again (the disk cache then makes it cheap).
    void publish(uint64_t content, std::shared_ptr<const Input> input,
                 std::shared_ptr<const Result> result) {
        std::lock_guard lock(m_);
        auto [it, fresh] = map_.try_emplace(content);
        it->second = Entry{std::move(input), std::move(result)};
        if (fresh) {
            order_.push_back(content);
            while (map_.size() > cap_ && !order_.empty()) {
                map_.erase(order_.front());
                order_.pop_front();
                ++evicted_;
            }
        }
    }

    bool ready(uint64_t content) const {
        std::lock_guard lock(m_);
        return map_.count(content) != 0;
    }

    // Render thread: the result for `content` if its input equals `input`.
    // A different input under the same hash is a collision: the content is
    // remembered (collided()) and the caller keys that address on its own.
    Hit find(uint64_t content, const Input& input) {
        std::lock_guard lock(m_);
        const auto it = map_.find(content);
        if (it == map_.end()) return {};
        if (!(*it->second.input == input)) {
            collided_.insert(content);
            ++collisions_;
            return {Find::collision, nullptr};
        }
        ++fanned_;
        return {Find::match, it->second.result};
    }

    bool collided(uint64_t content) const {
        std::lock_guard lock(m_);
        return collided_.count(content) != 0;
    }

    size_t size() const {
        std::lock_guard lock(m_);
        return map_.size();
    }
    uint64_t fanned() const {
        std::lock_guard lock(m_);
        return fanned_;
    }
    uint64_t collisions() const {
        std::lock_guard lock(m_);
        return collisions_;
    }
    uint64_t evicted() const {
        std::lock_guard lock(m_);
        return evicted_;
    }

private:
    struct Entry {
        std::shared_ptr<const Input> input;
        std::shared_ptr<const Result> result;
    };
    size_t cap_;
    mutable std::mutex m_;
    std::unordered_map<uint64_t, Entry> map_;
    std::deque<uint64_t> order_;
    std::unordered_set<uint64_t> collided_;
    uint64_t fanned_{}, collisions_{}, evicted_{};
};

}  // namespace nwii::runtime::transdedupe
