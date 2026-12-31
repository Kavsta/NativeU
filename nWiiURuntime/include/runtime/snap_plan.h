#pragma once

// csrender stage 2d NWIIU_RENDER_THREAD_SNAP=2 (default off): copy only the
// bytes a queued draw's shaders read, instead of every bound range (stage 2c,
// SNAP=1: ~60 MB per frame at the Color Splash fountain, 2.5-2.7 ms of the
// guest thread).
//
// The render thread knows, once a shader pair is translated, which vertex
// inputs, texture slots and uniform-block vectors it reads. It publishes that
// as a DrawUse keyed by the (vertex, pixel, fetch) shader addresses; the guest
// thread looks the key up when it queues a draw and plans the copies from it:
//   - texture / sampler descriptors of the sampled slots only (plus word 0 of
//     the other bound pixel slots, which the cube-mask key reads),
//   - the referenced uniform-block vectors (clusters), the fetch-block prefix,
//   - per attribute buffer the stride span of the drawn index range, exactly
//     the span the vertex decode / span signature reads (gx2_draw_prep.h).
// An unknown key (first draws of a new pair) or a pair whose draw fell to the
// software path copies as stage 2c. No SDL, no GX2 runtime: State is any type
// with Gx2State's field names (tests use small structs).

#include "runtime/gx2_draw_prep.h"
#include "runtime/nx_malloc_mode.h"
#include "runtime/latte_shader.h"
#include "runtime/scan_neon.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <string_view>
#include <memory>
#include <mutex>
#include <span>
#include <unordered_map>
#include <vector>

namespace nwii::runtime::rthread {

// One vertex input as the planner needs it.
struct UseInput {
    uint32_t buffer{};    // attribute buffer slot
    uint32_t offset{};    // byte offset in the vertex
    uint32_t bytes{};     // element bytes (drawprep::element_bytes), 0 = not read
    bool instance{};      // instance-rate input, independent of the vertex index range
    bool operator==(const UseInput&) const = default;
};

// Referenced vec4 vectors [first, end) of one uniform block of one stage.
struct UseBlock {
    uint32_t stage{};  // 0 vertex, 1 pixel
    uint32_t block{};
    uint32_t first{}, end{};
    bool operator==(const UseBlock&) const = default;
};

struct DrawUse {
    uint64_t content{};   // the renderer's shader content key for this pair
    bool full{};          // copy as stage 2c (the pair fell to the software path)
    uint32_t vs_slots{}, ps_slots{};             // sampled texture slots (bits)
    std::array<uint32_t, 2> fetch_blocks{};      // per stage, blocks read as fbN[] (bits)
    std::vector<UseInput> inputs;
    std::vector<UseBlock> blocks;
    bool operator==(const DrawUse&) const = default;
    // Dynamic layer masks can change shader identity without changing the
    // bytes required by the guest snapshot. Keep shader identity separate.
    bool same_reads(const DrawUse& b) const {
        return full == b.full && vs_slots == b.vs_slots && ps_slots == b.ps_slots &&
               fetch_blocks == b.fetch_blocks && inputs == b.inputs && blocks == b.blocks;
    }
};

// Two referenced vectors of a block closer than this (in vec4) share a range:
// one copy is cheaper than two ranges plus a lookup.
inline constexpr uint32_t kUseBlockGap = 8;

// What a translated pair reads. `instance[i]` marks an instance-rate input.
inline DrawUse make_draw_use(uint64_t content, std::span<const LatteVertexInput> inputs,
                             std::span<const uint8_t> instance,
                             std::span<const uint32_t> vs_slots,
                             std::span<const uint32_t> ps_slots,
                             std::span<const LatteUniformBlockRef> vertex_refs,
                             std::span<const LatteUniformBlockRef> pixel_refs,
                             std::span<const uint32_t> vertex_fetch_blocks,
                             std::span<const uint32_t> pixel_fetch_blocks) {
    DrawUse use;
    use.content = content;
    const bool lean = nxmalloc::on();  // nxmalloc: reserve once, sort the refs in a kept per-thread buffer
    if (lean) {
        use.inputs.reserve(inputs.size());
        use.blocks.reserve(vertex_refs.size() + pixel_refs.size());
    }
    for (size_t i = 0; i < inputs.size(); ++i) {
        use.inputs.push_back({inputs[i].buffer, inputs[i].offset,
                              drawprep::element_bytes(inputs[i].data_format),
                              i < instance.size() && instance[i] != 0});
    }
    for (const uint32_t s : vs_slots)
        if (s < 32) use.vs_slots |= 1u << s;
    for (const uint32_t s : ps_slots)
        if (s < 32) use.ps_slots |= 1u << s;
    for (const uint32_t b : vertex_fetch_blocks)
        if (b < 32) use.fetch_blocks[0] |= 1u << b;
    for (const uint32_t b : pixel_fetch_blocks)
        if (b < 32) use.fetch_blocks[1] |= 1u << b;
    for (uint32_t stage = 0; stage < 2; ++stage) {
        thread_local std::vector<LatteUniformBlockRef> t_refs;
        std::vector<LatteUniformBlockRef> local_refs;
        std::vector<LatteUniformBlockRef>& refs = lean ? t_refs : local_refs;
        refs.assign(stage == 0 ? vertex_refs.begin() : pixel_refs.begin(),
                    stage == 0 ? vertex_refs.end() : pixel_refs.end());
        std::sort(refs.begin(), refs.end(), [](const auto& a, const auto& b) {
            return a.block != b.block ? a.block < b.block : a.vector < b.vector;
        });
        for (const auto& r : refs) {
            if (!use.blocks.empty() && use.blocks.back().stage == stage &&
                use.blocks.back().block == r.block &&
                r.vector <= use.blocks.back().end + kUseBlockGap) {
                use.blocks.back().end = std::max(use.blocks.back().end, r.vector + 1);
            } else {
                use.blocks.push_back({stage, r.block, r.vector, r.vector + 1});
            }
        }
    }
    return use;
}

static_assert(std::endian::native == std::endian::little,
              "scan_index_range reads little-endian index types as host words");

// Index range of a draw from its index bytes (`p` = count * index size bytes,
// nullptr for a non-indexed draw), exactly as drawprep::read_indices_impl
// computes it (base vertex added with 32-bit wrap).
inline drawprep::IndexRange scan_index_range(const drawprep::DrawDesc& d, const uint8_t* p) {
    drawprep::IndexRange r;
    if (d.count == 0) return r;
    if (!d.indexed) {
        const uint64_t last = uint64_t{d.offset} + d.count - 1;
        r.empty = false;
        if (last <= 0xFFFFFFFFull) {
            r.min_index = d.offset;
            r.max_index = static_cast<uint32_t>(last);
        } else {  // wrapped past 2^32: both ends of the u32 range are drawn
            r.min_index = 0;
            r.max_index = 0xFFFFFFFFu;
        }
        return r;
    }
    if (p == nullptr) return r;
    const uint32_t n = d.count;
    // raw min / max (scan_neon.h: scalar loop, or the NEON kernel with
    // NWIIU_NX_SCAN_NEON=1|verify), then the base vertex
    const scanneon::MinMax mm = scanneon::minmax(d.index_type, p, n);
    uint32_t lo = mm.lo, hi = mm.hi;
    r.empty = false;
    if (uint64_t{hi} + d.offset <= 0xFFFFFFFFull) {
        r.min_index = lo + d.offset;
        r.max_index = hi + d.offset;
        return r;
    }
    // some indices wrap past 2^32 with the base vertex: exact pass
    lo = 0xFFFFFFFFu;
    hi = 0;
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t raw;
        if (d.index_type == 0 || d.index_type == 4) {
            uint16_t v;
            std::memcpy(&v, p + 2 * i, 2);
            raw = d.index_type == 4 ? static_cast<uint16_t>(v << 8 | v >> 8) : v;
        } else {
            std::memcpy(&raw, p + 4 * i, 4);
            if (d.index_type != 1) raw = __builtin_bswap32(raw);
        }
        const uint32_t v = raw + d.offset;
        lo = std::min(lo, v);
        hi = std::max(hi, v);
    }
    r.min_index = lo;
    r.max_index = hi;
    return r;
}

struct PlanOptions {
    bool vertex_ranges{true};  // the renderer decodes the drawn range (NWIIU_VTX_RANGE)
    bool ub_oor{};             // NWIIU_UB_OOR_READ: vectors past a block's size are read
    bool cube_words{};         // NWIIU_CUBE: word 0 of every bound pixel texture is read
    // wwhd5: NWIIU_TEX_ARRAY layer mask (the cube mask with 2D array slots):
    // the render thread reads every bound pixel texture's descriptor (dim,
    // and for a 2D array its image, size, swizzle and slice count to decide
    // static vs GPU-rendered array), so the whole GX2Texture is copied.
    bool array_descs{};
    uint32_t base_instance{};
    uint32_t instances{1};  // one when guest instancing expansion is disabled
    // nxublock step 0b (NWIIU_NX_UBLOCK_BIND=verify): every block a stage uses is copied whole
    // ([address, min(floor16(size), 64 KiB)), once per draw over both stages), so the render thread holds the
    // exact capture-time bytes of each block; ranges that reach past it (fetch prefix with a partial vec4, OOR
    // runs) are added as before. Off = the plan is unchanged.
    bool ublock_whole{};
};
inline constexpr uint32_t kUblockWholeMax = 1u << 16;
inline constexpr uint32_t ublock_whole_bytes(uint32_t size) { return std::min<uint32_t>(size & ~15u, kUblockWholeMax); }

// Classes (RT-STATS / VERIFY order).
enum SnapKind : uint32_t { kSnapTex = 0, kSnapSampler, kSnapBlock, kSnapIndex, kSnapVertex };

// Texture / sampler descriptors the pair reads. add(kind, address, size).
template <class State, class Add>
void plan_textures(const State& s, const DrawUse& use, const PlanOptions& o, Add&& add) {
    for (uint32_t slot = 0; slot < s.pixel_texture_addresses.size() && slot < 32; ++slot) {
        const uint32_t a = s.pixel_texture_addresses[slot];
        if (a == 0) continue;
        if ((use.ps_slots >> slot) & 1u) {
            add(kSnapTex, a, 0x9C);
            if (slot < s.pixel_sampler_addresses.size() && s.pixel_sampler_addresses[slot] != 0)
                add(kSnapSampler, s.pixel_sampler_addresses[slot], 0x0C);
        } else if (o.array_descs) {
            add(kSnapTex, a, 0x9C);  // layer-mask key reads the descriptor
        } else if (o.cube_words) {
            add(kSnapTex, a, 4);  // GX2Texture dim word (cube-mask key)
        }
    }
    for (uint32_t slot = 0; slot < s.vertex_texture_addresses.size() && slot < 32; ++slot) {
        const uint32_t a = s.vertex_texture_addresses[slot];
        if (a != 0 && ((use.vs_slots >> slot) & 1u)) {
            add(kSnapTex, a, 0x9C);
            if (slot < s.vertex_sampler_addresses.size() && s.vertex_sampler_addresses[slot] != 0)
                add(kSnapSampler, s.vertex_sampler_addresses[slot], 0x0C);  // NWIIU_VS_SAMPLER
        }
    }
}

// Limit reuse to one synchronous plan. Never cache descriptor contents or
// addresses between draws. Collisions only cause an extra copy. In particular
// a 4-byte cube word does not cover a full descriptor at the same address.
template <class State, class Add>
void plan_unique_textures(const State& state, const DrawUse& use, const PlanOptions& options,
                          Add&& add) {
    std::array<uint64_t, 16> recent{};
    plan_textures(state, use, options, [&](uint32_t kind, uint32_t address, uint32_t size) {
        const uint64_t key = (uint64_t{address} << 32) | (uint64_t{kind} << 24) | size;
        auto& slot = recent[(address * 0x9E3779B9u) >> 28];
        if (slot == key) return;
        slot = key;
        add(kind, address, size);
    });
}

// Referenced uniform-block bytes and fetch-block prefixes.
template <class State, class Add>
void plan_blocks(const State& s, const DrawUse& use, const PlanOptions& o, Add&& add) {
    // nxublock step 0b: whole blocks first, deduplicated (address, bytes) over both stages
    std::array<uint64_t, 32> whole{};
    size_t whole_n = 0;
    const auto covered = [&](uint32_t address, uint64_t lo, uint64_t hi) {
        for (size_t i = 0; i < whole_n; ++i)
            if (uint32_t(whole[i] >> 32) == address && hi <= uint32_t(whole[i])) return lo < hi;
        return false;
    };
    if (o.ublock_whole) {
        const auto add_whole = [&](const auto& b) {
            if (!b.valid || b.address == 0) return;
            const uint32_t n = ublock_whole_bytes(b.size);
            if (n == 0 || uint64_t{b.address} + n > (uint64_t{1} << 32)) return;
            const uint64_t key = uint64_t{b.address} << 32 | n;
            for (size_t i = 0; i < whole_n; ++i)
                if (whole[i] == key) return;
            if (whole_n < whole.size()) whole[whole_n++] = key;
            add(kSnapBlock, b.address, n);
        };
        for (const auto& u : use.blocks) {
            const auto& blocks = u.stage == 0 ? s.vertex_uniform_blocks : s.pixel_uniform_blocks;
            if (u.block < blocks.size()) add_whole(blocks[u.block]);
        }
        for (uint32_t stage = 0; stage < 2; ++stage) {
            const auto& blocks = stage == 0 ? s.vertex_uniform_blocks : s.pixel_uniform_blocks;
            for (uint32_t m = use.fetch_blocks[stage]; m != 0; m &= m - 1) {
                const uint32_t block = static_cast<uint32_t>(std::countr_zero(m));
                if (block < blocks.size()) add_whole(blocks[block]);
            }
        }
    }
    for (const auto& u : use.blocks) {
        const auto& blocks = u.stage == 0 ? s.vertex_uniform_blocks : s.pixel_uniform_blocks;
        if (u.block >= blocks.size()) continue;
        const auto& b = blocks[u.block];
        if (!b.valid || b.address == 0) continue;
        uint64_t lo = uint64_t{u.first} * 16, hi = uint64_t{u.end} * 16;
        if (!o.ub_oor) hi = std::min<uint64_t>(hi, uint64_t{b.size / 16} * 16);  // read_uniform_vector
        if (hi <= lo) continue;
        if (uint64_t{b.address} + hi > (uint64_t{1} << 32)) continue;
        if (covered(b.address, lo, hi)) continue;  // inside the whole-block copy
        add(kSnapBlock, b.address + static_cast<uint32_t>(lo), hi - lo);
    }
    for (uint32_t stage = 0; stage < 2; ++stage) {
        const auto& blocks = stage == 0 ? s.vertex_uniform_blocks : s.pixel_uniform_blocks;
        const uint32_t fetch_vectors = latte_fetch_block_vectors(
            static_cast<size_t>(std::popcount(use.fetch_blocks[stage])));
        for (uint32_t m = use.fetch_blocks[stage]; m != 0; m &= m - 1) {
            const uint32_t block = static_cast<uint32_t>(std::countr_zero(m));
            if (block >= blocks.size() || !blocks[block].valid) continue;
            const uint32_t words = std::min<uint32_t>(blocks[block].size / 4,
                                                      fetch_vectors * 4);
            if (words != 0 && !covered(blocks[block].address, 0, uint64_t{words} * 4))
                add(kSnapBlock, blocks[block].address, uint64_t{words} * 4);
        }
    }
}

// Vertex bytes: per used attribute buffer the union of its inputs' stream
// spans over the drawn index range (drawprep::stream_span), the single element
// of a stride-0 input, the drawn instance span, or the whole buffer when the renderer
// decodes it whole (no VTX_RANGE, empty or pathological range).
template <class State, class Add>
void plan_vertices(const State& s, const DrawUse& use, const PlanOptions& o,
                   const drawprep::IndexRange& ir, Add&& add) {
    const bool range_mode = o.vertex_ranges && !ir.empty &&
                            ir.max_index - ir.min_index < drawprep::max_range_vertices;
    constexpr size_t kBuffers = 32;
    std::array<uint64_t, kBuffers> lo, hi;
    lo.fill(~uint64_t{0});
    hi.fill(0);
    for (const auto& in : use.inputs) {
        if (in.buffer >= s.attribute_buffers.size() || in.buffer >= kBuffers) continue;
        const auto& b = s.attribute_buffers[in.buffer];
        if (!b.valid || in.bytes == 0) continue;
        const uint32_t stride = b.stride;
        uint64_t l, h;
        if (in.instance && stride != 0) {
            // The initial decode reads the base instance. CPU expansion then
            // reads each element at its original stride. A custom divisor can
            // only decrease that count, so plan the divisor-one upper bound.
            const uint64_t skip = uint64_t{o.base_instance} * stride;
            if (skip && !drawprep::instance_element_fits(
                    b.address, b.size, skip, in.offset, in.bytes)) continue;
            l = uint64_t{b.address} + skip + in.offset;
            h = l + in.bytes;
            if (range_mode && drawprep::deinstance_fits(
                    o.instances, ir.max_index - ir.min_index + 1, 0)) {
                const uint32_t available = (b.size - static_cast<uint32_t>(skip)) / stride;
                const uint32_t count = std::min(o.instances, available);
                if (count > 1) h += uint64_t{count - 1} * stride;
            }
        } else if (stride == 0) {
            l = uint64_t{b.address} + in.offset;
            h = l + in.bytes;
        } else if (!range_mode) {
            l = b.address;  // legacy / VTX_CACHE extent: the whole bound buffer
            h = uint64_t{b.address} + b.size;
        } else {
            const uint32_t avail = b.size / stride;
            const uint64_t limit = std::min<uint64_t>(uint64_t{ir.max_index} + 1, avail);
            if (limit <= ir.min_index) continue;
            l = uint64_t{b.address} + uint64_t{ir.min_index} * stride;
            h = std::max(uint64_t{b.address} + limit * stride,
                         uint64_t{b.address} + in.offset + (limit - 1) * stride + in.bytes);
        }
        lo[in.buffer] = std::min(lo[in.buffer], l);
        hi[in.buffer] = std::max(hi[in.buffer], h);
    }
    for (uint32_t i = 0; i < kBuffers && i < s.attribute_buffers.size(); ++i) {
        if (hi[i] <= lo[i] || hi[i] > (uint64_t{1} << 32)) continue;
        add(kSnapVertex, static_cast<uint32_t>(lo[i]), hi[i] - lo[i]);
    }
}

// Shader-pair uses, published by the render thread and read by ONE guest
// thread. The guest keeps a private copy of each entry it looked up and only
// takes the lock when something was published since (steady state: no lock).
class UseTable {
public:
    using Ptr = std::shared_ptr<const DrawUse>;
    struct Key {
        uint32_t vs{}, ps{}, fs{};
        bool operator==(const Key&) const = default;
    };
    struct KeyHash {
        size_t operator()(const Key& k) const {
            uint64_t h = (uint64_t{k.vs} << 32 | k.ps) * 0x9E3779B97F4A7C15ull;
            h ^= (uint64_t{k.fs} + (h >> 29)) * 0xBF58476D1CE4E5B9ull;
            return static_cast<size_t>(h ^ (h >> 31));
        }
    };

    UseTable() : UseTable([] {
        const char* v = std::getenv("NWIIU_SNAP_KEY_VERSION");
        return v && std::string_view(v) == "1";
    }()) {}
    explicit UseTable(bool keyed) : keyed_(keyed) {}

    // A null publication withdraws the key and clears any ambiguity. A
    // different layout at the same triple cannot be selected safely on the
    // producer, so retain the full-copy fallback for subsequent commands.
    void publish(Key key, Ptr use) {
        std::lock_guard lock(mutex_);
        auto& entry = shared_[key];
        if (keyed_ && use && entry.use) {
            if (entry.use->same_reads(*use)) {
                entry.content.store(use->content, std::memory_order_release);
                ++equivalent_;
                return;
            }
            if (entry.use->full) return;
            if (!use->full) {
                auto full = std::make_shared<DrawUse>();
                full->full = true;
                full->content = use->content;
                use = std::move(full);
                ++ambiguous_;
            }
        }
        entry.use = std::move(use);
        if (keyed_) {
            entry.generation.fetch_add(1, std::memory_order_release);
            entry.content.store(entry.use ? entry.use->content : 0, std::memory_order_release);
        }
        version_.fetch_add(1, std::memory_order_release);
    }

    // Only one reader. Borrow its cached plan until the next lookup. Only
    // the reader modifies local_, so publication never races its shared_ptr.
    // The actual content ID must travel separately from an equivalent plan.
    const DrawUse* for_capture(Key key, uint64_t& content) {
        const auto& cached = lookup(key, content);
        return cached.get();
    }
    Ptr find(Key key) {
        uint64_t content;
        const auto& use = lookup(key, content);
        if (!use || use->content == content) return use;
        auto copy = std::make_shared<DrawUse>(*use);
        copy->content = content;
        return copy;
    }
    bool keyed() const { return keyed_; }
    uint64_t equivalent() const { std::lock_guard lock(mutex_); return equivalent_; }
    uint64_t ambiguous() const { std::lock_guard lock(mutex_); return ambiguous_; }
    uint64_t refreshes() const { return refreshes_; }  // reader thread
    size_t size() const {
        std::lock_guard lock(mutex_);
        return shared_.size();
    }

private:
    static constexpr size_t kLocalCap = 1u << 15;
    struct Published {
        Ptr use;  // under mutex_
        std::atomic<uint64_t> generation{}, content{};
    };
    struct Local {
        Ptr use;
        uint64_t version{};
        const Published* entry{};
    };
    const Ptr& lookup(Key key, uint64_t& content) {
        if (const auto it = local_.find(key); it != local_.end()) {
            const auto& cached = it->second;
            if (const auto* entry = cached.entry) {
                // Read in reverse publication order. Observing a new plan's
                // content necessarily makes its generation visible too.
                content = entry->content.load(std::memory_order_acquire);
                if (entry->generation.load(std::memory_order_acquire) == cached.version)
                    return cached.use;
            } else if (version_.load(std::memory_order_acquire) == cached.version) {
                content = cached.use ? cached.use->content : 0;
                return cached.use;
            }
        }
        if (local_.size() >= kLocalCap) local_.clear();
        auto& cached = local_[key];
        std::lock_guard lock(mutex_);
        ++refreshes_;
        const auto it = shared_.find(key);
        // Map nodes survive rehash. Never erase a withdrawn node since a
        // reader can retain its address until its local cache is cleared.
        const auto* entry = it == shared_.end() ? nullptr : &it->second;
        cached.use = entry ? entry->use : nullptr;
        cached.entry = keyed_ ? entry : nullptr;
        cached.version = (cached.entry ? entry->generation : version_).load(std::memory_order_relaxed);
        content = cached.entry ? entry->content.load(std::memory_order_relaxed)
                               : (cached.use ? cached.use->content : 0);
        return cached.use;
    }
    const bool keyed_;
    mutable std::mutex mutex_;
    uint64_t equivalent_{}, ambiguous_{};
    std::unordered_map<Key, Published, KeyHash> shared_;
    std::atomic<uint64_t> version_{1};
    std::unordered_map<Key, Local, KeyHash> local_;  // reader thread only
    uint64_t refreshes_{};
};

} // namespace nwii::runtime::rthread
