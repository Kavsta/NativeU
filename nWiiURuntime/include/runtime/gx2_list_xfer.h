// nxdlxfer: NWIIU_NX_DL_XFER=1|verify, the list transfer memo (nxslow "fableRBR" lever A, v1). Pure part: the
// byte layout of the bind state it predicts, the second-pass perturbation, the patch build and the patch apply.
//
// A leaf display list (only own-tier setters, uniform registers and draws) changes the GX2 bind state the same way
// every time its recording is replayed with the same payload bytes, as long as its setters write constants (not
// values derived from the state they find). The memo stores those writes as byte runs ("patches") per point:
// before each command that still runs (uniform registers, draws) and at the exit. A replay that takes the memo
// runs only those commands through their real handlers and applies the patches instead of the setters, so the
// queued commands, events, tickets and the state each draw sees are the same as the walk's.
//
// Entry independence is proven per recording, not assumed: the build runs the setters a second time from a state
// whose every predicted bit (and last_draw / draw_count) is flipped. Per bit, at each point:
//   pass 1 == pass 2                         -> written, with that constant;
//   pass 1 == entry 1 and pass 2 == entry 2  -> not written;
//   otherwise                                -> the result depends on the entry: no memo for this recording.
// Every predicted bit differs between the two entries (bool bytes 0 <-> 1, other bytes ^ 0xFF; bits 1-7 of a bool
// are not flipped and must stay as found), so a write that copies or combines entry bits cannot pass as a constant.
// Bits, not bytes: GX2SetBlendControl ORs one bit per target into cb_blend_set; that bit is a constant write, the
// other bits of the byte are untouched.
#pragma once
#include "runtime/gx2_runtime.h"
#include "runtime/gx2_state_regions.h"

#include <atomic>
#include <cstdint>
#include <cstring>
#include <memory>
#include <type_traits>
#include <vector>

namespace nwii::runtime::listxfer {

// A run of state bytes that belong to real fields (padding is never part of a span).
struct Span {
    uint32_t off;  // from &Gx2State
    uint32_t len;
};

struct Layout {
    std::vector<Span> spans;        // the predicted bytes: W without last_draw and the two texture bindings
    std::vector<uint32_t> bools;    // image offsets of bool bytes (perturbed by ^1, not ^0xFF)
    std::vector<uint8_t> flipped;   // per image byte: the bits perturb() flips (0xFF, bools 0x01)
    std::vector<Span> extra;        // perturbed too, never predicted: last_draw, draw_count
    std::vector<uint32_t> extra_bools;
    uint32_t bytes{};               // image size (sum of span lengths)
    uint32_t extra_bytes{};
};

namespace detail {
struct Leaves {
    const uint8_t* base;
    std::vector<Span>& spans;
    std::vector<uint32_t>& bools;
    uint32_t& at;  // image offset
    void add(const void* p, size_t n, bool boolean) {
        const auto off = static_cast<uint32_t>(static_cast<const uint8_t*>(p) - base);
        if (boolean) bools.push_back(at);
        if (!spans.empty() && spans.back().off + spans.back().len == off) spans.back().len += static_cast<uint32_t>(n);
        else spans.push_back({off, static_cast<uint32_t>(n)});
        at += static_cast<uint32_t>(n);
    }
};
template <class T>
    requires std::is_arithmetic_v<T> || std::is_enum_v<T>
void leaves(Leaves& l, const T& v) { l.add(&v, sizeof v, std::is_same_v<T, bool>); }
template <class T, size_t N>
void leaves(Leaves& l, const std::array<T, N>& v) {
    if constexpr (std::is_arithmetic_v<T> && !std::is_same_v<T, bool>) l.add(v.data(), sizeof(T) * N, false);
    else for (const T& e : v) leaves(l, e);
}
template <size_t N>
void leaves(Leaves& l, const Gx2ScalarState<N>& v) {
    const auto& [valid, args] = v;
    leaves(l, valid), leaves(l, args);
}
inline void leaves(Leaves& l, const Gx2UniformBlockState& v) {
    const auto& [valid, address, size] = v;
    leaves(l, valid), leaves(l, address), leaves(l, size);
}
inline void leaves(Leaves& l, const Gx2AttribBufferState& v) {
    const auto& [valid, address, size, stride] = v;
    leaves(l, valid), leaves(l, address), leaves(l, size), leaves(l, stride);
}
inline void leaves(Leaves& l, const Gx2ScanBufferState& v) {
    const auto& [valid, address, size, mode, format, buffering, width, height, pitch] = v;
    leaves(l, valid), leaves(l, address), leaves(l, size), leaves(l, mode), leaves(l, format);
    leaves(l, buffering), leaves(l, width), leaves(l, height), leaves(l, pitch);
}
inline void leaves(Leaves& l, const Gx2DrawState& v) {
    const auto& [valid, indexed, mode, count, index_type, indices, offset, instances, base_instance] = v;
    leaves(l, valid), leaves(l, indexed), leaves(l, mode), leaves(l, count), leaves(l, index_type);
    leaves(l, indices), leaves(l, offset), leaves(l, instances), leaves(l, base_instance);
}
// The texture bindings are copy-on-write tables (not byte-patchable); a list whose setters change them gets no
// memo (the second pass compares them).
inline void leaves(Leaves&, const Gx2TextureBindings&) {}
}  // namespace detail

inline Layout make_layout() {
    Layout out;
    static const Gx2State probe{};
    const auto* base = reinterpret_cast<const uint8_t*>(&probe);
    {
        detail::Leaves l{base, out.spans, out.bools, out.bytes};
#define NWII_LEAF(name) detail::leaves(l, probe.name);
        NWII_GX2_STATE_W(NWII_LEAF)
#undef NWII_LEAF
    }
    {
        detail::Leaves l{base, out.extra, out.extra_bools, out.extra_bytes};
        detail::leaves(l, probe.last_draw);
        detail::leaves(l, probe.draw_count);
    }
    out.flipped.assign(out.bytes, 0xFF);
    for (const uint32_t at : out.bools) out.flipped[at] = 0x01;
    return out;
}
inline const Layout& layout() {
    static const Layout l = make_layout();
    return l;
}

inline const uint8_t* bytes_of(const Gx2State& s) { return reinterpret_cast<const uint8_t*>(&s); }
inline uint8_t* bytes_of(Gx2State& s) { return reinterpret_cast<uint8_t*>(&s); }

// Image <-> state, over a span list.
inline void capture(const std::vector<Span>& spans, const uint8_t* state, uint8_t* image) {
    for (const auto& s : spans) {
        std::memcpy(image, state + s.off, s.len);
        image += s.len;
    }
}
inline void restore(const std::vector<Span>& spans, uint8_t* state, const uint8_t* image) {
    for (const auto& s : spans) {
        std::memcpy(state + s.off, image, s.len);
        image += s.len;
    }
}
inline void capture(const Gx2State& s, std::vector<uint8_t>& image) {
    image.resize(layout().bytes);
    capture(layout().spans, bytes_of(s), image.data());
}
// Copies the predicted bytes of `from` into `to` (raw field bytes; the members are trivially copyable).
inline void copy_predicted(Gx2State& to, const Gx2State& from) {
    for (const auto& s : layout().spans) std::memcpy(bytes_of(to) + s.off, bytes_of(from) + s.off, s.len);
}
inline bool equal_predicted(const Gx2State& a, const Gx2State& b) {
    for (const auto& s : layout().spans)
        if (std::memcmp(bytes_of(a) + s.off, bytes_of(b) + s.off, s.len) != 0) return false;
    return true;
}
// First differing state offset of the predicted bytes (or ~0u).
inline uint32_t first_difference(const uint8_t* a, const uint8_t* b) {
    for (const auto& s : layout().spans)
        for (uint32_t i = 0; i < s.len; ++i)
            if (a[s.off + i] != b[s.off + i]) return s.off + i;
    return ~0u;
}

namespace detail {
inline void flip(const std::vector<Span>& spans, const std::vector<uint32_t>& bools, uint32_t bytes, uint8_t* state) {
    std::vector<uint8_t> image(bytes);
    capture(spans, state, image.data());
    std::vector<uint8_t> orig = image;
    for (auto& b : image) b ^= 0xFF;
    for (const uint32_t at : bools) image[at] = orig[at] ^ 1;  // bool stays 0/1
    restore(spans, state, image.data());
}
}  // namespace detail

// Every predicted byte, last_draw and draw_count of `s` changed (see the file comment).
inline void perturb(Gx2State& s) {
    const auto& l = layout();
    detail::flip(l.spans, l.bools, l.bytes, bytes_of(s));
    detail::flip(l.extra, l.extra_bools, l.extra_bytes, bytes_of(s));
}

// The memo of one recording. Points: one per step (before that command runs) + the exit.
struct Memo {
    struct Run {
        uint32_t off;  // state offset
        uint32_t len;
        uint32_t at;   // bytes in blob / mask
        bool full;     // every bit of the run is written (memcpy)
    };
    struct Step {
        uint32_t index;        // command index in the recording
        uint32_t data_offset;  // payload offset in the replay block, ~0u = none
        uint32_t runs_end;     // runs [previous step's runs_end, runs_end) are applied before this command
    };
    std::vector<uint8_t> blob;  // written bit values (0 outside the mask)
    std::vector<uint8_t> mask;  // written bits
    std::vector<Run> runs;
    std::vector<Step> steps;
    uint32_t exit_runs_end{};
    std::vector<uint32_t> stack;  // the stack-argument scratch words as the walk leaves them
    size_t ncmds{};               // commands in the recording (belt and braces next to the entry's lifetime)
    uint32_t block{};             // replay block the payload addresses point into
    uint32_t data_cmds{};         // dlmemo counters the walk would have added
    uint64_t data_bytes{};
    std::shared_ptr<std::atomic<int64_t>> account;  // memory of all live memos
    int64_t charged{};
    Memo() = default;
    Memo(const Memo&) = delete;
    Memo& operator=(const Memo&) = delete;
    ~Memo() {
        if (account) account->fetch_sub(charged, std::memory_order_relaxed);
    }
    size_t bytes() const {
        return sizeof(Memo) + blob.capacity() + mask.capacity() + runs.capacity() * sizeof(Run) +
               steps.capacity() * sizeof(Step) +
               stack.capacity() * sizeof(uint32_t);
    }
    void charge(std::shared_ptr<std::atomic<int64_t>> to) {
        account = std::move(to);
        charged = static_cast<int64_t>(bytes());
        account->fetch_add(charged, std::memory_order_relaxed);
    }
};

inline void apply(const Memo& m, uint32_t begin, uint32_t end, uint8_t* state) {
    for (uint32_t i = begin; i < end; ++i) {
        const auto& r = m.runs[i];
        uint8_t* to = state + r.off;
        const uint8_t* v = m.blob.data() + r.at;
        if (r.full) {
            std::memcpy(to, v, r.len);
            continue;
        }
        const uint8_t* k = m.mask.data() + r.at;
        for (uint32_t b = 0; b < r.len; ++b) to[b] = static_cast<uint8_t>((to[b] & ~k[b]) | v[b]);
    }
}

// Test hook (negative control of gx2_dl_xfer_test): treat entry-dependent bits as written.
inline std::atomic<bool>& dependence_check_disabled_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

// Patches from the images (layout().bytes each): e1 / e2 = entry of pass 1 / 2, r1[k] / r2[k] = point k (the
// last one is the exit). Sets every step's runs_end and exit_runs_end (steps must already hold one entry per point
// but the exit). A run holds the bits written since the previous point (new, or a new value). False = some bit
// depends on the entry (no memo).
inline bool build_runs(const uint8_t* e1, const uint8_t* e2, const std::vector<const uint8_t*>& r1,
                       const std::vector<const uint8_t*>& r2, Memo& m) {
    const auto& l = layout();
    const uint32_t n = l.bytes;
    if (r1.size() != r2.size() || r1.size() != m.steps.size() + 1) return false;
    const bool check = !dependence_check_disabled_for_test().load(std::memory_order_relaxed);
    std::vector<uint8_t> written(n, 0), value(n, 0);
    m.runs.clear();
    m.blob.clear();
    m.mask.clear();
    for (size_t k = 0; k < r1.size(); ++k) {
        const uint8_t* a = r1[k];
        const uint8_t* b = r2[k];
        uint32_t img = 0;
        for (const auto& s : l.spans) {
            bool open = false;
            for (uint32_t i = 0; i < s.len; ++i, ++img) {
                const uint8_t flip = l.flipped[img];
                const auto same = static_cast<uint8_t>(~(a[img] ^ b[img]));
                const auto kept = static_cast<uint8_t>(~(a[img] ^ e1[img]) & ~(b[img] ^ e2[img]));
                auto now = static_cast<uint8_t>(same & flip);  // written: equal in both passes
                const auto dep = static_cast<uint8_t>((flip & ~same & ~kept) | (~flip & ~kept) |
                                                      (written[img] & ~now));
                if (dep != 0) {
                    if (check) return false;
                    now = static_cast<uint8_t>(now | (dep & flip));
                }
                // emit the bits written now that were not written before, or were written with another value
                const auto emit = static_cast<uint8_t>(now & ~(written[img] & ~(value[img] ^ a[img])));
                written[img] |= now;
                value[img] = static_cast<uint8_t>((value[img] & ~now) | (a[img] & now));
                if (emit != 0) {
                    const bool full = emit == 0xFF;
                    if (open && m.runs.back().full == full) {
                        ++m.runs.back().len;
                    } else {
                        m.runs.push_back({s.off + i, 1, static_cast<uint32_t>(m.blob.size()), full});
                        open = true;
                    }
                    m.blob.push_back(static_cast<uint8_t>(a[img] & emit));
                    m.mask.push_back(emit);
                } else {
                    open = false;
                }
            }
        }
        const auto end = static_cast<uint32_t>(m.runs.size());
        if (k < m.steps.size()) m.steps[k].runs_end = end;
        else m.exit_runs_end = end;
    }
    return true;
}

}  // namespace nwii::runtime::listxfer
