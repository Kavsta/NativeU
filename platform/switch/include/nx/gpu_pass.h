#pragma once
// nxgpu NWIIU_NX_GPU_PASS=1 (default off, diag): per-pass GPU cost map. Every render/compute pass carries two
// end-of-pipe timestamps (begin = after the pass's barrier, end = at SDL_EndGPU*Pass); at retire the pair becomes
// one sample keyed by the pass label (render-target size, colour format, target count, depth, first fragment shader
// key). The aggregator sums GPU ns, draws and pass count per label; the bench window logs the top rows per frame.
// Pure logic: tests/nx_gpu_pass_test.cpp (synthetic timestamps).
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

namespace nwii::nx::gpupass {

inline bool enabled_from_env(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

struct Key {
    uint32_t w{0}, h{0};
    int32_t fmt{0};       // SDL_GPUTextureFormat of target 0 (depth format when there is no colour target)
    uint8_t ncolors{0};
    bool depth{false}, compute{false};
    uint64_t fs{0};       // code key of the first fragment shader bound in the pass (0 = none / compute)
    bool operator<(const Key& o) const {
        if (w != o.w) return w < o.w;
        if (h != o.h) return h < o.h;
        if (fmt != o.fmt) return fmt < o.fmt;
        if (ncolors != o.ncolors) return ncolors < o.ncolors;
        if (depth != o.depth) return depth < o.depth;
        if (compute != o.compute) return compute < o.compute;
        return fs < o.fs;
    }
};

struct Row {
    Key key{};
    uint64_t ns{0}, draws{0}, passes{0};
};

class Agg {
public:
    static constexpr size_t kMaxRows = 512;  // beyond this, new labels fold into one "other" row
    // begin/end in ns. Ignores empty/inverted pairs (a report not written yet reads 0).
    void add(const Key& k, uint64_t begin, uint64_t end, uint32_t draws) {
        if (begin == 0 || end == 0 || end < begin) { ++bad_; return; }
        const uint64_t d = end - begin;
        auto it = rows_.find(k);
        if (it == rows_.end() && rows_.size() >= kMaxRows) { it = rows_.find(Key{}); if (it == rows_.end()) it = rows_.emplace(Key{}, Row{}).first; }
        else if (it == rows_.end()) { it = rows_.emplace(k, Row{}).first; it->second.key = k; }
        it->second.ns += d;
        it->second.draws += draws;
        ++it->second.passes;
        total_ns_ += d;
        total_passes_ += 1;
    }
    uint64_t total_ns() const { return total_ns_; }
    uint64_t passes() const { return total_passes_; }
    uint64_t bad() const { return bad_; }
    size_t rows() const { return rows_.size(); }
    // Rows by GPU ns, descending (ties: more passes first, then key order, so output is deterministic).
    std::vector<Row> top(size_t n) const {
        std::vector<Row> v;
        v.reserve(rows_.size());
        for (const auto& kv : rows_) v.push_back(kv.second);
        std::sort(v.begin(), v.end(), [](const Row& a, const Row& b) {
            if (a.ns != b.ns) return a.ns > b.ns;
            if (a.passes != b.passes) return a.passes > b.passes;
            return a.key < b.key;
        });
        if (v.size() > n) v.resize(n);
        return v;
    }
    void reset() { rows_.clear(); total_ns_ = total_passes_ = bad_ = 0; }

private:
    std::map<Key, Row> rows_;
    uint64_t total_ns_{0}, total_passes_{0}, bad_{0};
};

// "1280x720 f=18 c=1 D fs=00ab12cd 3.21ms/f x2.0 d=41.0"  (per-frame figures; frames >= 1)
inline std::string label(const Row& r, double frames) {
    char b[160];
    const double fr = frames < 1.0 ? 1.0 : frames;
    if (r.key.w == 0 && r.key.h == 0 && r.passes != 0 && r.key.fs == 0 && !r.key.compute && r.key.ncolors == 0 && !r.key.depth)
        std::snprintf(b, sizeof b, "other %.2fms/f x%.1f d=%.1f", double(r.ns) / 1e6 / fr, double(r.passes) / fr, double(r.draws) / fr);
    else
        std::snprintf(b, sizeof b, "%s%ux%u f=%d c=%u%s fs=%08llx %.2fms/f x%.1f d=%.1f", r.key.compute ? "CS " : "", r.key.w, r.key.h,
                      r.key.fmt, unsigned(r.key.ncolors), r.key.depth ? " D" : "", static_cast<unsigned long long>(r.key.fs & 0xffffffffu),
                      double(r.ns) / 1e6 / fr, double(r.passes) / fr, double(r.draws) / fr);
    return b;
}

// One log body: "pass_ms_f=.. passes_f=.. rows=N bad=B | 1: <label> | 2: <label> ..."
inline std::string report(const Agg& a, double frames, size_t top_n) {
    const double fr = frames < 1.0 ? 1.0 : frames;
    char b[128];
    std::snprintf(b, sizeof b, "pass_ms_f=%.2f passes_f=%.1f rows=%zu bad=%llu", double(a.total_ns()) / 1e6 / fr,
                  double(a.passes()) / fr, a.rows(), static_cast<unsigned long long>(a.bad()));
    std::string s = b;
    size_t i = 1;
    for (const Row& r : a.top(top_n)) { s += " | " + std::to_string(i++) + ": " + label(r, fr); }
    return s;
}

}  // namespace nwii::nx::gpupass
