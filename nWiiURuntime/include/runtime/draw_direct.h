#pragma once
// nxdrawdirect (2026-12-26) NWIIU_NX_DRAW_DIRECT=1 (default off; acts on the Switch build only): per-draw diet of the
// render thread, path B step 2 of swhdadopt. The umbrella turns on the sub-words below; each sub-word can be set alone
// ("1") or switched off under the umbrella ("0"):
//   NWIIU_NX_DD_USED    the uniform register bank of a stage image is assembled only up to the highest c[] vector
//                       the stage's shader reads (SPIR-V scan of the translation, memoised per translation); a stage
//                       with a dynamic c[] index, or one we cannot read, keeps the whole bank. The words past that
//                       extent are zero in the image (assemble_reuse clears them) and no shader reads them.
//                       With NWIIU_NX_UNIFORM_REGSPAN=1 the same extent also shortens the ring write.
//   NWIIU_NX_DD_SREF    stencil reference register generation in the Switch shim: a SetStencilReference with the
//                       same masks + ref as the bound stencil block emits nothing (needs NWIIU_NX_STATE_REUSE=1).
//   NWIIU_NX_DD_REUSE   the UNIFORM_REUSE table grows from 32 x 2 to 512 x 2 entries per command buffer, so a push
//                       equal to any earlier push of the same recording binds the earlier ring slot
//                       (needs NWIIU_NX_UNIFORM_REUSE=1|verify).
// Pure (host-testable): word parsing, the SPIR-V c[] extent scan and the extent memo.
#include <array>
#include <mutex>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace nwii::runtime::drawdirect {

struct Words {
    bool umbrella{false};
    bool used{false};
    bool sref{false};
    bool reuse{false};
    bool any() const { return used || sref || reuse; }
};

inline int tri(const char* v) {  // -1 = unset, 0 = off, 1 = on
    if (v == nullptr || v[0] == '\0') return -1;
    return v[0] == '1' ? 1 : 0;
}

inline Words parse(const char* umbrella, const char* used, const char* sref, const char* reuse) {
    Words w;
    w.umbrella = tri(umbrella) == 1;
    const auto pick = [&](const char* v) {
        const int t = tri(v);
        return t == -1 ? w.umbrella : t == 1;
    };
    w.used = pick(used);
    w.sref = pick(sref);
    w.reuse = pick(reuse);
    return w;
}

inline Words env_words() {
    return parse(std::getenv("NWIIU_NX_DRAW_DIRECT"), std::getenv("NWIIU_NX_DD_USED"), std::getenv("NWIIU_NX_DD_SREF"),
                 std::getenv("NWIIU_NX_DD_REUSE"));
}

// The process-wide words. Off the Switch (Mac / desktop) every word is off unless a test sets them.
inline Words& words_ref() {
#if defined(__SWITCH__)
    static Words w = env_words();
#else
    static Words w{};
#endif
    return w;
}
inline const Words& words() { return words_ref(); }
inline void set_words_for_test(const Words& w) { words_ref() = w; }

inline std::string boot_line(const Words& w) {
    std::string s = "nxdrawdirect: umbrella=";
    s += w.umbrella ? "1" : "0";
    s += " used=";
    s += w.used ? "1" : "0";
    s += " sref=";
    s += w.sref ? "1" : "0";
    s += " reuse=";
    s += w.reuse ? "1" : "0";
    return s;
}

// ---- SPIR-V scan: highest c[] vector read from the register block -------------------------------------------------
// The translator declares `layout(std140, set=1|3, binding=0) uniform VsRegs|PsRegs { vec4 c[256]; vec4 b[..]; ... }`.
// Every read of c is an OpAccessChain base=<block var> index0=<const 0> index1=<const N | dynamic> (glslang, no
// optimisation). Any other use of the block variable or of a pointer to c (whole loads, copies, calls, dynamic or
// unknown indices) makes the stage keep the whole bank.
inline constexpr uint32_t kBankVectors = 256;
inline constexpr uint32_t kBankWords = kBankVectors * 4;

struct Extent {
    uint32_t words{kBankWords};  // register words the stage needs: (highest vector + 1) * 4, or kBankWords
    bool whole{true};            // dynamic / unknown: keep the bank
    bool found{false};           // the register block was identified
};

inline Extent cfile_extent(std::span<const uint32_t> spv) {
    Extent whole{};
    if (spv.size() < 5 || spv[0] != 0x07230203u) return whole;
    enum : uint32_t {
        OpName = 5, OpMemberName = 6, OpEntryPoint = 15, OpTypeInt = 21, OpTypeFloat = 22, OpTypeVector = 23,
        OpTypeArray = 28, OpTypeStruct = 30, OpTypePointer = 32, OpConstant = 43, OpVariable = 59,
        OpAccessChain = 65, OpInBoundsAccessChain = 66, OpDecorate = 71, OpMemberDecorate = 72,
    };
    constexpr uint32_t kUniform = 2, kBinding = 33;
    std::unordered_map<uint32_t, uint32_t> consts;  // id -> value (32-bit int constants)
    std::unordered_set<uint32_t> int_types, float_types;
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> vec_types;  // id -> (component type, count)
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> arr_types;  // id -> (element type, length id)
    std::unordered_map<uint32_t, uint32_t> struct_first;                    // id -> member 0 type
    std::unordered_map<uint32_t, std::pair<uint32_t, uint32_t>> ptr_types;  // id -> (storage, pointee)
    std::unordered_map<uint32_t, uint32_t> binding;                         // id -> Binding
    std::vector<std::pair<uint32_t, uint32_t>> uniform_vars;                // (var id, pointer type id)
    for (size_t i = 5; i < spv.size();) {  // pass 1: declarations
        const uint32_t n = spv[i] >> 16, op = spv[i] & 0xFFFFu;
        if (n == 0 || i + n > spv.size()) return whole;
        const uint32_t* w = spv.data() + i;
        switch (op) {
        case OpTypeInt: if (n >= 3 && w[2] == 32) int_types.insert(w[1]); break;
        case OpTypeFloat: if (n >= 3 && w[2] == 32) float_types.insert(w[1]); break;
        case OpTypeVector: if (n >= 4) vec_types[w[1]] = {w[2], w[3]}; break;
        case OpTypeArray: if (n >= 4) arr_types[w[1]] = {w[2], w[3]}; break;
        case OpTypeStruct: if (n >= 3) struct_first[w[1]] = w[2]; break;
        case OpTypePointer: if (n >= 4) ptr_types[w[1]] = {w[2], w[3]}; break;
        case OpConstant: if (n == 4 && int_types.count(w[1])) consts[w[2]] = w[3]; break;
        case OpDecorate: if (n >= 4 && w[2] == kBinding) binding[w[1]] = w[3]; break;
        case OpVariable: if (n >= 4 && w[3] == kUniform) uniform_vars.push_back({w[2], w[1]}); break;
        default: break;
        }
        i += n;
    }
    std::unordered_set<uint32_t> regs;  // Uniform, binding 0 (or none), struct whose member 0 is vec4[256]
    for (const auto& [var, ptype] : uniform_vars) {
        const auto p = ptr_types.find(ptype);
        if (p == ptr_types.end()) continue;
        const auto s = struct_first.find(p->second.second);
        if (s == struct_first.end()) continue;
        const auto a = arr_types.find(s->second);
        if (a == arr_types.end()) continue;
        const auto len = consts.find(a->second.second);
        if (len == consts.end() || len->second != kBankVectors) continue;
        const auto v = vec_types.find(a->second.first);
        if (v == vec_types.end() || v->second.second != 4 || !float_types.count(v->second.first)) continue;
        const auto b = binding.find(var);
        if (b != binding.end() && b->second != 0) continue;
        regs.insert(var);
    }
    if (regs.empty()) return whole;
    std::unordered_set<uint32_t> carr;  // pointers to the c array itself
    int64_t top = -1;
    for (size_t i = 5; i < spv.size();) {  // pass 2: uses
        const uint32_t n = spv[i] >> 16, op = spv[i] & 0xFFFFu;
        const uint32_t* w = spv.data() + i;
        i += n;
        if (op == OpName || op == OpMemberName || op == OpDecorate || op == OpMemberDecorate || op == OpEntryPoint ||
            op == OpVariable)
            continue;
        if ((op == OpAccessChain || op == OpInBoundsAccessChain) && n >= 4) {
            const uint32_t result = w[2], base = w[3];
            const uint32_t nidx = n - 4;
            const uint32_t* idx = w + 4;
            for (uint32_t k = 0; k < nidx; ++k)
                if (regs.count(idx[k]) || carr.count(idx[k])) return whole;
            uint32_t elem_at = 0;
            if (regs.count(base)) {
                if (nidx == 0) return whole;  // alias of the whole block
                const auto m = consts.find(idx[0]);
                if (m == consts.end()) return whole;  // dynamic member
                if (m->second != 0) continue;         // b[], fbN[], suffix: not the bank
                if (nidx == 1) {
                    carr.insert(result);
                    continue;
                }
                elem_at = 1;
            } else if (carr.count(base)) {
                if (nidx == 0) return whole;
                elem_at = 0;
            } else {
                continue;
            }
            const auto e = consts.find(idx[elem_at]);
            if (e == consts.end() || e->second >= kBankVectors) return whole;  // dynamic (AR relative) or odd
            if (int64_t(e->second) > top) top = e->second;
            continue;
        }
        for (uint32_t k = 1; k < n; ++k)  // any other instruction naming a tracked pointer
            if (regs.count(w[k]) || carr.count(w[k])) return whole;
    }
    Extent e;
    e.found = true;
    e.whole = false;
    e.words = uint32_t(top + 1) * 4;
    return e;
}

// ---- memo: one scan per translation (keyed by the translation's content key) --------------------------------------
struct PairExtent {
    uint32_t vs{kBankWords}, ps{kBankWords};
};

class Memo {
public:
    static constexpr uint32_t kSets = 4096, kWays = 2;
    template <typename Scan>
    PairExtent get(uint64_t k0, uint64_t k1, Scan&& scan) {
        auto& set = sets_[index(k0, k1)];
        for (auto& e : set)
            if (e.used && e.k0 == k0 && e.k1 == k1) {
                ++hits;
                return e.v;
            }
        ++misses;
        const PairExtent v = scan();
        Entry* slot = !set[0].used ? &set[0] : !set[1].used ? &set[1] : (set[0].age <= set[1].age ? &set[0] : &set[1]);
        *slot = Entry{k0, k1, v, ++stamp_, true};
        return v;
    }
    uint64_t hits{0}, misses{0};

private:
    struct Entry {
        uint64_t k0{0}, k1{0};
        PairExtent v{};
        uint32_t age{0};
        bool used{false};
    };
    static uint32_t index(uint64_t a, uint64_t b) {
        const uint64_t h = a * 0x9E3779B97F4A7C15ull ^ (b + (b >> 31));
        return uint32_t((h ^ (h >> 32)) % kSets);
    }
    std::vector<std::array<Entry, kWays>> sets_ = std::vector<std::array<Entry, kWays>>(kSets);  // heap: 256 KiB
    uint32_t stamp_{0};
};


// Extents noted where the full SPIR-V is still at hand (before NWIIU_SPIRV_LEASE drops it from the memoised
// translation). Any thread (prewarm workers); the render thread reads it on a memo miss with empty SPIR-V.
class SideTable {
public:
    void put(uint64_t k0, uint64_t k1, PairExtent v) {
        std::lock_guard lock(mu_);
        map_[key(k0, k1)] = {k0, k1, v};
    }
    bool get(uint64_t k0, uint64_t k1, PairExtent& out) const {
        std::lock_guard lock(mu_);
        const auto it = map_.find(key(k0, k1));
        if (it == map_.end() || it->second.k0 != k0 || it->second.k1 != k1) return false;
        out = it->second.v;
        return true;
    }
    size_t size() const {
        std::lock_guard lock(mu_);
        return map_.size();
    }

private:
    struct E {
        uint64_t k0, k1;
        PairExtent v;
    };
    static uint64_t key(uint64_t a, uint64_t b) { return a ^ (b * 0x9E3779B97F4A7C15ull); }
    mutable std::mutex mu_;
    std::unordered_map<uint64_t, E> map_;
};
inline SideTable& side_table() {
    static SideTable t;
    return t;
}

// The extents of a translation: from its SPIR-V when present, else from the side table, else the whole bank.
template <typename T>
PairExtent extents_of(const T& t, bool* from_side = nullptr) {
    if (!t.vertex_spirv.empty() && !t.fragment_spirv.empty())
        return {cfile_extent(t.vertex_spirv).words, cfile_extent(t.fragment_spirv).words};
    PairExtent v{};
    if (side_table().get(t.cache_key[0], t.cache_key[1], v)) {
        if (from_side) *from_side = true;
        return v;
    }
    return PairExtent{};
}
// Called with the full translation right before its SPIR-V may be dropped.
template <typename T>
void note_before_lean(const T& t) {
    if (!words().used || (t.cache_key[0] | t.cache_key[1]) == 0) return;
    if (t.vertex_spirv.empty() || t.fragment_spirv.empty()) return;
    side_table().put(t.cache_key[0], t.cache_key[1],
                     {cfile_extent(t.vertex_spirv).words, cfile_extent(t.fragment_spirv).words});
}

// The register words to assemble for a stage: the smaller of what the caller would copy and what the shader reads.
inline size_t assemble_words(size_t caller_words, uint32_t used_words) {
    return used_words < caller_words ? size_t{used_words} : caller_words;
}

// Per-window counters for the `nxdrawdirect:` line (render thread).
struct Stats {
    uint64_t images{0}, used_words{0}, bank_words{0}, whole{0};
    void note(uint32_t used, uint32_t bank, bool whole_bank) {
        ++images;
        used_words += used;
        bank_words += bank;
        whole += whole_bank;
    }
};

}  // namespace nwii::runtime::drawdirect
