#pragma once
// nxdelta1 (nxslow fable28-delta1, commit "state copy of dirty groups") NWIIU_NX_DRAW_DELTA_STATE=1|verify
// (default off, needs NWIIU_RENDER_THREAD=1). Today every queued command copies the whole Gx2State (12.9 KB) into
// its ring slot on the guest thread (`command.state = state`); with a 1024-slot ring the slot is cold, so each copy
// is ~200 cache-line misses on the main thread (hw54: memmove 3.6 % of main, 6.4 MB/f).
// With the word on the slot's state is not written. The guest keeps one shadow (the bytes of the last command it
// queued); each new command is compared with it in 64-byte chunks, and only the chunks that differ go into the slot
// (a chunk bit mask + the chunk bytes, a small per-slot buffer that keeps its capacity). The render thread keeps the
// matching shadow (a real Gx2State), applies each command's chunks in ticket order and executes the command on it.
// The two shadows see the same chunk stream in the same order, so the render shadow holds the bytes of the queued
// state. The encoding is at byte level, so it needs no member list and no reset rules (surface ops, swaps,
// invalidates and epoch bumps change nothing), except for three members that are not plain bytes ("holes", never
// read or written by the codec):
//   - display_lists (RecorderSlots): another core's recorders, written without a lock; a state copy must not read
//     them and copy-assign is a no-op, so a slot / the render shadow keeps its value-initialised recorders.
//   - vertex_bindings / pixel_bindings (Gx2TextureBindings, a copy-on-write shared_ptr): the slot keeps a reference
//     as today (so the guest copies the table before its next edit instead of editing the one the render thread
//     reads), and the render thread assigns it to its shadow.
// Gx2UniformBanks has a custom operator= (compact copy) but is plain bytes beyond its ends (always zero), so a byte
// copy gives the same value.
//   1:      as above.
//   verify: the guest also writes the full copy as today; the render thread applies the chunks and compares its
//           shadow with the full copy (operator==, `bad=`, first 16 logged as `dstate-mismatch`), then executes the
//           full copy (pictures = word off by construction).
// Refused (word off, boot line says why): readers that look at queued slots ahead of the consumer
// (NWIIU_NX_RESOLVE_AHEAD=1|verify helper, NWIIU_SO_HOIST): they would read a slot without a state.
// Test-only fault NWIIU_NX_DRAW_DELTA_STATE_FAULT=dropchunk: the encoder drops every 7th dirty chunk (must be caught).
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <memory>
#include <stdexcept>
#include <utility>
#include <vector>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace nwii::runtime::dstate {

enum class Mode : uint8_t { off, on, verify };

inline Mode parse(const char* v) {
    if (v == nullptr || v[0] == '\0') return Mode::off;
    if (std::strcmp(v, "1") == 0 || std::strcmp(v, "on") == 0) return Mode::on;
    if (std::strcmp(v, "verify") == 0) return Mode::verify;
    return Mode::off;
}
inline const char* mode_name(Mode m) { return m == Mode::on ? "1" : m == Mode::verify ? "verify" : "off"; }
inline bool parse_fault(const char* v) { return v != nullptr && std::strcmp(v, "dropchunk") == 0; }

inline constexpr size_t kChunk = 64;

struct Hole {
    size_t off, len;
};

// Chunk layout of an N-byte object with holes: per chunk the byte segments the codec copies.
template <size_t N> class Plan {
public:
    static constexpr size_t kChunks = (N + kChunk - 1) / kChunk;
    static constexpr size_t kWords = (kChunks + 63) / 64;
    static constexpr size_t kMaxSegs = 4;
    using Mask = std::array<uint64_t, kWords>;
    struct Seg {
        uint16_t off, len;  // within the object
    };
    explicit Plan(std::initializer_list<Hole> holes) {
        std::array<bool, N> hole{};
        for (const auto& h : holes) {
            if (h.off + h.len > N) throw std::invalid_argument("dstate hole out of range");
            for (size_t i = 0; i < h.len; ++i) hole[h.off + i] = true;
        }
        for (size_t c = 0; c < kChunks; ++c) {
            const size_t begin = c * kChunk, end = std::min(N, begin + kChunk);
            size_t at = begin;
            nseg_[c] = 0;
            bytes_[c] = 0;
            while (at < end) {
                while (at < end && hole[at]) ++at;
                const size_t s = at;
                while (at < end && !hole[at]) ++at;
                if (at > s) {
                    if (nseg_[c] == kMaxSegs) throw std::invalid_argument("dstate chunk split too often");
                    segs_[c][nseg_[c]++] = {static_cast<uint16_t>(s), static_cast<uint16_t>(at - s)};
                    bytes_[c] = static_cast<uint16_t>(bytes_[c] + (at - s));
                }
            }
            whole_[c] = nseg_[c] == 1 && bytes_[c] == kChunk;
            copied_ += bytes_[c];
        }
        // pmcsmain: the dirty scan (diff_mask) walks runs of whole chunks, then the split ones
        for (size_t c = 0; c < kChunks;) {
            if (whole_[c]) {
                const size_t first = c;
                while (c < kChunks && whole_[c]) ++c;
                runs_.push_back({static_cast<uint16_t>(first), static_cast<uint16_t>(c - first)});
            } else {
                if (bytes_[c] != 0) split_.push_back(static_cast<uint16_t>(c));
                ++c;
            }
        }
    }
    struct Run {
        uint16_t first, count;  // chunks [first, first + count) are all whole
    };
    const std::vector<Run>& runs() const { return runs_; }
    const std::vector<uint16_t>& split() const { return split_; }
    size_t segs(size_t c) const { return nseg_[c]; }
    const Seg& seg(size_t c, size_t i) const { return segs_[c][i]; }
    size_t bytes(size_t c) const { return bytes_[c]; }
    bool whole(size_t c) const { return whole_[c]; }
    size_t copied_bytes() const { return copied_; }  // bytes outside the holes

private:
    std::array<std::array<Seg, kMaxSegs>, kChunks> segs_{};
    std::array<uint8_t, kChunks> nseg_{};
    std::array<uint16_t, kChunks> bytes_{};
    std::array<bool, kChunks> whole_{};
    size_t copied_{};
    std::vector<Run> runs_;
    std::vector<uint16_t> split_;
};

// One command's delta, stored in its ring slot. `bytes` keeps its capacity across uses of the slot.
template <size_t N> struct Delta {
    typename Plan<N>::Mask mask{};
    uint32_t len{};  // bytes used in `bytes`
    std::vector<uint8_t> bytes;
};

inline bool chunk_equal64(const uint8_t* a, const uint8_t* b) {
    uint64_t x[8], y[8];
    std::memcpy(x, a, kChunk);
    std::memcpy(y, b, kChunk);
    uint64_t d = 0;
    for (int i = 0; i < 8; ++i) d |= x[i] ^ y[i];
    return d == 0;
}

template <size_t N> inline bool chunk_equal(const Plan<N>& p, size_t c, const uint8_t* a, const uint8_t* b) {
    if (p.whole(c)) return chunk_equal64(a + c * kChunk, b + c * kChunk);
    for (size_t i = 0; i < p.segs(c); ++i) {
        const auto& s = p.seg(c, i);
        if (std::memcmp(a + s.off, b + s.off, s.len) != 0) return false;
    }
    return true;
}

// Bytes outside the holes equal.
template <size_t N> inline bool equal(const Plan<N>& p, const uint8_t* a, const uint8_t* b) {
    for (size_t c = 0; c < Plan<N>::kChunks; ++c)
        if (!chunk_equal(p, c, a, b)) return false;
    return true;
}

// pmcsmain (hw min36: chunk_equal 5.1 % + Encoder 1.2 % of the Color Splash main thread, 605 cmds/f x 201
// chunks): the encoder's dirty scan in one pass. Whole-chunk runs are compared 64 bytes at a time without a
// branch per chunk (NEON on AArch64) with the next lines prefetched; split chunks compare their segments.
// Bit c of `out` = chunk c differs outside the holes (exactly !chunk_equal for chunks with bytes).
inline uint64_t chunk_differs64(const uint8_t* a, const uint8_t* b) {
#if defined(__aarch64__)
    const uint8x16_t x0 = veorq_u8(vld1q_u8(a), vld1q_u8(b));
    const uint8x16_t x1 = veorq_u8(vld1q_u8(a + 16), vld1q_u8(b + 16));
    const uint8x16_t x2 = veorq_u8(vld1q_u8(a + 32), vld1q_u8(b + 32));
    const uint8x16_t x3 = veorq_u8(vld1q_u8(a + 48), vld1q_u8(b + 48));
    const uint8x16_t o = vorrq_u8(vorrq_u8(x0, x1), vorrq_u8(x2, x3));
    return vmaxvq_u32(vreinterpretq_u32_u8(o)) != 0;
#else
    return chunk_equal64(a, b) ? 0 : 1;
#endif
}

template <size_t N>
inline void diff_mask(const Plan<N>& p, const uint8_t* a, const uint8_t* b, typename Plan<N>::Mask& out) {
    out = {};
    for (const auto& r : p.runs()) {
        const size_t end = size_t{r.first} + r.count;
        for (size_t c = r.first; c < end; ++c) {
            const uint8_t* x = a + c * kChunk;
            const uint8_t* y = b + c * kChunk;
            __builtin_prefetch(x + 16 * kChunk);  // ~1 KB ahead: an L2 / DRAM miss per line on the A57
            __builtin_prefetch(y + 16 * kChunk);
            out[c / 64] |= chunk_differs64(x, y) << (c % 64);
        }
    }
    for (const uint16_t c : p.split())
        if (!chunk_equal(p, c, a, b)) out[c / 64] |= uint64_t{1} << (c % 64);
}

struct EncodeStats {
    uint64_t cmds{}, chunks{}, bytes{}, full{};
};

// Guest side. `shadow` holds the bytes of the last encoded object; the first command sends every chunk.
template <size_t N> class Encoder {
public:
    explicit Encoder(const Plan<N>& plan) : plan_(plan) {}
    // Encodes `cur` against the shadow into `out` and moves the shadow to `cur` (hole bytes are neither read nor
    // written). drop_fault: test-only, drops every 7th dirty chunk from the delta (the shadow still moves).
    void encode(const uint8_t* cur, Delta<N>& out, bool drop_fault = false) {
        uint32_t len = 0;
        const bool all = !valid_;
        typename Plan<N>::Mask dirty;
        if (all) {
            dirty = {};
            for (size_t c = 0; c < Plan<N>::kChunks; ++c)
                if (plan_.bytes(c) != 0) dirty[c / 64] |= uint64_t{1} << (c % 64);
        } else {
            diff_mask(plan_, cur, shadow_, dirty);
        }
        out.mask = {};
        for (size_t w = 0; w < Plan<N>::kWords; ++w) {
            for (uint64_t bits = dirty[w]; bits != 0; bits &= bits - 1) {
                const size_t c = w * 64 + static_cast<size_t>(__builtin_ctzll(bits));
                const size_t n = plan_.bytes(c);
                if (drop_fault && ++fault_n_ % 7 == 0) {
                    copy_chunk(c, cur, shadow_);
                    continue;
                }
                if (out.bytes.size() < len + n)
                    out.bytes.resize(std::max<size_t>(out.bytes.size() * 2, len + kChunk * 8));
                uint8_t* to = out.bytes.data() + len;
                if (plan_.whole(c)) {
                    std::memcpy(shadow_ + c * kChunk, cur + c * kChunk, kChunk);
                    std::memcpy(to, cur + c * kChunk, kChunk);
                } else {
                    for (size_t i = 0; i < plan_.segs(c); ++i) {
                        const auto& s = plan_.seg(c, i);
                        std::memcpy(shadow_ + s.off, cur + s.off, s.len);
                        std::memcpy(to, cur + s.off, s.len);
                        to += s.len;
                    }
                }
                len += static_cast<uint32_t>(n);
                out.mask[c / 64] |= uint64_t{1} << (c % 64);
                ++stats_.chunks;
            }
        }
        out.len = len;
        valid_ = true;
        ++stats_.cmds;
        stats_.bytes += len;
        stats_.full += all;
    }
    EncodeStats take() { return std::exchange(stats_, {}); }
    const uint8_t* shadow() const { return shadow_; }

private:
    void copy_chunk(size_t c, const uint8_t* from, uint8_t* to) const {
        for (size_t i = 0; i < plan_.segs(c); ++i) {
            const auto& s = plan_.seg(c, i);
            std::memcpy(to + s.off, from + s.off, s.len);
        }
    }
    const Plan<N>& plan_;
    alignas(64) uint8_t shadow_[N]{};
    bool valid_{};
    uint64_t fault_n_{};
    EncodeStats stats_{};
};

// Render side: applies one delta to `dst` (the render shadow), in ticket order. Hole bytes are not written.
template <size_t N> inline void apply(const Plan<N>& p, uint8_t* dst, const Delta<N>& d) {
    const uint8_t* src = d.bytes.data();
    for (size_t w = 0; w < Plan<N>::kWords; ++w) {
        uint64_t bits = d.mask[w];
        while (bits != 0) {
            const size_t c = w * 64 + static_cast<size_t>(__builtin_ctzll(bits));
            bits &= bits - 1;
            if (p.whole(c)) {
                std::memcpy(dst + c * kChunk, src, kChunk);
                src += kChunk;
                continue;
            }
            for (size_t i = 0; i < p.segs(c); ++i) {
                const auto& s = p.seg(c, i);
                std::memcpy(dst + s.off, src, s.len);
                src += s.len;
            }
        }
    }
}

// Counter line, every 300 swaps (guest thread, at the swap command):
// `dstate: swap= mode= cmds/f= chunks/f= kb/f= saved_kb/f= sent%= full= checked= bad=`
inline int format(char* out, size_t cap, uint64_t swap, Mode mode, const EncodeStats& s, double frames,
                  size_t object_bytes, uint64_t checked, uint64_t bad) {
    const double f = frames > 0 ? frames : 1.0;
    const double whole = static_cast<double>(s.cmds) * static_cast<double>(object_bytes);
    return std::snprintf(out, cap,
                         "dstate: swap=%llu mode=%s cmds/f=%.1f chunks/f=%.1f kb/f=%.1f saved_kb/f=%.1f sent%%=%.1f "
                         "full=%llu checked=%llu bad=%llu",
                         static_cast<unsigned long long>(swap), mode_name(mode), s.cmds / f, s.chunks / f,
                         s.bytes / 1024.0 / f, (whole - static_cast<double>(s.bytes)) / 1024.0 / f,
                         whole > 0 ? 100.0 * static_cast<double>(s.bytes) / whole : 0.0,
                         static_cast<unsigned long long>(s.full), static_cast<unsigned long long>(checked),
                         static_cast<unsigned long long>(bad));
}

}  // namespace nwii::runtime::dstate

// ---- Gx2State binding (renderer + tests) ----
#include "runtime/gx2_runtime.h"

namespace nwii::runtime::dstate {

using StatePlan = Plan<sizeof(Gx2State)>;
using StateDelta = Delta<sizeof(Gx2State)>;
using StateEncoder = Encoder<sizeof(Gx2State)>;

inline const StatePlan& state_plan() {
    static const StatePlan plan = [] {
        const auto s = std::make_unique<Gx2State>();
        const auto off = [&](const void* m) {
            return static_cast<size_t>(static_cast<const char*>(m) - reinterpret_cast<const char*>(s.get()));
        };
        return StatePlan({{off(&s->display_lists), sizeof s->display_lists},
                          {off(&s->vertex_bindings), sizeof s->vertex_bindings},
                          {off(&s->pixel_bindings), sizeof s->pixel_bindings}});
    }();
    return plan;
}

// The slot's part of a command that is not bytes: references to the bound descriptor-copy tables.
struct StateRefs {
    Gx2TextureBindings vertex_bindings, pixel_bindings;
    void take(const Gx2State& s) {
        vertex_bindings = s.vertex_bindings;
        pixel_bindings = s.pixel_bindings;
    }
};

inline void encode_state(StateEncoder& enc, const Gx2State& s, StateDelta& d, StateRefs& refs, bool fault = false) {
    enc.encode(reinterpret_cast<const uint8_t*>(&s), d, fault);
    refs.take(s);
}

// Render thread, in ticket order: the shadow becomes the queued state.
inline void apply_state(Gx2State& shadow, const StateDelta& d, const StateRefs& refs) {
    apply(state_plan(), reinterpret_cast<uint8_t*>(&shadow), d);
    shadow.vertex_bindings = refs.vertex_bindings;
    shadow.pixel_bindings = refs.pixel_bindings;
}

}  // namespace nwii::runtime::dstate
