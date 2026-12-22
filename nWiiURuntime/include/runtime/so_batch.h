#pragma once

// yoshidraw NWIIU_SO_BATCH=1 (default off): batched stream-out.
//
// Without it every stream-out draw is one GPU round trip on the render thread:
// upload the inputs, dispatch, download, submit, WAIT for the fence (behind
// every command buffer already queued), then write the records to guest
// memory. Yarn skinning issues dozens of these per frame.
//
// With it, a stream-out draw only queues a Job (inputs and uniforms are read
// at once, as before); the queued jobs run in ONE command buffer with ONE
// fence wait when something needs their results:
//   Read     a draw (or a stream-out draw) reads a range a pending job writes
//            (vertex attribute buffers, index buffer, uniform blocks, texture
//            base addresses);
//   NonDraw  any non-draw command (clear / copy / swap / surface ops);
//   Idle     the render thread is about to complete a command and no further
//            command is queued, or the guest waits for exactly that command
//            (DrawDone / swap fences), so the guest never sees a completed
//            command whose stream-out records are not in memory yet;
//   Cap      the batch is full (jobs / bytes).
// Records are written in job order, so overlapping outputs end as before.
// Only the live render-thread path batches; synchronous mode keeps one wait
// per draw. Pure logic (no GPU, no guest memory): backend independent, the
// Metal and the deko3d (Switch) SDL_GPU backends use the same code.

#include "runtime/gx2_runtime.h"
#include "runtime/gx2_stream_out.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <utility>
#include <vector>

namespace nwii::runtime::sobatch {

inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    return 1;
}

enum Reason : uint32_t { Read, NonDraw, Idle, Cap, kReasons };
inline constexpr std::array<const char*, kReasons> kReasonNames{"read", "nondraw", "idle", "cap"};

struct Write {
    uint32_t address{};
    uint32_t bytes{};
    uint32_t out_dword{};  // offset of this buffer's records in the batch output
};

struct Job {
    uint64_t key{};                          // stream-out kernel key
    const std::vector<uint32_t>* spirv{};    // kernel program (owned by the renderer's kernel map)
    std::vector<uint32_t> uniforms;          // vertex uniform words, read at queue time
    std::array<uint32_t, 12> params{};       // kernel params; out bases are batch-absolute
    std::vector<uint8_t> input;              // decoded vertex inputs, read at queue time
    uint32_t vertices{};
    std::array<Write, kGx2StreamOutBuffers> writes{};
    uint32_t write_count{};
    uint32_t vs{};                           // vertex shader address (trace only)
};

struct Limits {
    uint32_t max_jobs{256};
    uint64_t max_bytes{32ull << 20};  // inputs + outputs
};

class Batch {
public:
    bool empty() const { return jobs_.empty(); }
    size_t size() const { return jobs_.size(); }
    uint32_t out_dwords() const { return out_dwords_; }
    std::vector<Job>& jobs() { return jobs_; }
    const std::vector<Job>& jobs() const { return jobs_; }

    // Would a job of these sizes overflow the batch? (flush first: Cap)
    bool full_for(uint64_t input_bytes, uint64_t out_dwords, const Limits& lim = {}) const {
        if (jobs_.empty()) return false;
        return jobs_.size() >= lim.max_jobs ||
               bytes_ + input_bytes + out_dwords * 4ull > lim.max_bytes;
    }
    // Batch-absolute output base for the next job's `dwords` of records.
    uint32_t reserve_out(uint32_t dwords) {
        const uint32_t base = out_dwords_;
        out_dwords_ += dwords;
        return base;
    }
    void add(Job&& job) {
        bytes_ += job.input.size();
        for (uint32_t i = 0; i < job.write_count; ++i) {
            const auto& w = job.writes[i];
            if (w.bytes == 0) continue;
            add_range(w.address, w.bytes);
            bytes_ += w.bytes;
        }
        jobs_.push_back(std::move(job));
    }
    // Any pending record in [address, address + size)?
    bool overlaps(uint32_t address, uint64_t size) const {
        if (jobs_.empty() || size == 0) return false;
        const uint64_t a0 = address, a1 = a0 + size;
        if (a1 <= lo_ || a0 >= hi_) return false;
        for (const auto& [r0, r1] : ranges_)
            if (a0 < r1 && r0 < a1) return true;
        return false;
    }
    // Does a draw with this state read memory a pending job writes?
    bool reads_pending(const Gx2State& s) const {
        if (jobs_.empty()) return false;
        for (const auto& ab : s.attribute_buffers)
            if (ab.valid && overlaps(ab.address, ab.size)) return true;
        if (s.last_draw.indexed && s.last_draw.indices != 0 &&
            overlaps(s.last_draw.indices, uint64_t{s.last_draw.count} * 4u))
            return true;
        for (const auto& u : s.vertex_uniform_blocks)
            if (u.valid && overlaps(u.address, u.size)) return true;
        for (const auto& u : s.pixel_uniform_blocks)
            if (u.valid && overlaps(u.address, u.size)) return true;
        for (const uint32_t t : s.vertex_texture_addresses)
            if (t != 0 && overlaps(t, 1)) return true;
        for (const uint32_t t : s.pixel_texture_addresses)
            if (t != 0 && overlaps(t, 1)) return true;
        return false;
    }
    void clear() {
        jobs_.clear();
        ranges_.clear();
        out_dwords_ = 0;
        bytes_ = 0;
        lo_ = UINT64_MAX;
        hi_ = 0;
    }

private:
    void add_range(uint32_t address, uint32_t bytes) {
        const uint64_t r0 = address, r1 = r0 + bytes;
        lo_ = std::min(lo_, r0);
        hi_ = std::max(hi_, r1);
        // Consecutive stream-out draws append to the same buffer: merge.
        if (!ranges_.empty() && ranges_.back().second == r0) {
            ranges_.back().second = r1;
            return;
        }
        ranges_.emplace_back(r0, r1);
    }
    std::vector<Job> jobs_;
    std::vector<std::pair<uint64_t, uint64_t>> ranges_;
    uint32_t out_dwords_{};
    uint64_t bytes_{};
    uint64_t lo_{UINT64_MAX};
    uint64_t hi_{};
};

// Render-thread completion rule (Idle): flush before completing a command
// when nothing else is queued behind it, or the guest waits for this one.
inline bool flush_before_complete(bool pending, uint64_t submitted, uint64_t completed,
                                  uint64_t waiting_ticket) {
    if (!pending) return false;
    const uint64_t this_ticket = completed + 1;
    return submitted <= this_ticket || waiting_ticket == this_ticket;
}

struct Stats {
    uint64_t jobs{};
    uint64_t flushes{};
    std::array<uint64_t, kReasons> reasons{};
    uint64_t wait_ns{};
};

}  // namespace nwii::runtime::sobatch
