// nxdraw: per-command-buffer shadow of the deko3d binds the SDL_GPU shim emits on the draw path.
// deko3d keeps vertex/index buffer, texture handle, viewport, scissor and blend-constant state in the GPU
// between draws of one command buffer, so a bind that repeats the value already bound can be dropped.
// Rule set (host-tested by tests/nx_bind_shadow_test.cpp):
//   - reset() at every pass begin (render targets are re-bound there; nothing is assumed to survive) and when
//     the command buffer is acquired again;
//   - a query returns true when the value differs from the shadow and records it: the caller must then emit;
//   - a query for an unset (or reset) slot always returns true;
//   - the texture query returns the narrowest [first, first+n) window that contains every changed handle, so a
//     6-slot bind where only slot 3 changed re-emits one handle.
// Uniform pushes use ByteShadow: a push whose bytes equal the previous push of the same (stage, slot) of this
// command buffer needs neither a new ring slot nor a new bind (the old address still holds the same bytes and is
// still the bound one); reset at command-buffer acquire only (the ring is recycled there).
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

namespace nwii::nx::shadow {

constexpr uint32_t kVtxSlots = 16, kTexSlots = 32, kStages = 2;  // stages: 0 vertex, 1 fragment

struct Window {
    uint32_t first{0}, count{0};  // count == 0: nothing to emit
};

class BindShadow {
public:
    void reset() { *this = BindShadow{}; }

    bool vtx(uint32_t slot, uint64_t addr, uint32_t size) {
        if (slot >= kVtxSlots) return true;
        auto& v = vtx_[slot];
        if (v.set && v.addr == addr && v.size == size) return false;
        v = {true, addr, size};
        return true;
    }
    bool idx(uint32_t fmt, uint64_t addr) {
        if (idx_.set && idx_.fmt == fmt && idx_.addr == addr) return false;
        idx_ = {true, fmt, addr};
        return true;
    }
    Window tex(uint32_t stage, uint32_t first, const uint32_t* handles, uint32_t n) {
        if (stage >= kStages || first >= kTexSlots) return {first, n};
        if (first + n > kTexSlots) return {first, n};  // out of the modelled range: always emit, shadow untouched
        uint32_t lo = n, hi = 0;
        for (uint32_t i = 0; i < n; ++i) {
            auto& t = tex_[stage][first + i];
            if (!t.set || t.handle != handles[i]) {
                if (lo == n) lo = i;
                hi = i + 1;
            }
        }
        if (lo == n) return {first, 0};
        for (uint32_t i = lo; i < hi; ++i) tex_[stage][first + i] = {true, handles[i]};
        return {first + lo, hi - lo};
    }
    bool viewport(const float v[6]) { return differs(vp_, vp_set_, v); }
    bool scissor(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
        const uint32_t s[4] = {x, y, w, h};
        if (sc_set_ && std::memcmp(sc_, s, sizeof s) == 0) return false;
        std::memcpy(sc_, s, sizeof s);
        sc_set_ = true;
        return true;
    }
    bool blend_const(const float c[4]) {
        if (bc_set_ && std::memcmp(bc_, c, sizeof bc_) == 0) return false;
        std::memcpy(bc_, c, sizeof bc_);
        bc_set_ = true;
        return true;
    }
    // The pass begin binds viewport and scissor itself: record them so the first explicit one can be skipped.
    void note_pass_viewport(const float v[6], uint32_t w, uint32_t h) {
        std::memcpy(vp_, v, sizeof vp_);
        vp_set_ = true;
        const uint32_t s[4] = {0, 0, w, h};
        std::memcpy(sc_, s, sizeof s);
        sc_set_ = true;
    }

private:
    static bool differs(float* dst, bool& set, const float* v) {
        if (set && std::memcmp(dst, v, 6 * sizeof(float)) == 0) return false;
        std::memcpy(dst, v, 6 * sizeof(float));
        set = true;
        return true;
    }
    struct Vtx { bool set{false}; uint64_t addr{0}; uint32_t size{0}; } vtx_[kVtxSlots];
    struct Idx { bool set{false}; uint32_t fmt{0}; uint64_t addr{0}; } idx_;
    struct Tex { bool set{false}; uint32_t handle{0}; } tex_[kStages][kTexSlots];
    float vp_[6]{};
    bool vp_set_{false};
    uint32_t sc_[4]{};
    bool sc_set_{false};
    float bc_[4]{};
    bool bc_set_{false};
};

// Last push per (stage, slot) of one command buffer.
class ByteShadow {
public:
    void reset() {
        for (auto& s : slot_)
            for (auto& e : s) e.valid = false;
    }
    // True when `data[0..len)` equals the previous recorded push of this binding (the push may be dropped).
    bool same_as_last(uint32_t stage, uint32_t slot, const void* data, uint32_t len, uintptr_t tag = 0) const {
        if (stage >= 3 || slot >= 4) return false;
        const auto& e = slot_[stage][slot];
        return e.valid && e.len == len && e.tag == tag && std::memcmp(e.bytes.data(), data, len) == 0;
    }
    // Call after the push actually succeeded (a failed push leaves the old binding bound).
    void record(uint32_t stage, uint32_t slot, const void* data, uint32_t len, uintptr_t tag = 0) {
        if (stage >= 3 || slot >= 4) return;
        auto& e = slot_[stage][slot];
        e.bytes.resize(len);
        std::memcpy(e.bytes.data(), data, len);
        e.len = len;
        e.tag = tag;  // unisize: identity of the hole set the push was copied with (0 = full copy)
        e.valid = true;
    }
    // A binding rewritten some other way (never today); forget it.
    void forget(uint32_t stage, uint32_t slot) {
        if (stage < 3 && slot < 4) slot_[stage][slot].valid = false;
    }

private:
    struct Entry { bool valid{false}; uint32_t len{0}; uintptr_t tag{0}; std::vector<uint8_t> bytes; };
    Entry slot_[3][4];
};

// nxdraw NWIIU_NX_UNIFORM_TRIM: length of `data[0..len)` without its all-zero trailing vec4s (minimum one vec4).
// The Yoshi stage images carry the fetch-block copies zero-padded to 1536 vec4 (24 KiB per block) behind a few KiB
// of constants; a constant-buffer read past the bound size returns zero on Maxwell (hardware bounds check), so
// binding the shorter range reads the same values. Words are scanned from the end, 16-byte granularity.
inline uint32_t trimmed_length(const void* data, uint32_t len) {
    const auto* w = static_cast<const uint32_t*>(data);
    uint32_t vec = len / 16;  // whole vec4s; a ragged tail (len % 16) is kept as is
    if (len % 16 != 0) return len;
    while (vec > 1) {
        const uint32_t* v = w + (vec - 1) * 4;
        if (v[0] | v[1] | v[2] | v[3]) break;
        --vec;
    }
    return vec * 16;
}

// Bytes of the padded ring slot actually written: the legacy rule zero-fills up to the 256 byte alignment; the
// short rule only to the next vec4 (a shader never reads past its declared block).
// nxface: a TRIMMED push (length cut by trimmed_length) must still zero the whole bound range: the bound size is the
// 256-byte padded one, so the shader can read the trimmed (all-zero) vec4s and the ring slot would hold stale bytes of an
// earlier frame there.
constexpr uint32_t zero_fill_to(uint32_t length, uint32_t padded, bool short_pad, bool trimmed = false) {
    if (!short_pad || trimmed) return padded;
    const uint32_t v4 = (length + 15u) & ~15u;
    return v4 < padded ? v4 : padded;
}

}  // namespace nwii::nx::shadow
