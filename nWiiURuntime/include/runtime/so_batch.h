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

// 0 off, 1 batch on the renderer's GPU queue, 2 batch on an own GPU queue
// (a second SDL_GPU device: the wait no longer queues behind render work).
inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    return v[0] == '2' ? 2 : 1;
}

enum Reason : uint32_t { Read, NonDraw, Idle, Cap, kReasons };
inline constexpr std::array<const char*, kReasons> kReasonNames{"read", "nondraw", "idle", "cap"};

struct Write {
    uint32_t address{};
    uint32_t bytes{};
    uint32_t out_dword{};  // offset of this buffer's records in the batch output
    uint32_t region_bytes{};  // bytes the kernel computes for this buffer (vertices * stride)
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
    uint64_t ticket{};                       // sogpu: ring ticket of the queuing command
    uint64_t uni_fnv{};                      // sogpu NWIIU_SO_AUDIT: uniform words hash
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
        return reads_pending_nonattr(s);
    }
    // yoshidraw2 diagnostic: which binding classes of a draw read pending
    // records (bit 0 attribute, 1 index, 2 vertex uniform block, 3 pixel
    // uniform block, 4 vertex texture, 5 pixel texture).
    uint32_t pending_classes(const Gx2State& s) const {
        uint32_t m = 0;
        if (jobs_.empty()) return 0;
        for (const auto& ab : s.attribute_buffers)
            if (ab.valid && overlaps(ab.address, ab.size)) m |= 1u;
        if (s.last_draw.indexed && s.last_draw.indices != 0 &&
            overlaps(s.last_draw.indices, uint64_t{s.last_draw.count} * 4u))
            m |= 2u;
        for (const auto& u : s.vertex_uniform_blocks)
            if (u.valid && overlaps(u.address, u.size)) m |= 4u;
        for (const auto& u : s.pixel_uniform_blocks)
            if (u.valid && overlaps(u.address, u.size)) m |= 8u;
        for (const uint32_t t : s.vertex_texture_addresses)
            if (t != 0 && overlaps(t, 1)) m |= 16u;
        for (const uint32_t t : s.pixel_texture_addresses)
            if (t != 0 && overlaps(t, 1)) m |= 32u;
        return m;
    }
    // yoshidraw2 NWIIU_SO_GPU: the same without the vertex attribute buffers
    // (those are checked per decoded input and may be served on the GPU).
    bool reads_pending_nonattr(const Gx2State& s) const {
        if (jobs_.empty()) return false;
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

// ---------------------------------------------------------------------------
// yoshidraw2 NWIIU_SO_GPU=1 (needs NWIIU_SO_BATCH=1, default off): GPU-resident
// stream-out. A draw that reads pending records as a vertex attribute no longer
// waits for them: a gather kernel copies the records, still on the GPU, into
// the draw's decoded vertex stream (the layout drawprep::decode_vertices makes
// from guest memory), recorded before the draw on the same queue. The records
// still reach guest memory at the batch flush points (NonDraw / Idle / Cap /
// any reader the GPU cannot serve), with one fence wait, as with SO_BATCH=1.
inline bool parse_gpu(const char* v) { return v != nullptr && v[0] != '\0' && v[0] != '0'; }
// NWIIU_SO_GPU=2: also serve draws' attribute reads of pending records by
// gathers (not seen in Yoshi W1-7: its draws read last frame's records; it
// defers the flush of draws whose stale bindings overlap the records).
inline bool parse_gpu_draws(const char* v) { return v != nullptr && v[0] == '2'; }

// One gathered input: dwords of the batch output -> a packed stream.
struct Gather {
    uint32_t src_dword{};   // batch-absolute dword of vertex `first`, element start
    uint32_t stride_dw{};   // guest stride in dwords
    uint32_t comps{};       // 32-bit components per vertex (1-4)
    uint32_t count{};       // vertices in the stream
    uint32_t valid{};       // vertices read from records (the rest stay 0, like decode)
    uint32_t endian{};      // Latte vertex endian mode 0-2
    uint32_t dst_dword{};   // dword offset in the destination buffer (filled by the GPU side)
    uint32_t dst_stride_dw{};  // destination dwords per vertex; 0 = packed (comps)
};

enum Serve : uint32_t { ServeOk, ServeNotPending, ServeFormat, ServeAlign, ServePartial, kServes };
inline constexpr std::array<const char*, kServes> kServeNames{"ok", "notpending", "format", "align", "partial"};

// Can the CPU decode of one wide (32-bit component) input be replaced by a
// gather from the batch output? ServeNotPending: none of the bytes it reads is
// pending (decode from memory as usual). ServeOk fills `g` (dst_dword 0).
// Exact when the one job that last writes the bytes covers them all, inside
// the region its kernel computes (so the bytes are what the flush would put in
// memory): records are written in job order, so a later partial overlap or a
// read past the kernel's region is a miss (the caller flushes).
// `comps` = drawprep::wide_components (0 for the narrow formats, which the
// CPU converts: a miss when pending), `elem` = drawprep::element_bytes.
inline Serve plan_gather(const std::vector<Job>& jobs, uint32_t address, uint32_t stride,
                         uint32_t offset, uint32_t comps, uint32_t elem, uint32_t endian,
                         uint32_t first, uint32_t count, uint32_t available, Gather& g) {
    const uint32_t limit = stride == 0 ? first + count : std::min(first + count, available);
    if (limit <= first || elem == 0) return ServeNotPending;
    const uint32_t valid = limit - first;
    const uint64_t lo = uint64_t{address} + offset + uint64_t{first} * stride;
    const uint64_t hi = lo + uint64_t{valid - 1} * stride + elem;
    for (size_t j = jobs.size(); j-- > 0;) {
        const auto& job = jobs[j];
        for (uint32_t i = job.write_count; i-- > 0;) {
            const auto& w = job.writes[i];
            const uint64_t w0 = w.address, w1 = w0 + w.bytes;
            if (w.bytes == 0 || hi <= w0 || lo >= w1) continue;
            if (comps == 0 || comps > 4 || elem != comps * 4u || endian > 2) return ServeFormat;
            if (lo < w0 || hi > w1 || hi - w0 > w.region_bytes) return ServePartial;
            if (stride == 0 || stride % 4 != 0 || (lo - w0) % 4 != 0) return ServeAlign;
            g = Gather{w.out_dword + static_cast<uint32_t>((lo - w0) / 4), stride / 4, comps, count,
                       valid, endian, 0};
            return ServeOk;
        }
    }
    return ServeNotPending;
}

// CPU reference of the gather kernel (tests; the GLSL in latte_shader.cpp is
// the same arithmetic): `out` = batch output words, `dst` = count * comps words.
inline uint32_t gather_bswap(uint32_t w) {
    return (w << 24) | ((w & 0xFF00u) << 8) | ((w >> 8) & 0xFF00u) | (w >> 24);
}
inline void gather_cpu(const std::vector<uint32_t>& out, const Gather& g, uint32_t* dst) {
    for (uint32_t v = 0; v < g.count; ++v) {
        for (uint32_t c = 0; c < g.comps; ++c) {
            uint32_t w = 0;
            if (v < g.valid) {
                // guest memory holds the words' host (little-endian) bytes; a
                // guest big-endian read32 of them is the byte swap
                w = gather_bswap(out[size_t{g.src_dword} + size_t{v} * g.stride_dw + c]);
                if (g.endian == 0) w = gather_bswap(w);
                else if (g.endian == 1) w = (w << 16) | (w >> 16);
            }
            dst[size_t{g.dst_dword} + size_t{v} * (g.dst_stride_dw == 0 ? g.comps : g.dst_stride_dw) + c] = w;
        }
    }
}

// Hoist write-after-read guard: the memory ranges a (non-hoisted) draw may
// read, conservatively (every valid binding), and whether a stream-out draw's
// records would land in any of them. A stream-out may only be hoisted past the
// draws in between when it writes none of what they read.
using Range = std::pair<uint64_t, uint64_t>;
inline void add_draw_reads(const Gx2State& s, std::vector<Range>& out) {
    const auto add = [&](uint32_t a, uint64_t n) { if (n != 0) out.emplace_back(a, uint64_t{a} + n); };
    for (const auto& ab : s.attribute_buffers)
        if (ab.valid) add(ab.address, ab.size);
    if (s.last_draw.indexed && s.last_draw.indices != 0) add(s.last_draw.indices, uint64_t{s.last_draw.count} * 4u);
    for (const auto& u : s.vertex_uniform_blocks)
        if (u.valid) add(u.address, u.size);
    for (const auto& u : s.pixel_uniform_blocks)
        if (u.valid) add(u.address, u.size);
    for (const uint32_t t : s.vertex_texture_addresses)
        if (t != 0) add(t, 1);
    for (const uint32_t t : s.pixel_texture_addresses)
        if (t != 0) add(t, 1);
}
inline bool writes_overlap(const Gx2StreamOutState& so, const std::vector<Range>& reads) {
    for (uint32_t b = 0; b < kGx2StreamOutBuffers; ++b) {
        if ((so.draw_mask & (1u << b)) == 0 || so.draw_bytes[b] == 0) continue;
        const uint64_t w0 = so.draw_address[b], w1 = w0 + so.draw_bytes[b];
        for (const auto& [r0, r1] : reads)
            if (w0 < r1 && r0 < w1) return true;
    }
    return false;
}

// Render-thread completion rule (Idle): flush before completing a command
// when nothing else is queued behind it, or the guest waits for this one.
inline bool flush_before_complete(bool pending, uint64_t submitted, uint64_t completed,
                                  uint64_t waiting_ticket) {
    if (!pending) return false;
    const uint64_t this_ticket = completed + 1;
    return submitted <= this_ticket || waiting_ticket == this_ticket;
}

// NWIIU_SO_HOIST: how many queued commands to look ahead (0 off, "1" = 256).
inline size_t parse_hoist(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    const unsigned long n = std::strtoul(v, nullptr, 10);
    return n <= 1 ? 256 : std::min<unsigned long>(n, 2048);
}

struct Stats {
    uint64_t jobs{};
    uint64_t hoisted{};
    uint64_t flushes{};
    std::array<uint64_t, kReasons> reasons{};
    uint64_t wait_ns{};
    std::array<uint64_t, kServes> serves{};  // yoshidraw2 NWIIU_SO_GPU per-input outcomes
    uint64_t served_draws{};
    std::array<uint64_t, 8> read_classes{};  // per pending_classes bit; [6] instanced, [7] stream-out draw
    uint64_t chained_jobs{};  // yoshidraw2: stream-out jobs whose pending inputs were gathered on the GPU
    std::array<uint64_t, kServes> chain_serves{};
    std::array<uint64_t, 8> read_sites{};  // yoshidraw2: Read flushes by site (kernel-dep, draw, fallback, not-range, plan, software, kdep via attribute, kdep via block)
};

}  // namespace nwii::runtime::sobatch
