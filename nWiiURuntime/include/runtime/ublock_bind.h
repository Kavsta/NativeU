#pragma once
// nxublock (fabletricks brief 1, step 0) NWIIU_NX_UBLOCK_BIND=profile|verify (default off; "1" is refused
// until the bind path exists and runs as profile). Today every draw assembles a packed uniform image per stage
// (c[] + one gathered vec4 per referenced (block, vector) + fbN[] copies, latte_shader.h) and pushes it. The
// brief's plan is to keep each guest uniform block resident in a GPU slot keyed by (address, size, generation)
// and bind it, so an unchanged block moves no bytes. This header holds the pure parts:
//   - Mode / word parser;
//   - the deko3d / uam binding facts and the per-stage plan (which blocks a shader would bind, and whether it fits);
//   - Census: the step-0 counters (go rule: fresh block bytes <= 15 % of pushed bytes AND uniform path >= 8 ms/f on
//     the HW render thread);
//   - Mirror: the block-slot store of the design (new generation -> new slot, old slot freed 2 swaps after its last
//     use, zero tail, pool bound). In verify mode it is a CPU model: every referenced vector of the packed image is
//     compared with the slot bytes (raw guest bytes, no swap), so the read rules and the byte order are proven on
//     real streams before a single shader is changed.
// No behaviour change in any mode: profile and verify only read the snapshot the draw already reads.
//
// Facts settled 2026-12-24 (step 0 open questions):
//   - deko3d: DK_NUM_UNIFORM_BUFS = 16 per stage, DK_UNIFORM_BUF_ALIGNMENT = 0x100, DK_UNIFORM_BUF_MAX_SIZE = 0x10000.
//   - uam (devkitA64 r30 tools/bin/uam): GLSL with 16 std140 blocks at binding 0..15 compiles for vert and frag;
//     binding 16 fails ("exceeds the maximum number of UBO binding points (16)"); a 4096-vec4 (64 KiB) block
//     compiles. So binding 0 keeps c[] and at most 15 guest blocks bind per stage, by compact index (binding =
//     1 + first-use order), not by guest block number (1 + 15 would be binding 16).
//   - Byte order: uniform blocks are little-endian words in guest memory; the packed image is their raw bytes
//     (captured_span memcpy / read_bytes / SDL_Swap32(read32) all give the same bytes). A slot is a raw copy.
//     verify checks it on every referenced vector.

#include "runtime/gx2_runtime.h"
#include "runtime/latte_shader.h"
#include "runtime/ublock_glsl.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace nwii::runtime::ublock {

enum class Mode : uint8_t { Off, Profile, Verify, On };
inline Mode parse_mode(const char* v) {
    if (v == nullptr) return Mode::Off;
    if (std::strcmp(v, "profile") == 0) return Mode::Profile;
    if (std::strcmp(v, "verify") == 0) return Mode::Verify;
    if (std::strcmp(v, "1") == 0) return Mode::On;
    return Mode::Off;
}
inline const char* mode_name(Mode m) {
    switch (m) {
    case Mode::Profile: return "profile";
    case Mode::Verify: return "verify";
    case Mode::On: return "1";
    default: return "off";
    }
}
// What the renderer runs for a parsed word: "1" has no bind path yet -> profile (logged as refused).
inline Mode effective_mode(Mode m) { return m == Mode::On ? Mode::Profile : m; }

inline constexpr uint32_t kSlotAlign = 0x100;                          // DK_UNIFORM_BUF_ALIGNMENT
inline constexpr uint32_t kMaxBindBytes = 0x10000;                     // DK_UNIFORM_BUF_MAX_SIZE

inline constexpr uint32_t align_up(uint32_t v, uint32_t a) { return (v + a - 1) / a * a; }
inline constexpr uint32_t floor16(uint32_t v) { return v & ~15u; }

// Bytes a slot holds for a block of `size` bytes: whole vec4 only (a partial trailing vector reads zero in the
// packed b[] path, load_uniform_vector), at least `need` (the longest declared read), aligned, capped at 64 KiB.
inline uint32_t slot_bytes(uint32_t size, uint32_t need) {
    const uint32_t want = std::max<uint32_t>({floor16(size), need, 16u});
    return std::min<uint32_t>(align_up(want, kSlotAlign), kMaxBindBytes);
}

// ---------------------------------------------------------------- push timing (WiiUGpu::push_uniform)
struct PushCounters {
    std::atomic<bool> on{false};
    std::atomic<uint64_t> pushes{0}, bytes{0}, ns{0};
};
inline PushCounters& push_counters() {
    static PushCounters c;
    return c;
}
inline uint64_t now_ns() {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
// One per push_uniform call (every return path): count + wall time, only while a census runs.
struct PushScope {
    uint64_t t0{};
    uint32_t bytes{};
    explicit PushScope(uint32_t b) {
        if (push_counters().on.load(std::memory_order_relaxed)) t0 = now_ns(), bytes = b;
    }
    ~PushScope() {
        if (t0 == 0) return;
        auto& c = push_counters();
        c.pushes.fetch_add(1, std::memory_order_relaxed);
        c.bytes.fetch_add(bytes, std::memory_order_relaxed);
        c.ns.fetch_add(now_ns() - t0, std::memory_order_relaxed);
    }
};

// ---------------------------------------------------------------- slot memory (step 1)
// Where a slot's GPU copy lives. The Mirror asks for `bytes` (a multiple of kSlotAlign) and frees the same handle
// only after the retire rule; the backend never sees a free of memory the GPU may still read.
struct Backing {
    virtual ~Backing() = default;
    // cpu: write pointer (uncached / write-combined is fine: the Mirror only writes), gpu: address to bind
    virtual bool alloc(uint32_t bytes, uint8_t*& cpu, uint64_t& gpu, uint64_t& handle) = 0;
    virtual void free(uint64_t handle, uint32_t bytes) = 0;
};

// Size classes over big chunks from one provider (the shim's uniform host pool on the Switch): 256 B .. 64 KiB,
// powers of two, one free list per class. Chunks are never given back (the Mirror's pool bound caps live bytes),
// so a run reaches a steady state with no provider call per frame.
class ChunkBacking final : public Backing {
public:
    // chunk(bytes, cpu, gpu): provide `bytes` of GPU-visible memory aligned to kSlotAlign; false = out of memory
    using Chunk = bool (*)(void* ctx, uint32_t bytes, uint8_t*& cpu, uint64_t& gpu);
    static constexpr uint32_t kChunkBytes = 256u << 10;
    static constexpr uint32_t kClasses = 9;  // 256 << 0 .. 256 << 8 = 64 KiB
    ChunkBacking(Chunk chunk, void* ctx) : chunk_(chunk), ctx_(ctx) {}
    static uint32_t class_of(uint32_t bytes) {
        uint32_t c = 0;
        while (c + 1 < kClasses && (256u << c) < bytes) ++c;
        return c;
    }
    bool alloc(uint32_t bytes, uint8_t*& cpu, uint64_t& gpu, uint64_t& handle) override {
        if (bytes == 0 || bytes > (256u << (kClasses - 1))) return false;
        const uint32_t c = class_of(bytes);
        auto& list = free_[c];
        if (list.empty()) {
            uint8_t* p = nullptr;
            uint64_t g = 0;
            if (!chunk_(ctx_, kChunkBytes, p, g)) return false;
            ++chunks_;
            const uint32_t step = 256u << c;
            for (uint32_t off = kChunkBytes; off >= step; off -= step) list.push_back({p + off - step, g + off - step});
        }
        const Piece piece = list.back();
        list.pop_back();
        cpu = piece.cpu;
        gpu = piece.gpu;
        if (!spare_.empty()) {  // handles are indices into pieces_, reused
            handle = spare_.back();
            spare_.pop_back();
            pieces_[handle] = {piece.cpu, piece.gpu, c};
        } else {
            handle = static_cast<uint64_t>(pieces_.size());
            pieces_.push_back({piece.cpu, piece.gpu, c});
        }
        live_bytes_ += 256u << c;
        return true;
    }
    void free(uint64_t handle, uint32_t) override {
        if (handle >= pieces_.size()) return;
        Owned& o = pieces_[handle];
        if (o.cls == kFree) return;
        free_[o.cls].push_back({o.cpu, o.gpu});
        live_bytes_ -= 256u << o.cls;
        o.cls = kFree;
        spare_.push_back(handle);
    }
    uint64_t chunks() const { return chunks_; }
    uint64_t live_bytes() const { return live_bytes_; }

private:
    static constexpr uint32_t kFree = ~0u;
    struct Piece {
        uint8_t* cpu;
        uint64_t gpu;
    };
    struct Owned {
        uint8_t* cpu;
        uint64_t gpu;
        uint32_t cls;
    };
    Chunk chunk_;
    void* ctx_;
    std::array<std::vector<Piece>, kClasses> free_{};
    std::vector<Owned> pieces_;
    std::vector<uint64_t> spare_;
    uint64_t chunks_{}, live_bytes_{};
};

// ---------------------------------------------------------------- mirror (design item 2)
// Without a Backing it is the CPU model verify runs; with one (=1) every slot also has a GPU copy that draws bind.
class Mirror {
public:
    struct Slot {
        uint64_t key{};
        uint32_t size{};       // guest block size
        uint64_t last_swap{};  // swap of the last use
        std::vector<uint8_t> data;  // slot_bytes(): block bytes (whole vec4), zero tail
        uint8_t* cpu{};             // GPU copy (Backing), nullptr in the CPU model
        uint64_t gpu{};
        uint64_t handle{};
    };
    struct Stats {
        uint64_t fresh{}, reuse{}, fresh_bytes{}, freed{}, evicted{}, fail{};
    };
    explicit Mirror(uint64_t pool_max = 8u << 20, Backing* backing = nullptr, uint64_t retire_swaps = 2)
        : pool_max_(pool_max), backing_(backing), retire_swaps_(retire_swaps) {}
    ~Mirror() {
        if (backing_ == nullptr) return;
        for (auto& [id, s] : live_) backing_->free(s.handle, static_cast<uint32_t>(s.data.size()));
        for (const auto& r : retired_) backing_->free(r.handle, r.bytes);
    }
    Mirror(const Mirror&) = delete;
    Mirror& operator=(const Mirror&) = delete;

    // The slot of (address, size) at `key`; a new key (or a longer `need`) takes a new slot filled by
    // fill(dest, bytes) with the block's first `bytes` bytes (raw guest order); the rest stays zero.
    // With a Backing: nullptr when no GPU memory could be had (counted as fail).
    template <typename Fill>
    const Slot* use_ptr(uint32_t address, uint32_t size, uint64_t key, uint32_t need, Fill&& fill,
                        bool* fresh = nullptr) {
        if (fresh != nullptr) *fresh = false;
        const uint64_t id = uint64_t{address} << 32 | size;
        const uint32_t bytes = slot_bytes(size, need);
        auto it = live_.find(id);
        if (it != live_.end() && it->second.key == key && it->second.data.size() >= bytes) {
            it->second.last_swap = swap_;
            ++stats_.reuse;
            return &it->second;
        }
        if (it != live_.end()) {  // generation moved: the old slot retires retire_swaps after its last use
            retire(it->second);
            live_.erase(it);
        }
        if (fresh != nullptr) *fresh = true;
        Slot s;
        s.key = key;
        s.size = size;
        s.last_swap = swap_;
        if (backing_ != nullptr && !backing_->alloc(bytes, s.cpu, s.gpu, s.handle)) {
            end_frame_evict(true);  // make room from slots no draw used for retire_swaps, then once more
            if (!backing_->alloc(bytes, s.cpu, s.gpu, s.handle)) {
                ++stats_.fail;
                return nullptr;
            }
        }
        s.data.assign(bytes, 0);
        const uint32_t copy = std::min<uint32_t>(floor16(size), bytes);
        if (copy != 0) fill(s.data.data(), copy);
        if (s.cpu != nullptr) std::memcpy(s.cpu, s.data.data(), bytes);
        ++stats_.fresh;
        stats_.fresh_bytes += copy;
        pool_live_ += bytes;
        return &live_.emplace(id, std::move(s)).first->second;
    }
    // CPU model (no Backing): never fails.
    template <typename Fill>
    const Slot& use(uint32_t address, uint32_t size, uint64_t key, uint32_t need, Fill&& fill,
                    bool* fresh = nullptr) {
        return *use_ptr(address, size, key, need, std::forward<Fill>(fill), fresh);
    }
    // Refill a slot in place (verify found the guest wrote the block without a generation bump). With a Backing
    // the slot moves to new GPU memory (the old copy may still be read by a submitted draw).
    template <typename Fill>
    void refill(uint32_t address, uint32_t size, Fill&& fill) {
        auto it = live_.find(uint64_t{address} << 32 | size);
        if (it == live_.end()) return;
        Slot& s = it->second;
        std::fill(s.data.begin(), s.data.end(), uint8_t{0});
        const uint32_t copy = std::min<uint32_t>(floor16(size), static_cast<uint32_t>(s.data.size()));
        if (copy != 0) fill(s.data.data(), copy);
        if (backing_ == nullptr) return;
        const uint32_t bytes = static_cast<uint32_t>(s.data.size());
        Retired old{swap_ + retire_swaps_, bytes, s.handle};
        if (!backing_->alloc(bytes, s.cpu, s.gpu, s.handle)) {
            ++stats_.fail;
            live_.erase(it);  // no copy left to bind: the next use makes a new slot
            pool_live_ -= bytes;
            retired_.push_back(old);
            return;
        }
        retired_.push_back(old);
        std::memcpy(s.cpu, s.data.data(), bytes);
    }
    // At each swap: free retired slots whose retire_swaps passed; over the pool bound, evict live slots unused for
    // retire_swaps (they would go through the same retire rule on the GPU).
    void end_frame() {
        ++swap_;
        size_t w = 0;
        for (const auto& r : retired_) {
            if (r.free_at <= swap_) {
                ++stats_.freed;
                if (backing_ != nullptr) backing_->free(r.handle, r.bytes);
            } else {
                retired_[w++] = r;
            }
        }
        retired_.resize(w);
        end_frame_evict(false);
    }
    uint64_t pool_bytes() const {
        uint64_t r = pool_live_;
        for (const auto& x : retired_) r += x.bytes;
        return r;
    }
    size_t slots() const { return live_.size(); }
    size_t retired() const { return retired_.size(); }
    uint64_t swap() const { return swap_; }
    uint64_t retire_swaps() const { return retire_swaps_; }
    Stats take_stats() { return std::exchange(stats_, {}); }
    const Slot* find(uint32_t address, uint32_t size) const {
        const auto it = live_.find(uint64_t{address} << 32 | size);
        return it == live_.end() ? nullptr : &it->second;
    }
    static constexpr uint64_t kRetireSwaps = 2;

private:
    struct Retired {
        uint64_t free_at;
        uint32_t bytes;
        uint64_t handle;
    };
    void retire(const Slot& s) {
        retired_.push_back({s.last_swap + retire_swaps_, static_cast<uint32_t>(s.data.size()), s.handle});
        pool_live_ -= s.data.size();
    }
    // all = ignore the pool bound (an allocation failed): every slot unused for retire_swaps goes
    void end_frame_evict(bool all) {
        if (!all && pool_bytes() <= pool_max_) return;
        for (auto it = live_.begin(); it != live_.end() && (all || pool_bytes() > pool_max_);) {
            if (it->second.last_swap + retire_swaps_ <= swap_) {
                pool_live_ -= it->second.data.size();
                if (backing_ != nullptr)
                    backing_->free(it->second.handle, static_cast<uint32_t>(it->second.data.size()));
                ++stats_.evicted;
                it = live_.erase(it);
            } else {
                ++it;
            }
        }
    }
    std::unordered_map<uint64_t, Slot> live_;
    std::vector<Retired> retired_;
    uint64_t pool_live_{}, pool_max_{};
    Backing* backing_{};
    uint64_t retire_swaps_{kRetireSwaps};
    uint64_t swap_{};
    Stats stats_{};
};

// One range a draw binds: binding 1 + i of a stage.
struct UBind {
    uint32_t binding{};
    uint32_t size{};
    uint64_t gpu{};
    bool operator==(const UBind&) const = default;
};

// ---------------------------------------------------------------- verify: packed image vs slots
// The packed stage image (unidirect::assemble / gpu_uniforms layout): `reg_words` register words, then one vec4 per
// ref (4 zero words when there is none), then fetch_vectors vec4 per fetch block. slot_for(block) returns the
// slot bytes of a bound block or an empty span (unbound / address 0: the shared zero slot). Mismatching blocks are
// set in `bad_blocks` (bit = guest block id).
struct VerifyResult {
    uint32_t checked{}, bad{}, partial{}, oor{};
    uint32_t bad_blocks{};
    uint32_t first_bad_block{~0u}, first_bad_off{};  // guest block id, byte offset in the block
};
template <typename SlotFor>
VerifyResult verify_stage(std::span<const uint32_t> packed, size_t reg_words,
                          std::span<const Gx2UniformBlockState> blocks, std::span<const LatteUniformBlockRef> refs,
                          std::span<const uint32_t> fetch_blocks, bool oor_read, SlotFor&& slot_for) {
    VerifyResult r;
    const auto read_slot = [](std::span<const uint8_t> slot, uint32_t offset, uint8_t* out, uint32_t n) {
        for (uint32_t i = 0; i < n; ++i) out[i] = offset + i < slot.size() ? slot[offset + i] : 0;
    };
    const auto packed_bytes = std::as_bytes(packed);
    const auto at = [&](size_t word) { return reinterpret_cast<const uint8_t*>(packed_bytes.data()) + word * 4; };
    for (size_t i = 0; i < refs.size(); ++i) {
        const auto ref = refs[i];
        const size_t word = reg_words + i * 4;
        ++r.checked;
        if (word + 4 > packed.size()) {
            ++r.bad;
            r.bad_blocks |= 1u << (ref.block & 31);
            continue;
        }
        const bool bound = ref.block < blocks.size() && blocks[ref.block].valid && blocks[ref.block].address != 0;
        if (bound && oor_read && uint64_t{ref.vector} * 16 + 16 > floor16(blocks[ref.block].size)) {
            ++r.oor;  // NWIIU_UB_OOR_READ reads past the block: not a slot read, not compared
            continue;
        }
        uint8_t want[16]{};
        if (bound) read_slot(slot_for(ref.block), ref.vector * 16, want, 16);
        if (std::memcmp(at(word), want, 16) != 0) {
            if (r.bad == 0) r.first_bad_block = ref.block, r.first_bad_off = ref.vector * 16;
            ++r.bad;
            r.bad_blocks |= 1u << (ref.block & 31);
        }
    }
    const uint32_t fv = latte_fetch_block_vectors(fetch_blocks.size());
    const size_t fetch_base = reg_words + std::max<size_t>(1, refs.size()) * 4;
    for (size_t j = 0; j < fetch_blocks.size(); ++j) {
        const uint32_t block = fetch_blocks[j];
        const size_t word = fetch_base + j * size_t{fv} * 4;
        ++r.checked;
        if (word + size_t{fv} * 4 > packed.size()) {
            ++r.bad;
            r.bad_blocks |= 1u << (block & 31);
            continue;
        }
        const bool valid = block < blocks.size() && blocks[block].valid;
        const auto slot = valid && blocks[block].address != 0 ? slot_for(block) : std::span<const uint8_t>{};
        // packed: the first min(size/4, fv*4) words of the block, zero beyond; the slot holds whole vec4 only,
        // so the words of a partial trailing vector are counted, not compared.
        const uint32_t whole = valid ? std::min<uint32_t>(floor16(blocks[block].size), fv * 16) : 0;
        const uint32_t words = valid ? std::min<uint32_t>(blocks[block].size / 4, fv * 4) : 0;
        if (words * 4 > whole) ++r.partial;
        bool ok = true;
        uint8_t buf[256];
        for (uint32_t off = 0; off < fv * 16 && ok; off += sizeof buf) {
            const uint32_t n = std::min<uint32_t>(sizeof buf, fv * 16 - off);
            read_slot(slot, off, buf, n);
            for (uint32_t b = 0; b < n && ok; ++b) {
                const uint32_t o = off + b;
                if (o >= whole && o < words * 4) continue;  // partial vector words
                const uint8_t want = o < whole ? buf[b] : 0;
                if (at(word)[o] != want) {
                    ok = false;
                    if (r.bad == 0) r.first_bad_block = block, r.first_bad_off = o;
                }
            }
        }
        if (!ok) {
            ++r.bad;
            r.bad_blocks |= 1u << (block & 31);
        }
    }
    return r;
}

// ---------------------------------------------------------------- step 0b: capture-time keys (fableublk spec)
// What the guest thread captured for one block of this command: the generation the gen store served the whole
// block under (content_gen, read on the guest thread at capture) and the captured bytes. No render-time
// generation read, no epoch rule, no content hash.
// Guest thread (gen_add): one whole block range the gen store served for a command, with its capture-time
// generation. Carried in the ring slot beside the snapshot ranges.
struct CapturedRef {
    uint32_t address{}, size{}, gen{};
};
struct Captured {
    bool keyed{};
    uint64_t gen{};
    std::span<const uint8_t> bytes;  // [0, ublock_whole_bytes(size)) of the block, from the command's snapshot
};
struct StageCheck {
    VerifyResult v;
    uint32_t stale{};         // reused slots whose bytes differ from this command's capture (same generation)
    uint32_t stale_blocks{};  // bit = guest block id
    uint32_t stale_off{};     // first differing byte of the first stale block
    bool unkeyed{};           // a used block had no capture-time key: the draw stays on the packed path
    uint64_t unkeyed_gen{};
};
// One stage of a draw in verify mode. captured_for(block) -> Captured. For every block the stage uses: slot =
// mirror.use(address, size, gen); a reused slot is compared with this command's captured block over the whole
// block (stale = same generation, other bytes: a real generation miss), then refreshed. bad = packed vector != the
// captured block (the bytes the slot must hold), so a stale slot never hides or causes a bad.
template <typename CapturedFor>
StageCheck check_stage(Mirror& mirror, std::span<const uint32_t> packed, size_t reg_words,
                       std::span<const Gx2UniformBlockState> blocks, std::span<const LatteUniformBlockRef> refs,
                       std::span<const uint32_t> fetch, bool oor_read, CapturedFor&& captured_for) {
    StageCheck c;
    const StagePlan plan = plan_stage(refs, fetch);
    std::array<std::span<const uint8_t>, kGuestBlocks> cap{};
    for (uint32_t i = 0; i < plan.count; ++i) {
        const uint32_t b = plan.blocks[i];
        if (b >= blocks.size() || !blocks[b].valid || blocks[b].address == 0) continue;  // zero slot
        const Captured got = captured_for(b);
        const uint32_t n = std::min<uint32_t>(floor16(blocks[b].size), kMaxBindBytes);
        if (!got.keyed || got.bytes.size() < n) {
            c.unkeyed = true;
            return c;
        }
        cap[b] = got.bytes.first(n);
        bool fresh = false;
        const auto& slot = mirror.use(blocks[b].address, blocks[b].size, got.gen, 0,
                                      [&](uint8_t* d, uint32_t m) { std::memcpy(d, cap[b].data(), std::min<uint32_t>(m, n)); },
                                      &fresh);
        if (!fresh && n != 0 && std::memcmp(slot.data.data(), cap[b].data(), n) != 0) {
            if (c.stale == 0)
                for (uint32_t o = 0; o < n; ++o)
                    if (slot.data[o] != cap[b][o]) {
                        c.stale_off = o;
                        break;
                    }
            ++c.stale;
            c.stale_blocks |= 1u << b;
            mirror.refill(blocks[b].address, blocks[b].size,
                          [&](uint8_t* d, uint32_t m) { std::memcpy(d, cap[b].data(), std::min<uint32_t>(m, n)); });
        }
    }
    c.v = verify_stage(packed, reg_words, blocks, refs, fetch, oor_read,
                       [&](uint32_t b) { return b < cap.size() ? cap[b] : std::span<const uint8_t>{}; });
    return c;
}

// ---------------------------------------------------------------- census (step 0 counters)
struct Use {
    uint32_t address{}, size{};
    uint64_t key{};
};
struct DrawSample {
    uint64_t packed_bytes{};  // vertex + pixel image bytes assembled for this draw
    uint64_t fetch_bytes{};   // fbN bytes of both stages
    bool regs{};              // any uniform register words
    bool blocks{};            // any block ref or fetch block
    StagePlan vs, ps;
    std::span<const Use> uses;  // bound blocks this draw reads (both stages; duplicates allowed)
};

class Census {
public:
    static constexpr uint32_t kSizeBuckets = 5;  // <=256, <=1K, <=4K, <=16K, bigger
    explicit Census(uint32_t window = 300) : window_(window) {}

    void draw(const DrawSample& d) {
        ++w_.draws;
        w_.packed_bytes += d.packed_bytes;
        w_.fetch_bytes += d.fetch_bytes;
        if (d.regs) ++w_.reg_draws;
        if (d.blocks) ++w_.block_draws;
        w_.max_blocks = std::max({w_.max_blocks, d.vs.count, d.ps.count});
        if (!d.vs.fits || !d.ps.fits) ++w_.fallback;
        for (const auto& u : d.uses) {
            ++w_.binds;
            const uint64_t id = uint64_t{u.address} << 32 | u.size;
            if (!frame_seen_.insert(id ^ (u.key * 0x9E3779B97F4A7C15ull)).second) continue;
            ++w_.distinct;
            w_.distinct_bytes += u.size;
            if ((u.address & 0xFFu) != 0) ++w_.unaligned;
            ++w_.size_hist[u.size <= 256 ? 0 : u.size <= 1024 ? 1 : u.size <= 4096 ? 2 : u.size <= 16384 ? 3 : 4];
            const auto it = last_key_.find(id);
            if (it != last_key_.end() && it->second == u.key) {
                ++w_.reuse;
            } else {
                ++w_.fresh;
                w_.fresh_bytes += u.size;
                if (it == last_key_.end()) {
                    if (last_key_.size() >= kMaxTracked) last_key_.clear();
                    last_key_.emplace(id, u.key);
                } else {
                    it->second = u.key;
                }
            }
        }
    }
    void add_assemble_ns(uint64_t ns) { w_.assemble_ns += ns; }
    void add_unkeyed() { ++w_.unkeyed; }
    // =1: a draw on the bound variant (binds = ranges bound, zero = unbound blocks on the zero slot), a draw that
    // reads blocks but kept the packed variant, a slot that found no GPU memory
    void add_bound_draw(uint32_t binds, uint32_t zero) {
        ++w_.bound_draws;
        w_.bind_ranges += binds;
        w_.zero_binds += zero;
    }
    void add_packed_draw() { ++w_.packed_draws; }
    void add_fail() { ++w_.fail; }
    void add_verify(const VerifyResult& r, uint32_t stale) {
        w_.checked += r.checked;
        bad_ += r.bad;
        w_.partial += r.partial;
        w_.oor += r.oor;
        stale_ += stale;
    }
    bool reports_next() const { return frames_ + 1 >= window_; }  // the next end_frame returns the line
    uint64_t bad() const { return bad_; }
    uint64_t fail() const { return fail_; }
    uint64_t stale() const { return stale_; }

    // Per swap. Returns the line when the window is full (push counters are read and reset then).
    std::string end_frame(unsigned long long swap, Mode mode, const char* key_kind, const Mirror* mirror,
                          const Mirror::Stats* ms = nullptr) {
        frame_seen_.clear();
        if (++frames_ < window_) return {};
        auto& pc = push_counters();
        const double pushes = static_cast<double>(pc.pushes.exchange(0));
        const double push_bytes = static_cast<double>(pc.bytes.exchange(0));
        const double push_ns = static_cast<double>(pc.ns.exchange(0));
        const double f = frames_;
        const double pushed = push_bytes > 0 ? push_bytes : static_cast<double>(w_.packed_bytes);
        const double fresh_pct = pushed > 0 ? 100.0 * static_cast<double>(w_.fresh_bytes) / pushed : 0.0;
        const double asm_ms = w_.assemble_ns / f / 1e6, push_ms = push_ns / f / 1e6;
        const bool go_fresh = fresh_pct <= 15.0, go_path = asm_ms + push_ms >= 8.0;
        char b[1400];
        int n = std::snprintf(
            b, sizeof b,
            "ublock: swap=%llu mode=%s key=%s draws/f=%.1f reg_draws/f=%.1f block_draws/f=%.1f binds/f=%.1f "
            "distinct/f=%.1f distinct_kb/f=%.1f reuse/f=%.1f fresh/f=%.1f fresh_kb/f=%.1f pushes/f=%.1f "
            "push_kb/f=%.1f packed_kb/f=%.1f fresh_pct=%.1f fb_kb/draw=%.2f max_blocks=%u packed_fallback/f=%.1f "
            "unaligned/f=%.1f size(256,1k,4k,16k,big)/f=%.1f,%.1f,%.1f,%.1f,%.1f asm_ms/f=%.3f push_ms/f=%.3f "
            "path_ms/f=%.3f go=%s(fresh<=15%%:%c path>=8ms:%c)",
            swap, mode_name(mode), key_kind, w_.draws / f, w_.reg_draws / f, w_.block_draws / f, w_.binds / f,
            w_.distinct / f, w_.distinct_bytes / f / 1024.0, w_.reuse / f, w_.fresh / f,
            w_.fresh_bytes / f / 1024.0, pushes / f, push_bytes / f / 1024.0, w_.packed_bytes / f / 1024.0,
            fresh_pct, w_.draws ? w_.fetch_bytes / 1024.0 / w_.draws : 0.0, w_.max_blocks, w_.fallback / f,
            w_.unaligned / f, w_.size_hist[0] / f, w_.size_hist[1] / f, w_.size_hist[2] / f, w_.size_hist[3] / f,
            w_.size_hist[4] / f, asm_ms, push_ms, asm_ms + push_ms, go_fresh && go_path ? "Y" : "N",
            go_fresh ? 'Y' : 'N', go_path ? 'Y' : 'N');
        if (mode == Mode::On && mirror != nullptr && n > 0 && static_cast<size_t>(n) < sizeof b) {
            std::snprintf(b + n, sizeof b - n,
                          " | bind bound_draws/f=%.1f packed_draws/f=%.1f ranges/f=%.1f zero/f=%.1f slot_fresh/f=%.1f "
                          "slot_reuse/f=%.1f fresh_kb/f=%.1f unkeyed/f=%.1f slots=%zu retired=%zu pool_kb=%.1f freed/f=%.1f "
                          "evicted/f=%.1f fail=%llu checked/f=%.1f stale=%llu bad=%llu",
                          w_.bound_draws / f, w_.packed_draws / f, w_.bind_ranges / f, w_.zero_binds / f,
                          ms ? ms->fresh / f : 0.0, ms ? ms->reuse / f : 0.0, ms ? ms->fresh_bytes / f / 1024.0 : 0.0,
                          w_.unkeyed / f, mirror->slots(), mirror->retired(), mirror->pool_bytes() / 1024.0,
                          ms ? ms->freed / f : 0.0, ms ? ms->evicted / f : 0.0,
                          static_cast<unsigned long long>(fail_ += w_.fail + (ms ? ms->fail : 0)), w_.checked / f,
                          static_cast<unsigned long long>(stale_), static_cast<unsigned long long>(bad_));
        } else if (mirror != nullptr && n > 0 && static_cast<size_t>(n) < sizeof b) {
            std::snprintf(b + n, sizeof b - n,
                          " | verify checked/f=%.1f unkeyed/f=%.1f slot_fresh/f=%.1f slot_reuse/f=%.1f zero_slot=1 partial/f=%.1f "
                          "oor/f=%.1f slots=%zu retired=%zu pool_kb=%.1f freed/f=%.1f evicted/f=%.1f stale=%llu bad=%llu",
                          w_.checked / f, w_.unkeyed / f, ms ? ms->fresh / f : 0.0, ms ? ms->reuse / f : 0.0, w_.partial / f,
                          w_.oor / f, mirror->slots(), mirror->retired(), mirror->pool_bytes() / 1024.0,
                          ms ? ms->freed / f : 0.0, ms ? ms->evicted / f : 0.0,
                          static_cast<unsigned long long>(stale_), static_cast<unsigned long long>(bad_));
        }
        frames_ = 0;
        w_ = {};
        return b;
    }

private:
    static constexpr size_t kMaxTracked = 1u << 16;
    struct Window {
        uint64_t draws{}, reg_draws{}, block_draws{}, binds{}, distinct{}, distinct_bytes{}, reuse{}, fresh{},
            fresh_bytes{}, packed_bytes{}, fetch_bytes{}, fallback{}, unaligned{}, assemble_ns{}, checked{},
            partial{}, oor{}, unkeyed{}, bound_draws{}, packed_draws{}, bind_ranges{}, zero_binds{}, fail{};
        std::array<uint64_t, kSizeBuckets> size_hist{};
        uint32_t max_blocks{};
    } w_;
    uint32_t window_, frames_{};
    uint64_t bad_{}, stale_{}, fail_{};
    std::unordered_map<uint64_t, uint64_t> last_key_;
    std::unordered_set<uint64_t> frame_seen_;
};

// The bytes of [address, address + n) as the packed image reads them (gpu_uniforms / unidirect upload): a range
// captured whole is copied; otherwise word by word through read32 (the big-endian word as a host value, swapped
// back to guest byte order), which serves each word from the command's snapshot when it holds that word and from
// live memory only when it does not. A bulk read_bytes of a partly captured range is NOT equivalent: the render
// thread's RenderMemory::read_bytes reads the whole range live unless the snapshot holds all of it, and the
// snapshot plan (snap_plan.h make_draw_use) captures only the referenced vector runs of a block, never the whole
// block (nxublock verify on b1 best28: 2.5 M bad vectors from exactly that).
template <typename CapturedSpan, typename Read32>
void read_block_like_packed(uint32_t address, uint32_t n, uint8_t* out, CapturedSpan&& captured_span,
                            Read32&& read32) {
    if (const uint8_t* p = captured_span(address, n)) {
        std::memcpy(out, p, n);
        return;
    }
    for (uint32_t i = 0; i + 4 <= n; i += 4) {
        const uint32_t v = read32(address + i);  // big-endian word as a host value
        out[i] = static_cast<uint8_t>(v >> 24);
        out[i + 1] = static_cast<uint8_t>(v >> 16);
        out[i + 2] = static_cast<uint8_t>(v >> 8);
        out[i + 3] = static_cast<uint8_t>(v);
    }
    for (uint32_t i = n & ~3u; i < n; ++i) out[i] = 0;  // never: slots copy whole vec4
}

// 64-bit FNV-1a of a block's bytes: the key when no write-generation map runs.
inline uint64_t content_key(const uint8_t* p, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

}  // namespace nwii::runtime::ublock
