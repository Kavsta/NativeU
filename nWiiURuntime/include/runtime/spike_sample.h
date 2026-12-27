#pragma once

// lock60b (2026-12-22) NWIIU_SPIKE_SAMPLE=<us> (default off, diagnostic): spike-frame-only host-pc
// sampler of the cooperative guest thread. A sampler thread suspends the host thread that runs the guest
// slices every <us> microseconds (100..20000), reads its pc, lr and the return address of the current
// frame record (fp+8), resumes it and files the sample under the guest thread running at that moment.
// The guest's own frame boundary (GX2SwapScanBuffers on the guest thread) closes a frame: its samples go
// into the "all" histogram and, when the guest frame interval was over NWIIU_SPIKE_SAMPLE_MS (default 20),
// also into the "spike" histogram. The sampled thread never runs sampler code; it only pays the suspend
// (~10-20 us per sample, < 1 % at 2000 us). Chaining and the lean executor loop stay on (unlike
// NWIIU_PC_SAMPLE, which needs per-dispatch publication and halves the guest speed).
// Output (NWIIU_SPIKE_SAMPLE_FILE, default $NWIIU_USER_DIR/spike_sample.txt) is rewritten every 600 guest
// frames and at exit: "# spikesample slide= frames= spike_frames= ..." then rows
// "<S|A> <pc> <lr> <ret> <guest thread> <count> <import pc> <import lr> <spike frame>", "F <frame> <ms>" per spike frame with unslid host addresses; map them offline with
// tools/spike_sample_report.py (nm: recomp_<guest addr> = recompiled guest code; other symbols = runtime).
// macOS only (mach thread_suspend/get_state); a no-op elsewhere. Backend-independent: no renderer code.

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <mutex>
#include <string>
#include <tuple>
#include <vector>

namespace nwii::runtime::spikesample {

struct Sample {
    uint64_t pc = 0, lr = 0, ret = 0;
    uint32_t guest_thread = 0;
    uint32_t import_pc = 0, import_lr = 0;  // guest pc/lr when the guest is inside an HLE import (C000xxxx), else 0
};

struct Key {
    uint64_t pc, lr, ret;
    uint32_t guest_thread, import_pc, import_lr;
    uint32_t frame = 0;  // spike rows: index of the spike frame (F line); all-frame rows: 0
    bool operator<(const Key& o) const {
        return std::tie(pc, lr, ret, guest_thread, import_pc, import_lr, frame) <
               std::tie(o.pc, o.lr, o.ret, o.guest_thread, o.import_pc, o.import_lr, o.frame);
    }
};

// Import range of the Cafe loader (imports are mapped at 0xC0000000+).
inline bool is_import_pc(uint32_t pc) { return pc >= 0xC0000000u; }

// Pure frame accounting (unit-tested): samples of the open frame, closed by the guest swap.
class Accumulator {
public:
    explicit Accumulator(double thresh_ms = 20.0) : thresh_ms_(thresh_ms) {}
    void add(const Sample& s) {
        std::lock_guard<std::mutex> g(mu_);
        if (open_.size() < kMaxOpen) open_.push_back(s);
        else ++dropped_;
    }
    // Closes the open frame. frame_ms <= 0 = first frame (no interval yet): samples are discarded.
    // Returns true when the frame counted as a spike.
    bool close_frame(double frame_ms) {
        std::vector<Sample> taken;
        {
            std::lock_guard<std::mutex> g(mu_);
            taken.swap(open_);
        }
        if (frame_ms <= 0.0) return false;
        const bool spike = frame_ms > thresh_ms_;
        ++frames_;
        if (spike) {
            ++spike_frames_;
            spike_ms_ += frame_ms;
            if (spike_list_.size() < kMaxSpikeFrames) spike_list_.push_back({frames_, frame_ms});
        } else {
            normal_ms_ += frame_ms;
        }
        const bool keep_frame = spike && spike_list_.size() < kMaxSpikeFrames + 1 &&
                                !spike_list_.empty() && spike_list_.back().first == frames_;
        for (const Sample& s : taken) {
            Key k{s.pc, s.lr, s.ret, s.guest_thread, s.import_pc, s.import_lr, 0};
            ++all_[k];
            ++all_samples_;
            if (spike) {
                k.frame = keep_frame ? static_cast<uint32_t>(frames_) : 0;
                ++spike_[k];
                ++spike_samples_;
            }
        }
        return spike;
    }
    uint64_t frames() const { return frames_; }
    uint64_t spike_frames() const { return spike_frames_; }
    uint64_t all_samples() const { return all_samples_; }
    uint64_t spike_samples() const { return spike_samples_; }
    uint64_t dropped() const { return dropped_; }
    double thresh_ms() const { return thresh_ms_; }
    const std::map<Key, uint64_t>& all() const { return all_; }
    const std::map<Key, uint64_t>& spike() const { return spike_; }
    // Text report (addresses minus slide).
    std::string report(uint64_t slide, uint32_t us) const {
        std::string out;
        char b[256];
        std::snprintf(b, sizeof b,
                      "# spikesample slide=%llx us=%u thresh_ms=%.1f frames=%llu spike_frames=%llu spike_ms=%.1f "
                      "normal_ms=%.1f samples=%llu spike_samples=%llu dropped=%llu\n",
                      static_cast<unsigned long long>(slide), us, thresh_ms_,
                      static_cast<unsigned long long>(frames_), static_cast<unsigned long long>(spike_frames_),
                      spike_ms_, normal_ms_, static_cast<unsigned long long>(all_samples_),
                      static_cast<unsigned long long>(spike_samples_), static_cast<unsigned long long>(dropped_));
        out += b;
        const auto rows = [&](char tag, const std::map<Key, uint64_t>& h) {
            for (const auto& [k, n] : h) {
                std::snprintf(b, sizeof b, "%c %llx %llx %llx %08X %llu %08X %08X %u\n", tag,
                              static_cast<unsigned long long>(k.pc ? k.pc - slide : 0),
                              static_cast<unsigned long long>(k.lr ? k.lr - slide : 0),
                              static_cast<unsigned long long>(k.ret ? k.ret - slide : 0), k.guest_thread,
                              static_cast<unsigned long long>(n), k.import_pc, k.import_lr, k.frame);
                out += b;
            }
        };
        for (const auto& [frame, ms] : spike_list_) {
            std::snprintf(b, sizeof b, "F %llu %.2f\n", static_cast<unsigned long long>(frame), ms);
            out += b;
        }
        rows('S', spike_);
        rows('A', all_);
        return out;
    }

private:
    static constexpr size_t kMaxOpen = 4096;  // a 4 s frame at 1 ms
    static constexpr size_t kMaxSpikeFrames = 4096;  // per-frame rows beyond this fold into frame 0
    std::vector<std::pair<uint64_t, double>> spike_list_;  // (frame index, ms)
    double thresh_ms_;
    std::mutex mu_;
    std::vector<Sample> open_;
    std::map<Key, uint64_t> all_, spike_;
    uint64_t frames_ = 0, spike_frames_ = 0, all_samples_ = 0, spike_samples_ = 0, dropped_ = 0;
    double spike_ms_ = 0, normal_ms_ = 0;
};

// "<us>" 100..20000, else 0 (off).
inline uint32_t parse_us(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    char* end = nullptr;
    const long x = std::strtol(v, &end, 10);
    return (end != v && *end == '\0' && x >= 100 && x <= 20000) ? static_cast<uint32_t>(x) : 0;
}
inline double parse_thresh(const char* v) {
    if (v == nullptr || v[0] == '\0') return 20.0;
    char* end = nullptr;
    const double x = std::strtod(v, &end);
    return (end != v && *end == '\0' && x >= 1.0 && x <= 1000.0) ? x : 20.0;
}

// Process-wide on/off, cached (one load when off).
bool configured();
// Executor::run_slice: the guest thread now running on this host thread (registers the host thread once).
// pc/lr point at the running CPUContext's pc and lr (read while the thread is suspended: exact inside
// imports, where the executor set pc; stale inside chained recompiled code, so kept only for imports).
void on_slice(uint32_t guest_thread, const uint32_t* pc = nullptr, const uint32_t* lr = nullptr);
// lock60c NWIIU_SPIKE_SAMPLE_RT=1 (with NWIIU_SPIKE_SAMPLE): the render thread (the host thread that consumes the
// render ring, gx2.main_service) is sampled too, every period, whether busy or waiting; its rows carry guest
// thread kRenderThread and are filed under the open guest frame (so a guest spike frame shows what the render
// thread did meanwhile). Called by the render thread before each service call; registers it once.
inline constexpr uint32_t kRenderThread = 0xFFFFFFFEu;
bool rt_wanted(const char* v);
void on_render_service();
// GX2SwapScanBuffers (guest thread): close the guest frame.
void on_guest_swap();
// Current report text ("" when off); tests and the 600-frame rewrite.
std::string report_now();

}  // namespace nwii::runtime::spikesample
