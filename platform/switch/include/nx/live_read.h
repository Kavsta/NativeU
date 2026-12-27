#pragma once
// nxlive (2026-12-26) NWIIU_NX_LIVE_READ=off|verify|on (default off; Switch only). swhdadopt path B step 1.
// Today the guest (main) thread copies every by-reference input of a queued draw into the snapshot arena
// (stage 2c/2d: uniform blocks, index data, vertex ranges, texture / sampler / target descriptors) so the render
// thread never reads guest memory that the guest may have rewritten meanwhile (~6.5 ms/f on HW). SwitchWakerHD
// reads guest memory live on its render thread and uses GX2DrawDone / frame end as the only sync point.
//   verify: no behaviour change. When the render thread starts a queued command it compares every captured range
//           (arena bytes) with the LIVE guest bytes at the same address, per class: identical / differs, bytes,
//           and for differing ranges whether a GX2DrawDone or a swap of the guest passed between capture and
//           render, the frame phase at capture (DrawDones already called in that frame) and the first / last
//           differing byte. One `nxlive:` line every 300 swaps + up to 4 sample lines of differing ranges.
//   on (experimental): classes in NWIIU_NX_LIVE_READ_KINDS (default ublock,index,vertex) are NOT copied on main;
//           the render thread reads them live (the renderer already reads anything outside a copied range live).
//           Such a command is a DrawDone blocker (ddfast kLiveRead), so GX2DrawDone waits until it executed:
//           exactly SwitchWakerHD's sync model. Everything else keeps its copy. The render thread uploads what it
//           reads into deko3d memory as before (no GPU read of guest memory), so the existing pool / flush rules
//           apply unchanged; CPU cores are coherent for the guest window.
//   gen (nxlive2): like on, but a range is read live only when its nxgen write generation (write_gen.h page
//           generation, bumped by DCFlush / GX2Invalidate / host writes) has not moved since the guest's last
//           GX2DrawDone, and none of its pages is "hot". Everything else keeps the main-side path (nxgen store /
//           copy). Hot pages = pages captured twice in one DrawDone interval with a newer generation the second
//           time (rings such as a per-frame vertex ring reused within the frame), plus pages where the render
//           thread found the generation moved between capture and execute ("late" writes, counted). Kinds:
//           NWIIU_NX_LIVE_READ_KINDS, default for gen = ublock,vertex (index stays on the nxgen store: its scan
//           memo is keyed by the store's generation, a live index read would re-scan every draw).
// NWIIU_NX_LIVE_COST=1 (any mode, also off): guest-thread copy cost: stage 2c/2d memcpy time + bytes + ranges per
//           kind, whole capture time, gen decisions. One `nxcopy:` line per 300 swaps.
// Pure (host-testable).
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string_view>

namespace nwii::nx::live {

enum class Mode : uint8_t { off, verify, on, gen };
inline Mode parse_mode(const char* v) {
    if (v == nullptr) return Mode::off;
    const std::string_view s(v);
    if (s == "verify" || s == "v") return Mode::verify;
    if (s == "on" || s == "1") return Mode::on;
    if (s == "gen" || s == "g") return Mode::gen;
    return Mode::off;
}
inline const char* mode_name(Mode m) {
    return m == Mode::verify ? "verify" : m == Mode::on ? "on" : m == Mode::gen ? "gen" : "off";
}

// Same numbering as rthread::SnapKind (tex 0, sampler 1, block 2, index 3, vertex 4) + target descriptors.
enum Kind : uint8_t { kTex = 0, kSampler, kUblock, kIndex, kVertex, kTarget, kKinds, kUnknown = 0xFF };
inline const char* kind_name(uint32_t k) {
    static constexpr const char* n[kKinds] = {"tex", "smp", "ublock", "index", "vertex", "target"};
    return k < kKinds ? n[k] : "other";
}
inline uint32_t bit(uint32_t k) { return k < kKinds ? 1u << k : 0u; }
constexpr uint32_t kDefaultOnKinds = (1u << kUblock) | (1u << kIndex) | (1u << kVertex);
constexpr uint32_t kDefaultGenKinds = (1u << kUblock) | (1u << kVertex);

// "ublock,index,vertex,tex,smp" (also "all", "none"); null/empty = default. Unknown names are ignored.
// Targets are never skipped (their copies feed the surface path), so "target" is not accepted.
inline uint32_t parse_kinds(const char* v, uint32_t fallback = kDefaultOnKinds) {
    if (v == nullptr || v[0] == '\0') return fallback;
    uint32_t m = 0;
    std::string_view s(v);
    while (!s.empty()) {
        const size_t c = s.find(',');
        const std::string_view t = s.substr(0, c);
        if (t == "all") m |= bit(kTex) | bit(kSampler) | bit(kUblock) | bit(kIndex) | bit(kVertex);
        else if (t == "none") m = 0;
        else if (t == "tex") m |= bit(kTex);
        else if (t == "smp" || t == "sampler") m |= bit(kSampler);
        else if (t == "ublock" || t == "uniform") m |= bit(kUblock);
        else if (t == "index") m |= bit(kIndex);
        else if (t == "vertex") m |= bit(kVertex);
        if (c == std::string_view::npos) break;
        s.remove_prefix(c + 1);
    }
    return m;
}

// Guest thread, on: true = do not copy this range (the render thread reads it live).
inline bool skip_copy(Mode m, uint32_t kinds, uint32_t kind) { return m == Mode::on && (kinds & bit(kind)) != 0; }
// Guest thread, gen: this kind is a candidate for the generation gate.
inline bool gen_candidate(Mode m, uint32_t kinds, uint32_t kind) {
    return m == Mode::gen && (kinds & bit(kind)) != 0;
}

// gen: one range read live instead of copied (render thread checks its generation at execute).
struct SkipRange {
    uint32_t address{}, size{}, gen{};
    uint8_t kind{kUnknown};
};

// gen: the generation gate. Guest thread calls on_drawdone / decide; mark_hot / hot are safe from any thread
// (relaxed atomics; a lost or torn slot only makes a page copy again or read live once more, and the render-side
// late check counts the second case).
class GenGate {
public:
    static constexpr uint32_t kHotSlots = 2048, kSeenSlots = 4096, kMaxPages = 64;
    enum Why : uint8_t { kSkip = 0, kChanged, kHot, kWide, kNoDrawDone, kWhys };
    static const char* why_name(int w) {
        static constexpr const char* n[kWhys] = {"live", "changed", "hot", "wide", "nodd"};
        return w >= 0 && w < kWhys ? n[w] : "?";
    }

    // Guest thread, GX2DrawDone: generation clock now (write_gen Map::now()).
    void on_drawdone(uint32_t gen_now) {
        dd_gen_ = gen_now;
        ++dd_;
    }
    uint32_t dd_gen() const { return dd_gen_; }
    uint32_t drawdones() const { return dd_; }

    // Guest thread: range [address, address + size) with write generation `g` (Map::range_gen, read now).
    Why decide(uint32_t address, uint64_t size, uint32_t g) {
        if (size == 0) return kChanged;
        const uint64_t end = uint64_t{address} + size;
        const uint32_t first = address >> 12;
        const uint32_t last = static_cast<uint32_t>((end > (uint64_t{1} << 32) ? (uint64_t{1} << 32) : end) - 1) >> 12;
        // ring learning (first page): captured earlier in this interval with an older generation = rewritten
        // inside the interval after a capture. Such pages always keep their copy from now on.
        Seen& s = seen_[first % kSeenSlots];
        if (s.page == first + 1 && s.dd == dd_ && g > s.gen && dd_ != 0) mark_range(first, last);
        s = {first + 1, dd_, g};
        if (dd_ == 0) return kNoDrawDone;
        if (last - first + 1 > kMaxPages) return kWide;
        for (uint32_t p = first; p <= last; ++p)
            if (hot(p)) return kHot;
        if (g > dd_gen_) return kChanged;
        return kSkip;
    }
    bool hot(uint32_t page) const { return hot_[page % kHotSlots].load(std::memory_order_relaxed) == page + 1; }
    void mark_hot(uint32_t page) {
        if (hot_[page % kHotSlots].exchange(page + 1, std::memory_order_relaxed) != page + 1)
            marks_.fetch_add(1, std::memory_order_relaxed);
    }
    void mark_range(uint32_t first, uint32_t last) {
        for (uint32_t p = first; p <= last && p - first < kMaxPages; ++p) mark_hot(p);
    }
    void mark_range_bytes(uint32_t address, uint32_t size) {
        if (size == 0) return;
        mark_range(address >> 12, static_cast<uint32_t>((uint64_t{address} + size - 1) >> 12));
    }
    // Render thread, at execute: a skipped range whose generation moved since capture was written meanwhile.
    static bool late(const SkipRange& r, uint32_t gen_now) { return gen_now != r.gen; }
    uint64_t marks() const { return marks_.load(std::memory_order_relaxed); }

private:
    struct Seen {
        uint32_t page{}, dd{}, gen{};
    };
    uint32_t dd_gen_{}, dd_{};
    std::array<Seen, kSeenSlots> seen_{};
    std::array<std::atomic<uint32_t>, kHotSlots> hot_{};
    std::atomic<uint64_t> marks_{};
};

// NWIIU_NX_LIVE_COST: guest-thread copy cost + gen decisions; late writes come from the render thread.
struct CopyCost {
    // guest thread
    uint64_t captures{}, capture_ns{}, flush_ns{}, flushes{};
    std::array<uint64_t, kKinds> bytes{}, ranges{};
    std::array<std::array<uint64_t, GenGate::kWhys>, kKinds> why{};
    std::array<uint64_t, kKinds> live_bytes{};
    // render thread
    std::array<std::atomic<uint64_t>, kKinds> late{};

    void note_copy(uint32_t kind, uint32_t size) {
        const uint32_t k = kind < kKinds ? kind : 0;
        bytes[k] += size;
        ++ranges[k];
    }
    void note_why(uint32_t kind, GenGate::Why w, uint32_t size) {
        const uint32_t k = kind < kKinds ? kind : 0;
        ++why[k][w];
        if (w == GenGate::kSkip) live_bytes[k] += size;
    }
    void note_late(uint32_t kind) { late[kind < kKinds ? kind : 0].fetch_add(1, std::memory_order_relaxed); }

    // One line, per-frame figures over `frames`; resets the guest counters and the late counters.
    int line(char* out, size_t cap, uint64_t swap, uint64_t frames, Mode m, uint64_t hot_marks) {
        const double f = frames ? static_cast<double>(frames) : 1.0;
        uint64_t tb = 0, tr = 0;
        for (int k = 0; k < kKinds; ++k) tb += bytes[k], tr += ranges[k];
        int n = std::snprintf(out, cap,
                              "nxcopy: swap=%llu mode=%s captures/f=%.1f capture_us/f=%.1f copy_us/f=%.1f "
                              "copy_KB/f=%.1f ranges/f=%.1f flushes/f=%.1f hot_marks=%llu",
                              static_cast<unsigned long long>(swap), mode_name(m), captures / f,
                              capture_ns / 1000.0 / f, flush_ns / 1000.0 / f, tb / 1024.0 / f, tr / f, flushes / f,
                              static_cast<unsigned long long>(hot_marks));
        for (int k = 0; k < kKinds && n > 0 && static_cast<size_t>(n) < cap; ++k) {
            uint64_t w = 0;
            for (int i = 0; i < GenGate::kWhys; ++i) w += why[k][i];
            const uint64_t lt = late[k].exchange(0, std::memory_order_relaxed);
            if (ranges[k] == 0 && w == 0 && lt == 0) continue;
            n += std::snprintf(out + n, cap - n, " | %s copy=%.1f/f %.1fKB/f", kind_name(k), ranges[k] / f,
                               bytes[k] / 1024.0 / f);
            if (w != 0 && n > 0 && static_cast<size_t>(n) < cap) {
                n += std::snprintf(out + n, cap - n, " gen(");
                for (int i = 0; i < GenGate::kWhys && n > 0 && static_cast<size_t>(n) < cap; ++i)
                    n += std::snprintf(out + n, cap - n, "%s%s=%.1f", i ? " " : "", GenGate::why_name(i),
                                       why[k][i] / f);
                if (n > 0 && static_cast<size_t>(n) < cap)
                    n += std::snprintf(out + n, cap - n, ") live_KB/f=%.1f late=%llu", live_bytes[k] / 1024.0 / f,
                                       static_cast<unsigned long long>(lt));
            } else if (lt != 0 && n > 0 && static_cast<size_t>(n) < cap) {
                n += std::snprintf(out + n, cap - n, " late=%llu", static_cast<unsigned long long>(lt));
            }
        }
        captures = capture_ns = flush_ns = flushes = 0;
        bytes = {};
        ranges = {};
        why = {};
        live_bytes = {};
        return n;
    }
};

// Where a range was when the guest captured it.
struct CaptureTag {
    uint32_t dd{};     // guest GX2DrawDone count at capture
    uint32_t swap{};   // guest swap count at capture
    uint32_t draw{};   // draws queued in this frame before this one
    uint8_t phase{};   // DrawDones already called in this frame at capture (0..3, 3 = 3+)
};

struct Diff {
    bool same{true};
    uint32_t first{}, last{};  // first / last differing byte (valid when !same)
    uint32_t bytes{};          // differing bytes (counted only when !same)
};
inline Diff compare(const uint8_t* snap, const uint8_t* live, uint32_t size) {
    Diff d;
    if (size == 0 || std::memcmp(snap, live, size) == 0) return d;
    d.same = false;
    uint32_t i = 0;
    while (i < size && snap[i] == live[i]) ++i;
    d.first = i;
    uint32_t j = size;
    while (j > i && snap[j - 1] == live[j - 1]) --j;
    d.last = j - 1;
    for (uint32_t k = i; k < j; ++k) d.bytes += snap[k] != live[k];
    return d;
}

struct Sample {
    uint8_t kind{kUnknown};
    uint32_t address{}, size{}, first{}, last{}, bytes{};
    uint32_t dd_delta{}, swap_delta{}, draw{};
    uint8_t phase{};
};

// Render thread only.
class Stats {
public:
    static constexpr int kClasses = kKinds + 1;  // + unknown ("other")
    static constexpr int kSamples = 4;
    struct Cls {
        uint64_t same{}, differ{}, same_bytes{}, differ_bytes{}, diff_bytes{};
        uint64_t differ_dd{};    // a GX2DrawDone of the guest passed between capture and render
        uint64_t differ_swap{};  // a swap passed
        uint64_t differ_none{};  // neither: the guest rewrote it inside the same DrawDone interval
        uint64_t unreadable{};
    };
    static int cls(uint32_t kind) { return kind < kKinds ? static_cast<int>(kind) : kKinds; }

    void note(uint32_t kind, uint32_t address, uint32_t size, const Diff& d, const CaptureTag& at, uint32_t dd_now,
              uint32_t swap_now) {
        Cls& c = c_[cls(kind)];
        if (d.same) {
            ++c.same;
            c.same_bytes += size;
            return;
        }
        ++c.differ;
        c.differ_bytes += size;
        c.diff_bytes += d.bytes;
        const uint32_t ddd = dd_now - at.dd, sd = swap_now - at.swap;
        if (sd != 0) ++c.differ_swap;
        else if (ddd != 0) ++c.differ_dd;
        else ++c.differ_none;
        ++phase_[at.phase > 3 ? 3 : at.phase];
        if (nsamples_ < kSamples)
            samples_[nsamples_++] = {static_cast<uint8_t>(kind < kKinds ? kind : kUnknown), address, size, d.first,
                                     d.last, d.bytes, ddd, sd, at.draw, at.phase};
    }
    void unreadable(uint32_t kind) { ++c_[cls(kind)].unreadable; }
    void command() { ++commands_; }
    void draw_differs() { ++draws_differ_; }

    const Cls& get(uint32_t kind) const { return c_[cls(kind)]; }
    int samples() const { return nsamples_; }
    const Sample& sample(int i) const { return samples_[i]; }
    uint64_t phase(int p) const { return phase_[p]; }

    // One summary line (per frame figures over `frames`); returns chars written.
    int line(char* out, size_t cap, uint64_t swap, uint64_t frames, Mode m, uint32_t kinds,
             const std::array<uint64_t, kKinds>& skipped, const std::array<uint64_t, kKinds>& skipped_bytes) const {
        const double f = frames ? static_cast<double>(frames) : 1.0;
        int n = std::snprintf(out, cap, "nxlive: swap=%llu mode=%s cmds/f=%.1f draws_differ/f=%.2f",
                              static_cast<unsigned long long>(swap), mode_name(m), commands_ / f, draws_differ_ / f);
        for (int k = 0; k < kClasses && n > 0 && static_cast<size_t>(n) < cap; ++k) {
            const Cls& c = c_[k];
            const uint64_t sk = k < kKinds ? skipped[k] : 0;
            if (c.same + c.differ + c.unreadable + sk == 0) continue;
            n += std::snprintf(out + n, cap - n,
                               " | %s same/f=%.1f (%.1f KB) differ/f=%.2f (%.1f KB, %.2f KB changed) dd=%llu swap=%llu "
                               "none=%llu unread=%llu",
                               k < kKinds ? kind_name(k) : "other", c.same / f, c.same_bytes / 1024.0 / f,
                               c.differ / f, c.differ_bytes / 1024.0 / f, c.diff_bytes / 1024.0 / f,
                               static_cast<unsigned long long>(c.differ_dd),
                               static_cast<unsigned long long>(c.differ_swap),
                               static_cast<unsigned long long>(c.differ_none),
                               static_cast<unsigned long long>(c.unreadable));
            if (sk != 0 && static_cast<size_t>(n) < cap)
                n += std::snprintf(out + n, cap - n, " live/f=%.1f (%.1f KB)", sk / f, skipped_bytes[k] / 1024.0 / f);
        }
        if (n > 0 && static_cast<size_t>(n) < cap)
            n += std::snprintf(out + n, cap - n, " | differ_phase dd0=%llu dd1=%llu dd2=%llu dd3+=%llu kinds=0x%x",
                               static_cast<unsigned long long>(phase_[0]), static_cast<unsigned long long>(phase_[1]),
                               static_cast<unsigned long long>(phase_[2]), static_cast<unsigned long long>(phase_[3]),
                               kinds);
        return n;
    }
    int sample_line(char* out, size_t cap, int i) const {
        const Sample& s = samples_[i];
        return std::snprintf(out, cap,
                             "nxlive-diff: kind=%s addr=%08X size=%u first=%u last=%u changed=%u dd_delta=%u "
                             "swap_delta=%u draw_in_frame=%u phase=dd%u",
                             kind_name(s.kind), s.address, s.size, s.first, s.last, s.bytes, s.dd_delta, s.swap_delta,
                             s.draw, s.phase);
    }
    void reset() { *this = Stats{}; }

private:
    std::array<Cls, kClasses> c_{};
    std::array<uint64_t, 4> phase_{};
    std::array<Sample, kSamples> samples_{};
    int nsamples_{};
    uint64_t commands_{}, draws_differ_{};
};

// Guest-thread frame position (draw index, DrawDones in this frame).
struct FrameClock {
    uint32_t dd{}, swap{}, draw{}, dd_in_frame{};
    void on_drawdone() { ++dd; ++dd_in_frame; }
    void on_swap() { ++swap; draw = 0; dd_in_frame = 0; }
    CaptureTag tag_draw() {
        CaptureTag t{dd, swap, draw, static_cast<uint8_t>(dd_in_frame > 3 ? 3 : dd_in_frame)};
        ++draw;
        return t;
    }
    CaptureTag tag() const { return {dd, swap, draw, static_cast<uint8_t>(dd_in_frame > 3 ? 3 : dd_in_frame)}; }
};

}  // namespace nwii::nx::live
