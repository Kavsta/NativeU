#pragma once

// unisize NWIIU_UNIFORM_RANGE=1 (default off): do not copy the c[] registers a
// shader never reads into the uniform ring.
//
// Layout of a pushed stage image (latte_shader.cpp, std140):
//   c[256] (4096 B, the GX2 uniform-register bank) | b[refs] (already one vec4
//   per referenced guest-block vector: snap_plan's ranges are applied there) |
//   fbN[...] (fetch blocks, dynamic index) | tail (alpha test, comp map).
// The big untouched part is c[]: a shader reads a handful of its 256 vectors.
// The translator does not report which; this header derives it from the
// shader's SPIR-V (works for cache hits too): every access to the uniform
// block variable must be an OpAccessChain with a constant member index, and
// every c[] element access a constant index; ANYTHING else (a dynamic index,
// a whole-array load, a call argument, a spec constant) means "all of c[]".
//
// Safety statement. The full image size stays bound (a shader reading past a
// pushed size is never relied on); only the bytes of unread c[] vectors are
// not copied. Those bytes are never read by the shader, so what the ring holds
// there (stale data) cannot change a pixel. SDL_GPU/Metal gets the full image
// (it copies it anyway: no gain, counters only); the Switch deko3d shim skips
// the holes while copying into its ring.

#include <array>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nwii::runtime::unirange {

inline bool enabled() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_UNIFORM_RANGE");
        return v != nullptr && v[0] == '1';
    }();
    return on;
}

// Counters/log line also with the word off (=0) so an off run gives the "before" bytes.
inline bool stats_on() {
    static const bool on = std::getenv("NWIIU_UNIFORM_RANGE") != nullptr;
    return on;
}

// [off, off+len) bytes of the image the shader never reads.
struct Hole {
    uint32_t off{};
    uint32_t len{};
    bool operator==(const Hole&) const = default;
};

// A hole shorter than this many vec4 is not worth a second memcpy.
inline constexpr uint32_t kMinHoleVecs = 4;
inline constexpr uint32_t kCVecs = 256;

// c[] vectors read by one stage's shader. `valid` false = unknown (no holes).
struct Extent {
    bool valid{false};
    std::bitset<kCVecs> used;
    uint32_t used_vecs() const { return valid ? uint32_t(used.count()) : kCVecs; }
    // Unread runs of at least kMinHoleVecs vec4, ascending, byte units.
    std::vector<Hole> holes() const {
        std::vector<Hole> out;
        if (!valid) return out;
        uint32_t i = 0;
        while (i < kCVecs) {
            if (used[i]) { ++i; continue; }
            uint32_t j = i;
            while (j < kCVecs && !used[j]) ++j;
            if (j - i >= kMinHoleVecs) out.push_back({i * 16u, (j - i) * 16u});
            i = j;
        }
        return out;
    }
};

namespace spv {
inline constexpr uint32_t OpName = 5, OpMemberName = 6, OpEntryPoint = 15, OpExecutionMode = 16,
                          OpTypeInt = 21, OpTypeArray = 28, OpTypeStruct = 30, OpTypePointer = 32,
                          OpConstant = 43, OpVariable = 59, OpAccessChain = 65,
                          OpInBoundsAccessChain = 66, OpDecorate = 71, OpMemberDecorate = 72,
                          OpDecorationGroup = 73, OpGroupDecorate = 74, OpGroupMemberDecorate = 75,
                          OpDecorateId = 332, OpDecorateString = 5632, OpMemberDecorateString = 5633;
inline constexpr uint32_t DecBinding = 33, DecSet = 34, DecOffset = 35, DecArrayStride = 6;
inline constexpr uint32_t ScUniform = 2;
}  // namespace spv

// Reads of the uniform block c[] (member 0, vec4[256]) of the std140 block at
// (`set`, binding 0). Anything unproven returns an Extent with valid == false.
inline Extent scan_c_extent(std::span<const uint32_t> w, uint32_t set) {
    Extent none;
    if (w.size() < 6 || w[0] != 0x07230203u) return none;
    std::unordered_map<uint32_t, uint32_t> dec_set, dec_binding, const_val, ptr_pointee, arr_len, arr_stride;
    std::unordered_map<uint32_t, std::vector<uint32_t>> structs;
    std::unordered_map<uint64_t, uint32_t> member_off;
    std::unordered_map<uint32_t, uint32_t> arr_elem;
    uint32_t var = 0, var_type = 0;
    // pass 1: decorations, types, constants, the variable
    for (size_t p = 5; p < w.size();) {
        const uint32_t n = w[p] >> 16, op = w[p] & 0xFFFFu;
        if (n == 0 || p + n > w.size()) return none;
        const uint32_t* q = &w[p];
        switch (op) {
        case spv::OpDecorate:
            if (n >= 4 && q[2] == spv::DecSet) dec_set[q[1]] = q[3];
            else if (n >= 4 && q[2] == spv::DecBinding) dec_binding[q[1]] = q[3];
            else if (n >= 4 && q[2] == spv::DecArrayStride) arr_stride[q[1]] = q[3];
            break;
        case spv::OpMemberDecorate:
            if (n >= 5 && q[3] == spv::DecOffset) member_off[(uint64_t{q[1]} << 32) | q[2]] = q[4];
            break;
        case spv::OpTypeArray:
            if (n >= 4) { arr_elem[q[1]] = q[2]; arr_len[q[1]] = q[3]; }
            break;
        case spv::OpTypeStruct:
            structs[q[1]] = std::vector<uint32_t>(q + 2, q + n);
            break;
        case spv::OpTypePointer:
            if (n >= 4) ptr_pointee[q[1]] = q[3];
            break;
        case spv::OpConstant:
            if (n == 4) const_val[q[2]] = q[3];
            break;
        case spv::OpVariable:
            if (n >= 4 && q[3] == spv::ScUniform) {
                const auto s = dec_set.find(q[2]);
                const auto b = dec_binding.find(q[2]);
                if (s != dec_set.end() && b != dec_binding.end() && s->second == set && b->second == 0) {
                    if (var != 0) return none;  // two candidates: not the layout we know
                    var = q[2];
                    var_type = q[1];
                }
            }
            break;
        default: break;
        }
        p += n;
    }
    if (var == 0) return none;
    const auto pt = ptr_pointee.find(var_type);
    if (pt == ptr_pointee.end()) return none;
    const auto st = structs.find(pt->second);
    if (st == structs.end() || st->second.size() < 2) return none;
    const uint32_t c_type = st->second[0];
    {
        const auto len = arr_len.find(c_type);
        const auto stride = arr_stride.find(c_type);
        const auto off = member_off.find((uint64_t{pt->second} << 32) | 0u);
        const auto lv = len == arr_len.end() ? const_val.end() : const_val.find(len->second);
        if (lv == const_val.end() || lv->second != kCVecs || stride == arr_stride.end() ||
            stride->second != 16 || off == member_off.end() || off->second != 0)
            return none;
    }
    Extent e;
    e.valid = true;
    const auto all = [&] { Extent a; a.valid = true; a.used.set(); return a; };
    std::unordered_set<uint32_t> c_ptr;  // pointers to member 0 (vec4[256])
    // pass 2a: accesses straight off the block variable
    for (size_t p = 5; p < w.size();) {
        const uint32_t n = w[p] >> 16, op = w[p] & 0xFFFFu;
        const uint32_t* q = &w[p];
        if ((op == spv::OpAccessChain || op == spv::OpInBoundsAccessChain) && n >= 4 && q[3] == var) {
            if (n < 5) return all();  // no index: the whole block
            const auto m = const_val.find(q[4]);
            if (m == const_val.end()) return all();
            if (m->second == 0) {
                if (n == 5) c_ptr.insert(q[2]);
                else {
                    const auto el = const_val.find(q[5]);
                    if (el == const_val.end() || el->second >= kCVecs) return all();
                    e.used.set(el->second);
                }
            }
        }
        p += n;
    }
    // pass 2b: every other mention of the variable or a member-0 pointer
    for (size_t p = 5; p < w.size();) {
        const uint32_t n = w[p] >> 16, op = w[p] & 0xFFFFu;
        const uint32_t* q = &w[p];
        const bool skip = op == spv::OpName || op == spv::OpMemberName || op == spv::OpEntryPoint ||
                          op == spv::OpExecutionMode || op == spv::OpDecorate ||
                          op == spv::OpMemberDecorate || op == spv::OpDecorationGroup ||
                          op == spv::OpGroupDecorate || op == spv::OpGroupMemberDecorate ||
                          op == spv::OpDecorateId || op == spv::OpDecorateString ||
                          op == spv::OpMemberDecorateString;
        // type declarations (19..39) and plain constants (41..46) carry literals, never the variable
        const bool decl = (op >= 19 && op <= 39) || (op >= 41 && op <= 46);
        if (!skip && !decl) {
            const bool access = op == spv::OpAccessChain || op == spv::OpInBoundsAccessChain;
            for (uint32_t i = 1; i < n; ++i) {
                const uint32_t id = q[i];
                const bool is_var = id == var, is_cp = c_ptr.count(id) != 0;
                if (!is_var && !is_cp) continue;
                if (op == spv::OpVariable && i == 2 && is_var) continue;  // its own definition
                if (access && i == 3) {  // base operand
                    if (is_var) continue;  // handled in pass 2a
                    // base is a member-0 pointer: needs a constant element index
                    if (n < 5) return all();
                    const auto el = const_val.find(q[4]);
                    if (el == const_val.end() || el->second >= kCVecs) return all();
                    e.used.set(el->second);
                    continue;
                }
                if (is_cp && access && i == 2) continue;  // result id of 2a access chain (its definition)
                if (is_var && access && i == 2) continue;
                return all();  // used any other way (load, store, call, phi, ...)
            }
        }
        p += n;
    }
    return e;
}

// Copy `src[0..len)` to `dst` skipping every hole byte (ascending, disjoint).
// Returns the bytes copied. Holes beyond `len` are ignored.
inline uint32_t copy_skipping(uint8_t* dst, const uint8_t* src, uint32_t len, const Hole* holes, uint32_t n) {
    uint32_t pos = 0, copied = 0;
    for (uint32_t i = 0; i < n && pos < len; ++i) {
        const uint32_t h0 = holes[i].off;
        if (h0 >= len) break;
        if (h0 > pos) { std::memcpy(dst + pos, src + pos, h0 - pos); copied += h0 - pos; }
        pos = std::min<uint64_t>(uint64_t{h0} + holes[i].len, len);
    }
    if (pos < len) { std::memcpy(dst + pos, src + pos, len - pos); copied += len - pos; }
    return copied;
}

inline uint32_t hole_bytes(const Hole* holes, uint32_t n, uint32_t len) {
    uint32_t t = 0;
    for (uint32_t i = 0; i < n; ++i) {
        if (holes[i].off >= len) break;
        t += std::min<uint64_t>(holes[i].len, len - holes[i].off);
    }
    return t;
}

// Holes of the push in flight on this thread (set by the gpu replay around
// SDL_PushGPU*UniformData, read by the Switch shim; null when none).
struct PushHoles { const Hole* holes{nullptr}; uint32_t n{0}; };
inline PushHoles& tl_push_holes() {
    static thread_local PushHoles p;
    return p;
}

// Graphics-push counters (always cheap): image bytes the draws push vs the
// bytes of those images the shaders can read (image - holes).
struct Counters {
    std::atomic<uint64_t> pushes{0}, image_bytes{0}, hole_bytes{0}, range_pushes{0};
};
inline Counters& counters() {
    static Counters c;
    return c;
}

struct PushScope {
    PushScope(const Hole* h, uint32_t n, uint32_t image_bytes) {
        auto& c = counters();
        c.pushes.fetch_add(1, std::memory_order_relaxed);
        c.image_bytes.fetch_add(image_bytes, std::memory_order_relaxed);
        if (n != 0) {
            c.range_pushes.fetch_add(1, std::memory_order_relaxed);
            c.hole_bytes.fetch_add(hole_bytes(h, n, image_bytes), std::memory_order_relaxed);
            tl_push_holes() = {h, n};
            armed_ = true;
        }
    }
    ~PushScope() { if (armed_) tl_push_holes() = {}; }
    PushScope(const PushScope&) = delete;
    PushScope& operator=(const PushScope&) = delete;
private:
    bool armed_{false};
};

}  // namespace nwii::runtime::unirange
