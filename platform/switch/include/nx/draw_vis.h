#pragma once
// nxvis NWIIU_NX_DRAW_VIS=profile (default off; counters only, draws nothing differently): which draws put nothing
// on a target. After every draw the shim writes two GPU reports (clipper output primitives, samples passed; both
// cumulative), so a draw's value is the difference to the previous record of its command buffer. Per pass class
// (size, format, colour count, depth) every 300 frames:
//   clip0   no primitive left the clipper (off screen / degenerate); clip_valid=0 when the counter reads nothing
//   samp0   no sample passed (hidden, off screen, or no coverage);  both0 = both
//   dead    state alone cannot write a target (colour masks 0 and no depth / stencil write, or both faces culled)
//   prefix  draws of a pass before the first one that differs from the same pass (class + ordinal) of the previous
//           frame. An UNDERCOUNT: vertex data in transient slabs gets a new address each frame.
//   clip0_stable% / samp0_stable%   of the clip0 / samp0 draws whose (pipeline, count, first) was drawn in the
//           previous frame, the share that had the same verdict there
// Pure logic: tests/nx_draw_vis_test.cpp.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "nx/uniform_hash.h"

namespace nwii::nx::drawvis {

inline bool enabled_from_env(const char* v) { return v != nullptr && std::strcmp(v, "profile") == 0; }

inline constexpr uint32_t kMaxDraws = 2048, kMaxPasses = 256;       // per command buffer
inline constexpr uint32_t kReportBytes = 16;                         // {u64 value, u64 timestamp}
inline constexpr uint32_t kRecordBytes = 2 * kReportBytes;           // clipper, samples
inline constexpr uint32_t kBlockBytes = (kMaxDraws + kMaxPasses) * kRecordBytes;
inline constexpr uint32_t kFramesPerLine = 300;

// Record indices of one command buffer's block.
class RecordBlock {
public:
    void reset() { used_ = passes_ = draws_ = overflow_ = 0; open_ = false; }
    int base() {  // at a pass begin
        open_ = passes_ < kMaxPasses;
        if (!open_) return -1;
        ++passes_;
        return int(used_++);
    }
    int draw() {
        if (!open_ || draws_ >= kMaxDraws) { ++overflow_; return -1; }
        ++draws_;
        return int(used_++);
    }
    uint32_t overflow() const { return overflow_; }

private:
    uint32_t used_{0}, passes_{0}, draws_{0}, overflow_{0};
    bool open_{false};
};

enum class Counter { clipper, samples };

// emit(counter, byte offset in the block) for both reports of record `index` (< 0 = no record).
template <class Emit>
inline void emit_record(int index, Emit&& emit) {
    if (index < 0) return;
    emit(Counter::clipper, uint64_t(index) * kRecordBytes);
    emit(Counter::samples, uint64_t(index) * kRecordBytes + kReportBytes);
}

inline uint32_t delta(uint64_t before, uint64_t after) { return uint32_t(after) - uint32_t(before); }

struct DeadIn {
    uint32_t targets{0};
    uint32_t color_masks{0xFFFFFFFFu};  // 4 bits per target
    bool depth_target{false}, depth_test{false}, depth_write{false};
    bool stencil_test{false}, stencil_ops_keep{true};
    uint8_t stencil_write_mask{0xFF};
    bool cull_both{false}, triangles{true}, raster_off{false};
};
inline bool dead_state(const DeadIn& d) {
    if (d.raster_off || (d.cull_both && d.triangles)) return true;
    const uint32_t used = d.targets >= 8 ? 0xFFFFFFFFu : (1u << (d.targets * 4)) - 1u;
    const bool color = (d.color_masks & used) != 0;
    const bool depth = d.depth_target && d.depth_test && d.depth_write;
    const bool stencil = d.depth_target && d.stencil_test && d.stencil_write_mask != 0 && !d.stencil_ops_keep;
    return !color && !depth && !stencil;
}

// Everything bound that a draw reads, as words (content hashes for uniforms, handles / addresses for the rest).
struct State {
    std::array<std::array<uint64_t, 16>, 2> uni{};  // [stage][slot]; survives a pass
    struct Vtx { uint64_t addr{0}, size{0}; };
    std::array<Vtx, 16> vtx{};
    uint64_t idx{0};
    std::array<std::array<uint32_t, 32>, 2> tex{};
    std::array<uint64_t, 5> dyn{};  // viewport, scissor, blend constants, stencil reference
    void reset_pass() { vtx = {}; idx = 0; tex = {}; dyn = {}; }
};
struct DrawArgs {
    bool indexed{false};
    uint32_t count{0}, instances{0}, first{0};
    int32_t base_vertex{0};
    uint32_t first_instance{0};
};
inline uint64_t chain_hash(const State& s, uint64_t pipeline, const DrawArgs& a) {
    const uint64_t head[5] = {pipeline, uint64_t{a.count} | uint64_t{a.instances} << 32,
                              uint64_t{a.first} | uint64_t{uint32_t(a.base_vertex)} << 32,
                              uint64_t{a.first_instance} | uint64_t{a.indexed} << 32, s.idx};
    uint64_t h = uhash::hash(head, sizeof head);
    h = uhash::hash(s.uni.data(), sizeof s.uni, h);
    h = uhash::hash(s.vtx.data(), sizeof s.vtx, h);
    h = uhash::hash(s.tex.data(), sizeof s.tex, h);
    return uhash::hash(s.dyn.data(), sizeof s.dyn, h);
}

struct Draw {
    uint64_t chain{0}, pipeline{0};
    uint32_t count{0}, first{0};
    bool dead{false};
};
struct ClassKey {
    uint32_t w{0}, h{0};
    int32_t fmt{0};
    uint8_t ncolors{0};
    bool depth{false};
    bool operator<(const ClassKey& o) const {
        return std::tie(w, h, fmt, ncolors, depth) < std::tie(o.w, o.h, o.fmt, o.ncolors, o.depth);
    }
};
struct Pass {
    uint64_t frame{0};
    ClassKey cls{};
    std::vector<Draw> draws;  // only draws that have a record
};
struct Row {
    uint64_t passes{0}, draws{0}, clip0{0}, samp0{0}, both0{0}, dead{0}, prefix{0};
    uint64_t clip0_seen{0}, clip0_stable{0}, samp0_seen{0}, samp0_stable{0};
    void add(const Row& o) {
        passes += o.passes; draws += o.draws; clip0 += o.clip0; samp0 += o.samp0; both0 += o.both0;
        dead += o.dead; prefix += o.prefix; clip0_seen += o.clip0_seen; clip0_stable += o.clip0_stable;
        samp0_seen += o.samp0_seen; samp0_stable += o.samp0_stable;
    }
};

// Fed at retire, in submit order. clip[i] / samp[i] belong to pass.draws[i].
class Census {
public:
    // Returns the report (one line per class, '\n' separated) when this pass starts a new window, else "".
    std::string add(Pass&& pass, const std::vector<uint32_t>& clip, const std::vector<uint32_t>& samp) {
        std::string line;
        if (pass.frame != frame_) {
            if (frames_ >= kFramesPerLine) {
                line = report();
                rows_.clear();
                frames_ = 0;
                overflow_ = 0;
                clip_total_ = 0;
            }
            if (pass.frame == frame_ + 1) prev_.swap(cur_);
            else prev_.clear();
            cur_.clear();
            frame_ = pass.frame;
            ++frames_;
        }
        Row& r = rows_[pass.cls];
        ++r.passes;
        auto& seq = cur_[pass.cls];
        const size_t ordinal = seq.size();
        std::vector<uint64_t> chains;
        chains.reserve(pass.draws.size());
        for (const Draw& d : pass.draws) chains.push_back(d.chain);
        if (const auto it = prev_.find(pass.cls); it != prev_.end() && ordinal < it->second.size()) {
            const auto& was = it->second[ordinal];
            size_t k = 0;
            while (k < was.size() && k < chains.size() && was[k] == chains[k]) ++k;
            r.prefix += k;
        }
        seq.push_back(std::move(chains));
        for (size_t i = 0; i < pass.draws.size(); ++i) {
            const Draw& d = pass.draws[i];
            const bool c0 = i < clip.size() && clip[i] == 0, s0 = i < samp.size() && samp[i] == 0;
            if (i < clip.size()) clip_total_ += clip[i];
            ++r.draws;
            r.clip0 += c0;
            r.samp0 += s0;
            r.both0 += c0 && s0;
            r.dead += d.dead;
            const uint64_t words[2] = {d.pipeline, uint64_t{d.count} | uint64_t{d.first} << 32};
            const uint64_t key = uhash::hash(words, sizeof words) | 1;
            Verdict& v = verdicts_[key % verdicts_.size()];
            if (v.key == key && v.frame == pass.frame) continue;  // one verdict per key and frame
            if (v.key == key && v.frame + 1 == pass.frame) {
                if (c0) { ++r.clip0_seen; r.clip0_stable += v.clip0; }
                if (s0) { ++r.samp0_seen; r.samp0_stable += v.samp0; }
            }
            v = {key, pass.frame, c0, s0};
        }
        return line;
    }
    void overflow(uint32_t n) { overflow_ += n; }
    Row totals() const {
        Row t;
        for (const auto& kv : rows_) t.add(kv.second);
        return t;
    }

private:
    std::string report() const {
        std::vector<std::pair<ClassKey, Row>> rows(rows_.begin(), rows_.end());
        std::stable_sort(rows.begin(), rows.end(),
                         [](const auto& a, const auto& b) { return a.second.draws > b.second.draws; });
        std::string out;
        char cls[64];
        const size_t shown = std::min<size_t>(rows.size(), 12);
        for (size_t i = 0; i < shown; ++i) {
            const ClassKey& k = rows[i].first;
            std::snprintf(cls, sizeof cls, "%ux%u f=%d c=%u%s", k.w, k.h, k.fmt, unsigned(k.ncolors),
                          k.depth ? " D" : "");
            out += line_of(cls, rows[i].second) + "\n";
        }
        out += line_of("total", totals());
        return out;
    }
    std::string line_of(const char* cls, const Row& r) const {
        const double f = frames_ == 0 ? 1.0 : double(frames_);
        const auto pct = [](uint64_t a, uint64_t b) { return b == 0 ? 0.0 : 100.0 * double(a) / double(b); };
        char b[400];
        std::snprintf(b, sizeof b,
                      "nxvis: swap=%llu class=%s passes/f=%.2f draws/f=%.1f clip0/f=%.1f samp0/f=%.1f both0/f=%.1f "
                      "dead/f=%.1f prefix/f=%.1f prefix%%=%.1f clip0_stable%%=%.1f samp0_stable%%=%.1f overflow=%llu "
                      "clip_valid=%d (prefix is an undercount)",
                      static_cast<unsigned long long>(frame_), cls, double(r.passes) / f, double(r.draws) / f,
                      double(r.clip0) / f, double(r.samp0) / f, double(r.both0) / f, double(r.dead) / f,
                      double(r.prefix) / f, pct(r.prefix, r.draws), pct(r.clip0_stable, r.clip0_seen),
                      pct(r.samp0_stable, r.samp0_seen), static_cast<unsigned long long>(overflow_),
                      clip_total_ != 0 ? 1 : 0);
        return b;
    }
    struct Verdict {
        uint64_t key{0}, frame{0};
        bool clip0{false}, samp0{false};
    };
    std::array<Verdict, 4096> verdicts_{};
    std::map<ClassKey, Row> rows_;
    std::map<ClassKey, std::vector<std::vector<uint64_t>>> cur_, prev_;
    uint64_t frame_{0}, overflow_{0}, clip_total_{0};
    uint32_t frames_{0};
};

}  // namespace nwii::nx::drawvis
