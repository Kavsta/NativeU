#pragma once
// nxdrawfast (2026-12-26) NWIIU_NX_DRAW_STAGES=1|<n> (default off, counters only): where the render thread's per-draw
// time goes, sampled 1 draw in n (=1 means n = 16; n >= 2 as given). Two halves:
//  - record side (gpu_draw on the render thread): the CP-PROF phases (cp_prof.h), run on sampled draws only, so the
//    clock reads cost ~1/n of a full CP_PROF; its line gains "sample=1/n" and per-frame ms are scaled by n.
//  - encode side (stream flush, wiiu_gpu.h): per sampled draw the bind / state commands, the uniform pushes (ring copy)
//    and the draw command; per flush the plan, the arena upload (memcpy into the transfer buffer + copy commands), the
//    whole encode and the submit (cache cleans + dkQueueSubmitCommands), each also divided by the draws it carried.
// One 'nxdraw-stages:' line per window (300 swaps). Pure (host-testable).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace nwii::runtime::drawstages {

// 0 = off. "1" = every 16th draw, "<n>" (2..4096) = every n-th, "0"/garbage = off.
inline uint32_t parse(const char* v) {
    if (v == nullptr || v[0] == '\0') return 0;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || n == 0) return 0;
    if (n == 1) return 16;
    return n > 4096 ? 4096 : uint32_t(n);
}

inline uint32_t every() {
    static const uint32_t n = parse(std::getenv("NWIIU_NX_DRAW_STAGES"));
    return n;
}
inline bool on() { return every() != 0; }

// 1 draw in n; the first call samples (a short run still gets data).
struct Sampler {
    uint32_t n{0};
    uint32_t left{0};
    bool tick() {
        if (n == 0) return false;
        if (left == 0) {
            left = n - 1;
            return true;
        }
        --left;
        return false;
    }
};

enum EncStage : uint32_t { Bind, Uniform, Draw, kEnc };
enum FlushStage : uint32_t { Plan, Upload, Encode, Submit, kFlush };
inline constexpr const char* kEncNames[kEnc] = {"bind", "uni", "draw"};
inline constexpr const char* kFlushNames[kFlush] = {"plan", "upload", "encode", "submit"};

struct Agg {
    uint32_t n{0};  // sampling period
    uint64_t enc_ns[kEnc]{};
    uint64_t enc_sampled{0};
    uint64_t flush_ns[kFlush]{};
    uint64_t flushes{0};
    uint64_t draws{0};        // every draw the flushes carried
    uint64_t upload_bytes{0};
    uint32_t frames{0};

    void enc(const uint64_t (&ns)[kEnc]) {
        for (uint32_t i = 0; i < kEnc; ++i) enc_ns[i] += ns[i];
        ++enc_sampled;
    }
    void flush(const uint64_t (&ns)[kFlush], uint64_t flush_draws, uint64_t bytes) {
        for (uint32_t i = 0; i < kFlush; ++i) flush_ns[i] += ns[i];
        ++flushes;
        draws += flush_draws;
        upload_bytes += bytes;
    }
    // Once per swap; returns the line when `window` frames are in (then resets).
    std::string swap(unsigned long long swap_count, uint32_t window = 300) {
        if (n == 0 || ++frames < window) return {};
        const double f = frames;
        const double d = draws > 0 ? double(draws) : 1.0;
        const double s = enc_sampled > 0 ? double(enc_sampled) : 1.0;
        char b[160];
        std::string line;
        std::snprintf(b, sizeof b, "nxdraw-stages: swap=%llu frames=%u sample=1/%u draws/f=%.1f sampled=%llu | enc_us/draw:",
                      swap_count, frames, n, draws / f, (unsigned long long)enc_sampled);
        line += b;
        double enc_total = 0;
        for (uint32_t i = 0; i < kEnc; ++i) {
            const double us = enc_ns[i] / 1e3 / s;
            enc_total += us;
            std::snprintf(b, sizeof b, " %s=%.2f", kEncNames[i], us);
            line += b;
        }
        std::snprintf(b, sizeof b, " sum=%.2f | flush us/draw (ms/f):", enc_total);
        line += b;
        double flush_total = 0;
        for (uint32_t i = 0; i < kFlush; ++i) {
            const double us = flush_ns[i] / 1e3 / d;
            flush_total += us;
            std::snprintf(b, sizeof b, " %s=%.2f(%.2f)", kFlushNames[i], us, flush_ns[i] / 1e6 / f);
            line += b;
        }
        std::snprintf(b, sizeof b, " sum=%.2f | flushes/f=%.1f upload_kb/f=%.1f", flush_total, flushes / f,
                      upload_bytes / 1024.0 / f);
        line += b;
        const uint32_t keep = n;
        *this = Agg{};
        n = keep;
        return line;
    }
};

}  // namespace nwii::runtime::drawstages
