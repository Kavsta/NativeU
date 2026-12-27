#pragma once
// nxbest3 (2026-12-22): on-console sampling profiler, pure part (unit tested in tests/nx_prof_hist_test.cpp).
// nx_prof.cpp samples the guest and render threads' PC about 1000 times a second (svcSetThreadActivity pause,
// svcGetThreadContext3, resume) into one PcHist per thread and writes the top PCs every N swaps as TSV rows:
//   #window <swap> <samples guest> <samples render> <ms between dumps>
//   #ticks <thread> <cpu ms in the window>              (InfoType_ThreadTickCount delta)
//   <thread>\t0x<pc - module base>\t<count>\t<permille>
// tools/nx_prof_sym.py symbolises the offsets against the NRO's .elf (link base 0) and sums by function.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <vector>

namespace nwii::nx::prof {

// Fixed-size open-addressing PC -> count table. Samples that find no free slot go to `dropped`.
class PcHist {
public:
    explicit PcHist(size_t slots = 8192) : keys_(round_up(slots), 0), counts_(keys_.size(), 0) {}
    void add(uint64_t pc) {
        ++samples_;
        if (pc == 0) {
            ++zero_;
            return;
        }
        const size_t mask = keys_.size() - 1;
        size_t i = static_cast<size_t>((pc >> 2) * 0x9E3779B97F4A7C15ull >> 20) & mask;
        for (size_t probe = 0; probe < 32; ++probe, i = (i + 1) & mask) {
            if (keys_[i] == pc) {
                ++counts_[i];
                return;
            }
            if (keys_[i] == 0) {
                keys_[i] = pc;
                counts_[i] = 1;
                return;
            }
        }
        ++dropped_;
    }
    struct Entry {
        uint64_t pc;
        uint32_t count;
    };
    std::vector<Entry> top(size_t n) const {
        std::vector<Entry> all;
        for (size_t i = 0; i < keys_.size(); ++i)
            if (keys_[i] != 0) all.push_back({keys_[i], counts_[i]});
        std::sort(all.begin(), all.end(), [](const Entry& a, const Entry& b) {
            return a.count != b.count ? a.count > b.count : a.pc < b.pc;
        });
        if (all.size() > n) all.resize(n);
        return all;
    }
    void clear() {
        std::fill(keys_.begin(), keys_.end(), 0);
        std::fill(counts_.begin(), counts_.end(), 0);
        samples_ = zero_ = dropped_ = 0;
    }
    uint64_t samples() const { return samples_; }
    uint64_t dropped() const { return dropped_; }
    uint64_t zero() const { return zero_; }

private:
    static size_t round_up(size_t n) {
        size_t p = 64;
        while (p < n) p <<= 1;
        return p;
    }
    std::vector<uint64_t> keys_;
    std::vector<uint32_t> counts_;
    uint64_t samples_{}, zero_{}, dropped_{};
};

// One TSV row per top PC: thread name, PC relative to `base` (PCs below base are written absolute with a '!'),
// count, share of the thread's samples in permille. Returns the rows written.
inline size_t write_rows(std::FILE* f, const char* thread, const PcHist& h, uint64_t base, size_t n) {
    const auto top = h.top(n);
    const uint64_t total = h.samples() ? h.samples() : 1;
    for (const auto& e : top) {
        if (e.pc >= base) {
            std::fprintf(f, "%s\t0x%llx\t%u\t%llu\n", thread, static_cast<unsigned long long>(e.pc - base), e.count,
                         static_cast<unsigned long long>(uint64_t{e.count} * 1000 / total));
        } else {
            std::fprintf(f, "%s\t!0x%llx\t%u\t%llu\n", thread, static_cast<unsigned long long>(e.pc), e.count,
                         static_cast<unsigned long long>(uint64_t{e.count} * 1000 / total));
        }
    }
    return top.size();
}

// NWIIU_NX_PROF=1 (on), NWIIU_NX_PROF_HZ (default 1000, 50..4000), NWIIU_NX_PROF_EVERY swaps (default 300).
inline bool enabled(const char* v) { return v != nullptr && v[0] == '1'; }
inline uint32_t sample_hz(const char* v) {
    if (v == nullptr) return 1000;
    const long n = std::strtol(v, nullptr, 10);
    return n < 50 ? 50u : n > 4000 ? 4000u : static_cast<uint32_t>(n);
}
// nxover: NWIIU_NX_PROF_ROWS = top PCs written per guest window (default 1000, 50..16384; the render thread gets a
// quarter). Guest time spreads over thousands of generated functions: 200 rows covered too little of it to sum.
inline size_t guest_rows(const char* v) {
    if (v == nullptr) return 1000;
    const long n = std::strtol(v, nullptr, 10);
    return n < 50 ? 50u : n > 16384 ? 16384u : static_cast<size_t>(n);
}
// nxover: NWIIU_NX_PROF_LR=1 also histograms the guest thread's LR (x30): for a leaf helper (the paged-store
// accessors, a veneer) that is its caller, so the generated function paying for an access shows up by name.
inline bool lr_enabled(const char* v) { return v != nullptr && (v[0] == '1' || v[0] == '2'); }
// nxrcpu: NWIIU_NX_PROF_LR=2 adds the render thread's LR ("render_lr" rows): the render thread's top leaf is
// memcpy/memmove (hw22 hub: 42 % of its non-wait samples), whose LR names the copying caller.
inline bool render_lr_enabled(const char* v) { return v != nullptr && v[0] == '2'; }
// " dropped=<g>/<r> zero=<g>/<r>" appended to the #window line (table overflow / PC 0 samples).
inline int window_extra(char* buf, size_t n, const PcHist& g, const PcHist& r) {
    return std::snprintf(buf, n, " dropped=%llu/%llu zero=%llu/%llu", static_cast<unsigned long long>(g.dropped()),
                         static_cast<unsigned long long>(r.dropped()), static_cast<unsigned long long>(g.zero()),
                         static_cast<unsigned long long>(r.zero()));
}
inline uint32_t every_swaps(const char* v) {
    if (v == nullptr) return 300;
    const long n = std::strtol(v, nullptr, 10);
    return n < 30 ? 30u : static_cast<uint32_t>(n);
}


// nxc0prof: the c0 worker (the host thread of Cafe core 0; with NWIIU_GUEST_CORES=2 it also runs Cafe core 2) is
// sampled like the guest thread: "cafe0" rows, "cafe0_lr" with NWIIU_NX_PROF_LR, "#ticks cafe0". Cafe core 1's
// worker is the guest main thread ("guest" rows). The cooperative scheduler has no c0 worker: no cafe0 rows.
inline constexpr const char* kC0Rows = "cafe0";
inline constexpr const char* kC0LrRows = "cafe0_lr";
inline bool is_c0_worker(uint32_t cafe_core) { return cafe_core == 0; }

// One sample of one thread. `read(handle, pc, lr)` pauses it, reads its registers and resumes it (false = failed).
// Handle 0 (INVALID_HANDLE: no such thread yet) is skipped and is not a failure.
template <class Read>
inline void sample_thread(uint32_t handle, PcHist& pcs, PcHist* lrs, uint64_t& failures, Read&& read) {
    if (handle == 0) return;
    uint64_t pc = 0, lr = 0;
    if (!read(handle, pc, lr)) {
        ++failures;
        return;
    }
    pcs.add(pc);
    if (lrs != nullptr) lrs->add(lr);
}

// On-CPU ms per frame from a thread's tick count at the last and at this window. 0 without a baseline (first
// window, thread not there) or without frames.
inline double cpu_ms_per_frame(uint64_t last_ticks, uint64_t ticks, uint64_t freq, uint64_t frames) {
    if (last_ticks == 0 || ticks < last_ticks || freq == 0 || frames == 0) return 0.0;
    return static_cast<double>(ticks - last_ticks) * 1000.0 / static_cast<double>(freq) / static_cast<double>(frames);
}
// " cpu_ms_f=<guest>/<render>/<c0>" for the #window line and the window's log line.
inline int cpu_extra(char* buf, size_t n, double guest, double render, double c0) {
    return std::snprintf(buf, n, " cpu_ms_f=%.1f/%.1f/%.1f", guest, render, c0);
}

}  // namespace nwii::nx::prof
