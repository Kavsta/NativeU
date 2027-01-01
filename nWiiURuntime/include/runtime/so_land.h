#pragma once

// nusoport2 (2026-12-29): the cost of landing CPU stream-out records, and
// skipping jobs whose result is already in guest memory. Pure helpers; the
// renderer glue lives in wiiu_renderer.h (run_stream_out / so_cpu_fast).
//
// NWIIU_SO_LAND=1 (default off): the CPU fast path lands each job's records
//   with one bulk write per buffer (GuestMemory::write_bytes already bumps the
//   write generation once; the second kSrcStreamOut note is dropped), merges
//   the job's touched ranges (soland::merge) so each contiguous range is
//   invalidated once, and turns on the indexed stream-cache invalidation
//   (the nxrcpu NWIIU_RCPU_INVAL index: O(log n + hits) per invalidate
//   instead of a walk over every cached stream). Same entries are dropped.
//
// NWIIU_SO_REUSE=1 (default off; =2 verify): a CPU stream-out job is skipped
//   when the same job ran before (same kernel key, same parameters, same
//   output buffers, same attribute buffer bindings), its uniform image is the
//   same word for word, its vertex input ranges have the same write
//   generation (nxgen map, never bumped after the generation the command was
//   captured at), and the records it wrote are still in guest memory byte for
//   byte. =2 runs every job anyway and compares the fresh records with the
//   stored ones on every would-be skip (SO-REUSE line: verify_jobs /
//   verify_bad_jobs / verify_bad_words). Needs the nxgen map (NWIIU_NX_GEN);
//   without it nothing is skipped. Idea from the SWHD Switch fork (skip
//   unchanged stream-out draws); own code.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <unordered_map>
#include <utility>
#include <vector>

namespace nwii::runtime {

namespace soland {

inline int parse_mode(const char* v) {
    if (v == nullptr || v[0] == '\0' || v[0] == '0') return 0;
    return v[0] == '2' ? 2 : 1;
}

// [begin, end) guest byte ranges (end <= 2^32 as uint64).
struct Span {
    uint64_t begin{}, end{};
    bool operator==(const Span&) const = default;
};

// Sorted, overlapping or touching ranges joined; empty ranges dropped. The
// union of the output is the union of the input.
inline std::vector<Span> merge(std::vector<Span> in) {
    std::vector<Span> out;
    in.erase(std::remove_if(in.begin(), in.end(), [](const Span& s) { return s.end <= s.begin; }), in.end());
    std::sort(in.begin(), in.end(), [](const Span& a, const Span& b) { return a.begin < b.begin; });
    for (const Span& s : in) {
        if (!out.empty() && s.begin <= out.back().end) {
            out.back().end = std::max(out.back().end, s.end);
        } else {
            out.push_back(s);
        }
    }
    return out;
}

}  // namespace soland

namespace soreuse {

inline int parse_mode(const char* v) { return soland::parse_mode(v); }

struct Range {
    uint32_t address{}, size{};
    bool operator==(const Range&) const = default;
};

// A superset of the bytes the input decode reads for the slots of one
// attribute buffer: element offsets in [min_off, max_off], elements of at most
// 16 bytes, vertices [first, first + vertices) (stride 0: one element). nullopt
// when the range would cross 2^32 (the decode wraps there; the generation map
// does not), so such a job is never skipped.
inline std::optional<Range> input_span(uint32_t address, uint32_t stride, uint32_t min_off, uint32_t max_off,
                                       uint32_t first, uint32_t vertices) {
    if (stride != 0 && uint64_t{first} + vertices > (uint64_t{1} << 32)) return std::nullopt;  // no uint64 overflow
    const uint64_t lo = uint64_t{address} + min_off + (stride != 0 ? uint64_t{first} * stride : 0);
    const uint64_t hi = uint64_t{address} + max_off + (stride != 0 ? (uint64_t{first} + vertices) * stride : 0) + 16;
    if (hi > (uint64_t{1} << 32) || hi <= lo || hi - lo > 0xFFFFFFFFull) return std::nullopt;
    return Range{static_cast<uint32_t>(lo), static_cast<uint32_t>(hi - lo)};
}

// Everything besides byte contents a job's records depend on.
struct Shape {
    uint64_t kernel{};
    std::array<uint32_t, 12> params{};  // vertices, slots, first, 0, out base x4, stride (words) x4
    std::array<uint32_t, 4> out_address{}, out_bytes{};
    uint32_t out_mask{};
    std::vector<uint32_t> attrs;  // per input slot: buffer, valid, address, stride, size
    bool operator==(const Shape&) const = default;
};

inline uint64_t identity(const Shape& s) {
    uint64_t h = 0xcbf29ce484222325ull;
    const auto mix = [&h](uint64_t v) {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (i * 8)) & 0xFF;
            h *= 0x100000001b3ull;
        }
    };
    mix(s.kernel);
    for (uint32_t b = 0; b < 4; ++b) mix((uint64_t{s.out_address[b]} << 32) | s.out_bytes[b]);
    mix((uint64_t{s.params[0]} << 32) | s.params[2]);
    mix(s.out_mask);
    for (uint32_t a : s.attrs) mix(a);
    return h;
}

enum Miss : uint8_t { kNew, kShape, kUniforms, kInputGen, kInputLate, kOutput, kNoGen, kAge, kMissKinds };
inline constexpr const char* kMissNames[kMissKinds] = {"new", "shape", "uni", "in_gen", "in_late", "out", "nogen", "age"};

struct Stats {
    uint64_t probes{}, hits{}, stores{}, store_refused{}, dropped{};
    uint64_t misses[kMissKinds]{};
    uint64_t verify_jobs{}, verify_bad_jobs{}, verify_bad_words{};
};

// What probe() saw: the generations of the input ranges BEFORE the job reads
// them (store() keeps these, so a write during the job makes the next probe
// miss), and whether every one was at or before the command's capture epoch.
struct Probe {
    bool hit{};
    Miss why{kNew};
    bool storable{};
    std::vector<uint32_t> gens;
};

class Table {
public:
    // max_bytes: uniform images + record copies kept; max_age: an entry is recomputed at least every
    // max_age swaps (spread by its identity), a safety net for an input write nxgen never saw.
    explicit Table(size_t max_entries = 4096, size_t max_bytes = size_t{32} << 20, uint64_t max_age = 32)
        : max_entries_(max_entries), max_bytes_(max_bytes), max_age_(max_age == 0 ? 1 : max_age) {}

    // gen(address, size) -> write generation of the range; read(address, size,
    // dst) -> false when the bytes can not be read. epoch = generation clock at
    // the command's capture (~0u: no render-thread lag). gen_ok = the map is on
    // and usable.
    template <class GenFn, class ReadFn>
    Probe probe(const Shape& s, std::span<const uint32_t> uni, std::span<const Range> inputs, bool gen_ok,
                uint32_t epoch, GenFn&& gen, ReadFn&& read, uint64_t swap) {
        ++stats_.probes;
        Probe p;
        if (!gen_ok) return miss(p, kNoGen);
        p.gens.resize(inputs.size());
        bool late = false;
        for (size_t i = 0; i < inputs.size(); ++i) {
            p.gens[i] = gen(inputs[i].address, inputs[i].size);
            late = late || p.gens[i] > epoch;
        }
        p.storable = !late;
        const auto it = map_.find(identity(s));
        if (it == map_.end()) return miss(p, kNew);
        Entry& e = it->second;
        if (!(e.shape == s) || e.inputs.size() != inputs.size() ||
            !std::equal(inputs.begin(), inputs.end(), e.inputs.begin()))
            return miss(p, kShape);
        if (e.uni.size() != uni.size() || !std::equal(uni.begin(), uni.end(), e.uni.begin()))
            return miss(p, kUniforms);
        if (late) return miss(p, kInputLate);
        if (p.gens != e.gens) return miss(p, kInputGen);
        if (swap >= e.stored + max_age_ - (it->first % (max_age_ / 2 + 1))) return miss(p, kAge);
        // the records are still in guest memory, byte for byte
        size_t at = 0;
        for (uint32_t b = 0; b < 4; ++b) {
            if ((s.out_mask & (1u << b)) == 0 || s.out_bytes[b] == 0) continue;
            const uint32_t n = s.out_bytes[b];
            if (at + n > e.out.size()) return miss(p, kOutput);
            scratch_.resize(n);
            if (!read(s.out_address[b], n, scratch_.data()) ||
                std::memcmp(scratch_.data(), e.out.data() + at, n) != 0)
                return miss(p, kOutput);
            at += n;
        }
        if (at != e.out.size()) return miss(p, kOutput);
        e.swap = swap;
        last_ = &e;
        p.hit = true;
        ++stats_.hits;
        return p;
    }

    // The records a hit names (in buffer order, out_bytes[b] each); for verify.
    const std::vector<uint8_t>* hit_output() const { return last_ != nullptr ? &last_->out : nullptr; }

    // After the job landed `out` (the bytes written, buffer order). p = this job's probe.
    void store(const Shape& s, std::span<const uint32_t> uni, std::span<const Range> inputs, const Probe& p,
               std::vector<uint8_t> out, uint64_t swap) {
        last_ = nullptr;
        if (!p.storable || p.gens.size() != inputs.size()) {
            ++stats_.store_refused;
            const auto it = map_.find(identity(s));
            if (it != map_.end()) erase(it);  // never keep an entry older than the landed records
            return;
        }
        const size_t add = uni.size() * 4 + out.size() + inputs.size() * (sizeof(Range) + 4);
        if (const auto it = map_.find(identity(s)); it != map_.end()) erase(it);
        if (map_.size() >= max_entries_ || bytes_ + add > max_bytes_) {
            stats_.dropped += map_.size();
            map_.clear();
            bytes_ = 0;
        }
        Entry& e = map_[identity(s)];
        e.bytes = add;
        bytes_ += add;
        e.stored = swap;
        e.shape = s;
        e.uni.assign(uni.begin(), uni.end());
        e.inputs.assign(inputs.begin(), inputs.end());
        e.gens = p.gens;
        e.out = std::move(out);
        e.swap = swap;
        ++stats_.stores;
    }

    // Verify (=2): a would-be hit ran anyway; its fresh records vs the stored ones.
    void verify(std::span<const uint8_t> fresh, const std::vector<uint8_t>& stored) {
        ++stats_.verify_jobs;
        uint64_t bad = 0;
        if (fresh.size() != stored.size()) {
            bad = std::max(fresh.size(), stored.size()) / 4 + 1;
        } else {
            for (size_t i = 0; i + 4 <= fresh.size(); i += 4)
                bad += std::memcmp(fresh.data() + i, stored.data() + i, 4) != 0;
            if (fresh.size() % 4 != 0 &&
                std::memcmp(fresh.data() + fresh.size() / 4 * 4, stored.data() + fresh.size() / 4 * 4,
                            fresh.size() % 4) != 0)
                ++bad;
        }
        if (bad != 0) {
            ++stats_.verify_bad_jobs;
            stats_.verify_bad_words += bad;
        }
    }

    // Entries not used for `idle` swaps go.
    void sweep(uint64_t swap, uint64_t idle) {
        for (auto it = map_.begin(); it != map_.end();) {
            if (it->second.swap + idle < swap) {
                if (last_ == &it->second) last_ = nullptr;
                bytes_ -= it->second.bytes;
                it = map_.erase(it);
                ++stats_.dropped;
            } else {
                ++it;
            }
        }
    }
    size_t size() const { return map_.size(); }
    size_t bytes() const { return bytes_; }
    const Stats& stats() const { return stats_; }
    void reset_stats() { stats_ = {}; }

private:
    struct Entry {
        Shape shape;
        std::vector<uint32_t> uni;
        std::vector<Range> inputs;
        std::vector<uint32_t> gens;
        std::vector<uint8_t> out;
        uint64_t swap{}, stored{};
        size_t bytes{};
    };
    void erase(typename std::unordered_map<uint64_t, Entry>::iterator it) {
        if (last_ == &it->second) last_ = nullptr;
        bytes_ -= it->second.bytes;
        map_.erase(it);
    }
    Probe& miss(Probe& p, Miss why) {
        p.why = why;
        ++stats_.misses[why];
        last_ = nullptr;
        return p;
    }
    size_t max_entries_, max_bytes_, bytes_{};
    uint64_t max_age_;
    std::unordered_map<uint64_t, Entry> map_;
    std::vector<uint8_t> scratch_;
    const Entry* last_{};
    Stats stats_;
};

}  // namespace soreuse
}  // namespace nwii::runtime
