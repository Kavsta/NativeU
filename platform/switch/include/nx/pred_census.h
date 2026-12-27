#pragma once
// nxpredgate NWIIU_NX_PRED_CENSUS=1 (default off, counters only): which values the uniform-only predicates of each
// fragment shader take per draw. A uniform-only predicate is one the translator computes from a constant and one
// PsRegs register (fragment uniform buffer 0), e.g. `floatBitsToInt(_215.b[4].z) >= 2`; nx_dksh_build --pred-table
// lists them per DKSH (pack entry meta/pred_table, loose file <dksh dir>/pred_table.tsv). At each draw the shim reads
// those registers from the bytes the GPU reads (uniform push of fragment slot 0), packs the results into a bit vector
// (bit i = predicate i of the table, '1' = true) and counts draws per (shader, vector). The bench window logs per
// shader: draws, distinct vectors, the top 4 with draws (`nxpred:`). Input for predicate variants (fableshader2
// item 1): a variant DKSH per hot vector only pays if few vectors cover most draws.
// Pure logic, host tested: tests/nx_pred_census_test.cpp. The table text format is shared with the host tool.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nwii::nx::predcensus {

inline bool enabled_from_env(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

enum class Kind : uint8_t { i32, u32, f32 };  // floatBitsToInt(reg) / floatBitsToUint(reg) / the float itself
enum class Op : uint8_t { eq, ne, lt, le, gt, ge };  // reg OP k (the tool turns `k OP reg` around)

struct Pred {
    uint32_t off{0};  // byte offset of the register component in the uniform block
    Kind kind{Kind::i32};
    Op op{Op::eq};
    uint32_t k{0};    // the constant's bits (int, uint or float bits)
};

inline const char* kind_name(Kind k) { return k == Kind::i32 ? "i" : k == Kind::u32 ? "u" : "f"; }
inline const char* op_name(Op o) {
    static const char* const n[] = {"eq", "ne", "lt", "le", "gt", "ge"};
    return n[unsigned(o)];
}
inline bool parse_kind(std::string_view s, Kind& k) {
    if (s == "i") k = Kind::i32;
    else if (s == "u") k = Kind::u32;
    else if (s == "f") k = Kind::f32;
    else return false;
    return true;
}
inline bool parse_op(std::string_view s, Op& o) {
    for (unsigned i = 0; i < 6; ++i)
        if (s == op_name(Op(i))) { o = Op(i); return true; }
    return false;
}
// `reg OP k` written as `k OP' reg`: the mirrored operator.
inline Op mirrored(Op o) {
    switch (o) {
        case Op::lt: return Op::gt;
        case Op::le: return Op::ge;
        case Op::gt: return Op::lt;
        case Op::ge: return Op::le;
        default: return o;
    }
}

// One table line: <hash16 hex>\t<index>\t<byte off>\t<i|u|f>\t<op>\t<k as 8 hex digits>\t<name>
inline std::string format_line(const std::string& hash, unsigned index, const Pred& p, const std::string& name) {
    char buf[160];
    std::snprintf(buf, sizeof buf, "%s\t%u\t%u\t%s\t%s\t%08x\t%s\n", hash.c_str(), index, p.off, kind_name(p.kind),
                  op_name(p.op), p.k, name.c_str());
    return buf;
}

inline uint64_t parse_hash(std::string_view s, bool& ok) {
    ok = s.size() == 16;
    uint64_t v = 0;
    for (char c : s) {
        v <<= 4;
        if (c >= '0' && c <= '9') v |= uint64_t(c - '0');
        else if (c >= 'a' && c <= 'f') v |= uint64_t(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') v |= uint64_t(c - 'A' + 10);
        else ok = false;
    }
    return v;
}

constexpr unsigned kMaxPreds = 64;  // bits per vector; later predicates of a shader are left out (counted)

struct Table {
    std::unordered_map<uint64_t, std::vector<Pred>> by_hash;  // DKSH hash (fnv1a64 of the SPIR-V) -> predicates
    size_t lines{0}, bad{0}, over{0};
    const std::vector<Pred>* find(uint64_t hash) const {
        const auto it = by_hash.find(hash);
        return it == by_hash.end() ? nullptr : &it->second;
    }
};

// Lines in any order (the pack sorts them as text); per hash the indices must be 0..n-1, else the whole hash is
// counted in `bad` and dropped. '#' lines and blank lines are skipped; a malformed line counts in `bad`.
inline Table parse(std::string_view text) {
    Table t;
    std::unordered_map<uint64_t, std::map<unsigned, Pred>> staged;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') continue;
        ++t.lines;
        std::string_view f[7];
        size_t n = 0, p = 0;
        while (n < 7) {
            const size_t tab = line.find('\t', p);
            f[n++] = line.substr(p, tab == std::string_view::npos ? std::string_view::npos : tab - p);
            if (tab == std::string_view::npos) break;
            p = tab + 1;
        }
        bool ok = n >= 6;
        Pred pr;
        uint64_t hash = 0;
        unsigned index = 0;
        if (ok) {
            hash = parse_hash(f[0], ok);
            const std::string idx(f[1]), off(f[2]), k(f[5]);
            char* e = nullptr;
            index = unsigned(std::strtoul(idx.c_str(), &e, 10));
            ok = ok && !idx.empty() && *e == '\0';
            pr.off = uint32_t(std::strtoul(off.c_str(), &e, 10));
            ok = ok && !off.empty() && *e == '\0' && pr.off % 4 == 0;
            pr.k = uint32_t(std::strtoul(k.c_str(), &e, 16));
            ok = ok && k.size() == 8 && *e == '\0';
            ok = ok && parse_kind(f[3], pr.kind) && parse_op(f[4], pr.op);
        }
        if (!ok || !staged[hash].emplace(index, pr).second) { ++t.bad; continue; }
    }
    for (auto& [hash, preds] : staged) {
        if (preds.empty()) continue;
        if (preds.rbegin()->first + 1 != preds.size()) {  // a gap: indices would not match the tool's bits
            t.bad += preds.size();
            continue;
        }
        auto& v = t.by_hash[hash];
        for (const auto& [i, p] : preds) {
            if (v.size() >= kMaxPreds) { ++t.over; continue; }
            v.push_back(p);
        }
    }
    return t;
}

// Value of one predicate on the uniform bytes [data, data + len). Bytes past len read as 0 (a constant buffer read
// past the bound size returns 0 on the GPU; a trimmed push zero-fills its tail).
inline bool eval(const Pred& p, const uint8_t* data, uint32_t len) {
    uint32_t bits = 0;
    if (data != nullptr && uint64_t(p.off) + 4 <= len) std::memcpy(&bits, data + p.off, 4);
    auto cmp = [&](auto a, auto b) {
        switch (p.op) {
            case Op::eq: return a == b;
            case Op::ne: return a != b;
            case Op::lt: return a < b;
            case Op::le: return a <= b;
            case Op::gt: return a > b;
            case Op::ge: return a >= b;
        }
        return false;
    };
    switch (p.kind) {
        case Kind::i32: return cmp(int32_t(bits), int32_t(p.k));
        case Kind::u32: return cmp(bits, p.k);
        case Kind::f32: {
            float a, b;
            std::memcpy(&a, &bits, 4);
            std::memcpy(&b, &p.k, 4);
            return cmp(a, b);  // IEEE: every compare but != is false on NaN, as in the shader
        }
    }
    return false;
}

inline uint64_t vector_of(const std::vector<Pred>& preds, const uint8_t* data, uint32_t len) {
    uint64_t v = 0;
    for (size_t i = 0; i < preds.size() && i < kMaxPreds; ++i)
        if (eval(preds[i], data, len)) v |= uint64_t(1) << i;
    return v;
}

inline std::string bits_text(uint64_t v, unsigned n) {
    std::string s(n, '0');
    for (unsigned i = 0; i < n; ++i)
        if (v >> i & 1) s[i] = '1';
    return s;
}

// Draw counts per (shader, vector). Not thread safe: the shim calls it under its lock.
class Census {
public:
    void note(uint64_t hash, unsigned npred, uint64_t vec) {
        auto& s = shaders_[hash];
        s.npred = npred;
        ++s.draws;
        ++s.vecs[vec];
        ++draws_;
    }
    void note_no_ubo(uint64_t hash) {  // a draw of a shader with a table but no fragment uniform buffer 0
        ++shaders_[hash].no_ubo;
        ++draws_;
        ++no_ubo_;
    }
    void note_untabled() { ++untabled_; }  // a draw whose fragment shader has no uniform-only predicate
    uint64_t draws() const { return draws_; }
    bool empty() const { return draws_ == 0 && untabled_ == 0; }
    void reset() {
        shaders_.clear();
        draws_ = no_ubo_ = untabled_ = 0;
    }

    // Line 0: "shaders=N draws=D untabled=U no_ubo=X"; then one line per shader (top_shaders by draws):
    // "fs=<hash16> n=<preds> draws=D vecs=K cover4=P% top=<bits>:<draws>,..." (top_vecs vectors by draws).
    std::vector<std::string> report(unsigned top_shaders, unsigned top_vecs) const {
        std::vector<std::string> out;
        char buf[256];
        std::snprintf(buf, sizeof buf, "shaders=%zu draws=%llu untabled=%llu no_ubo=%llu", shaders_.size(),
                      (unsigned long long)draws_, (unsigned long long)untabled_, (unsigned long long)no_ubo_);
        out.emplace_back(buf);
        std::vector<std::pair<uint64_t, const Shader*>> order;
        for (const auto& [h, s] : shaders_) order.emplace_back(h, &s);
        std::sort(order.begin(), order.end(), [](const auto& a, const auto& b) {
            return a.second->draws + a.second->no_ubo != b.second->draws + b.second->no_ubo
                       ? a.second->draws + a.second->no_ubo > b.second->draws + b.second->no_ubo
                       : a.first < b.first;
        });
        if (order.size() > top_shaders) order.resize(top_shaders);
        for (const auto& [h, s] : order) {
            std::vector<std::pair<uint64_t, uint64_t>> vecs(s->vecs.begin(), s->vecs.end());  // (vector, draws)
            std::sort(vecs.begin(), vecs.end(), [](const auto& a, const auto& b) {
                return a.second != b.second ? a.second > b.second : a.first < b.first;
            });
            uint64_t top4 = 0;
            for (size_t i = 0; i < vecs.size() && i < 4; ++i) top4 += vecs[i].second;
            std::string line;
            std::snprintf(buf, sizeof buf, "fs=%016llx n=%u draws=%llu vecs=%zu cover4=%.1f%%", (unsigned long long)h,
                          s->npred, (unsigned long long)s->draws, vecs.size(),
                          s->draws ? 100.0 * double(top4) / double(s->draws) : 0.0);
            line = buf;
            if (s->no_ubo) {
                std::snprintf(buf, sizeof buf, " no_ubo=%llu", (unsigned long long)s->no_ubo);
                line += buf;
            }
            line += " top=";
            for (size_t i = 0; i < vecs.size() && i < top_vecs; ++i) {
                if (i) line += ',';
                line += bits_text(vecs[i].first, s->npred);
                std::snprintf(buf, sizeof buf, ":%llu", (unsigned long long)vecs[i].second);
                line += buf;
            }
            out.push_back(std::move(line));
        }
        return out;
    }

private:
    struct Shader {
        unsigned npred{0};
        uint64_t draws{0}, no_ubo{0};
        std::map<uint64_t, uint64_t> vecs;
    };
    std::unordered_map<uint64_t, Shader> shaders_;
    uint64_t draws_{0}, no_ubo_{0}, untabled_{0};
};

// ------------------------------------------------------------------ nxpredgate item 1: predicate variants
// NWIIU_NX_PRED_VARIANTS=1 (default off): a fragment shader may carry variant DKSH built with its uniform-only
// predicates fixed (nx_dksh_build --pred-variants, file <hash16>.p<bits>.frag.dksh, list meta/pred_variants:
// "<hash16>\t<bits>" lines). At a draw the shim computes the vector from the bytes of the last fragment UBO 0 push
// and binds the variant whose bits equal it; any other vector (or bytes it cannot know) keeps the generic DKSH.
// The variant is the same shader with constants where the generic one reads the same constants: exact by construction.

inline bool parse_bits(std::string_view s, uint64_t& v) {
    if (s.empty() || s.size() > kMaxPreds) return false;
    v = 0;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '1') v |= uint64_t(1) << i;
        else if (s[i] != '0') return false;
    }
    return true;
}

struct VariantList {
    struct Item { uint64_t vec; std::string bits; };
    std::unordered_map<uint64_t, std::vector<Item>> by_hash;
    size_t lines{0}, bad{0};
    const std::vector<Item>* find(uint64_t hash) const {
        const auto it = by_hash.find(hash);
        return it == by_hash.end() ? nullptr : &it->second;
    }
};
inline VariantList parse_variants(std::string_view text) {
    VariantList l;
    size_t at = 0;
    while (at < text.size()) {
        size_t end = text.find('\n', at);
        if (end == std::string_view::npos) end = text.size();
        std::string_view line = text.substr(at, end - at);
        at = end + 1;
        if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
        if (line.empty() || line[0] == '#') continue;
        ++l.lines;
        const size_t tab = line.find('\t');
        bool ok = tab != std::string_view::npos;
        uint64_t hash = 0, vec = 0;
        if (ok) hash = parse_hash(line.substr(0, tab), ok);
        ok = ok && parse_bits(line.substr(tab + 1), vec);
        if (!ok) { ++l.bad; continue; }
        auto& v = l.by_hash[hash];
        bool dup = false;
        for (const auto& it : v) dup |= it.vec == vec;
        if (dup) { ++l.bad; continue; }
        v.push_back({vec, std::string(line.substr(tab + 1))});
    }
    return l;
}

// Bytes [lo, hi) of the last fragment UBO 0 push, from the CPU-side source (the bound memory is uncached).
// [lo, hi) covers every predicate offset of the table. valid = false when a byte in the window is not known
// (a sparse push hole that is not zeroed).
struct Window {
    static constexpr uint32_t kMax = 2048;
    uint32_t lo{0}, hi{0};
    bool valid{false};
    uint8_t bytes[kMax]{};

    bool set_range(const Table& t) {
        uint32_t a = UINT32_MAX, b = 0;
        for (const auto& [h, v] : t.by_hash)
            for (const auto& p : v) { a = std::min(a, p.off); b = std::max(b, p.off + 4); }
        if (a == UINT32_MAX) a = b = 0;
        if (b - a > kMax) return false;
        lo = a;
        hi = b;
        return true;
    }
    // a plain push of `len` bytes (bytes past len read 0)
    void from_plain(const void* data, uint32_t len) {
        std::memset(bytes, 0, sizeof bytes);
        if (len > lo) std::memcpy(bytes, static_cast<const uint8_t*>(data) + lo, std::min(len, hi) - lo);
        valid = true;
    }
    // a sparse push (uniform_hash.h SparseLayout): head [0, head_len), hole, tail at [tail_at, tail_at + tail_len),
    // `length` = bound bytes (past it 0); the hole is zero when zero_hole, else unknown.
    void from_sparse(const void* head, uint32_t head_len, bool zero_hole, uint32_t length, const void* tail,
                     uint32_t tail_at, uint32_t tail_len) {
        std::memset(bytes, 0, sizeof bytes);
        valid = true;
        for (uint32_t o = lo; o < hi; ++o) {
            uint8_t v = 0;
            if (o >= length) v = 0;
            else if (o < head_len) v = static_cast<const uint8_t*>(head)[o];
            else if (tail_len && o >= tail_at && o < tail_at + tail_len) v = static_cast<const uint8_t*>(tail)[o - tail_at];
            else if (!zero_hole) { valid = false; return; }
            bytes[o - lo] = v;
        }
    }
    uint64_t vector(const std::vector<Pred>& preds) const {
        uint64_t v = 0;
        for (size_t i = 0; i < preds.size() && i < kMaxPreds; ++i) {
            Pred p = preds[i];
            if (p.off < lo || p.off + 4 > hi) continue;  // not in the table range: cannot happen (set_range)
            p.off -= lo;
            if (eval(p, bytes, hi - lo)) v |= uint64_t(1) << i;
        }
        return v;
    }
};

// Device setup from the two words and the meta texts (pack entry or loose file). The table is needed by both the
// census and the variants: it is parsed once, before either (best35 bug: census on + variants on left the variants
// with an empty table). Variants need a non-empty list, a non-empty table and a window that fits.
struct Setup {
    Table table;
    VariantList variants;
    bool census = false;
    bool variants_on = false;
    bool range_ok = false;
    uint32_t lo = 0, hi = 0;
};
inline Setup setup(bool want_census, bool want_variants, std::string_view table_text, std::string_view variants_text) {
    Setup s;
    if (want_census || want_variants) s.table = parse(table_text);
    s.census = want_census;
    if (want_variants) {
        s.variants = parse_variants(variants_text);
        Window w;
        s.range_ok = w.set_range(s.table);
        s.lo = w.lo;
        s.hi = w.hi;
        s.variants_on = s.range_ok && !s.variants.by_hash.empty() && !s.table.by_hash.empty();
    }
    return s;
}

}  // namespace nwii::nx::predcensus
