#pragma once

// nxpmlist step 0: NWIIU_NX_LIST_DATA=profile (default off). Counters and 1-in-64 sampled timing of the display-list
// path, no behaviour change. Answers the go rule of "lists as data" (research nxslow-2026-12-22.md, fablepmcs
// Brief 2 / pmcsdl): is record overhead + replay context build + payload write-back + arena promotion large enough
// on main (>= 6 ms/f at 1581 on the card) to be worth a compact typed command stream?
//
// Line every 300 swaps (per frame since the last line):
//   listdata: swap=N rec/f=.. (set=.. uni=.. draw=.. other=..) rec_kb/f=<150-byte records> pay_kb/f=<payload copies>
//     | rp/f=.. wb_kb/f=.. (idx=.. uni=.. tex=.. other=..) | promo_kb/f=<young+old promotion bytes>
//     | ms/f rec=.. ctx=.. wb=.. body=.. promo=.. | reach_ms/f=<rec+ctx+wb(uni+other share)+promo> sampled=../..
// ms values are sampled (1 in 64 commands for record / replay, every pump for promotion) and scaled by the
// sampling rate; on the card they are A57 time, under Ryujinx they are host time (counts are exact on both).
// The values "verify" and "1" are reserved for step 1 (the stream itself); they print a notice and stay off.
#include "runtime/fast_clock.h"

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::runtime::listdata {

enum Mode : int { kOff = 0, kProfile = 1 };
// Command kinds: own-tier typed setters (PreparedCommand other than the uniform regs), uniform registers, draws,
// everything else. Write-back kinds: index payloads (captures read them from guest memory), uniform payloads,
// texture / colour-buffer descriptors (the renderer reads the bound guest copy), every other payload.
enum Kind : uint8_t { kSetter = 0, kUniform, kDraw, kOther, kKinds };
enum WbKind : uint8_t { kWbIndex = 0, kWbUniform, kWbTexture, kWbOther, kWbKinds };
inline constexpr uint32_t kSampleEvery = 64;

// "profile" -> kProfile; unset / "0" / "" -> kOff; "verify" / "1" (step 1, not built) and anything else -> kOff
// with *notice set to what was not understood.
inline int parse(const char* v, const char** notice = nullptr) {
    if (notice) *notice = nullptr;
    if (v == nullptr || *v == '\0' || std::strcmp(v, "0") == 0) return kOff;
    if (std::strcmp(v, "profile") == 0) return kProfile;
    if (notice) *notice = v;
    return kOff;
}

struct Stats {
    std::atomic<uint64_t> rec[kKinds]{};
    std::atomic<uint64_t> rec_bytes{}, pay_bytes{};
    std::atomic<uint64_t> rec_sampled{}, rec_ns{};
    std::atomic<uint64_t> rp[kKinds]{};
    std::atomic<uint64_t> wb_bytes[kWbKinds]{};
    std::atomic<uint64_t> rp_sampled{}, ctx_ns{}, wb_ns{}, body_ns{};
    std::atomic<uint64_t> promo_ns{};
};
struct Snapshot {
    uint64_t rec[kKinds]{}, rec_bytes{}, pay_bytes{}, rec_sampled{}, rec_ns{};
    uint64_t rp[kKinds]{}, wb_bytes[kWbKinds]{}, rp_sampled{}, ctx_ns{}, wb_ns{}, body_ns{}, promo_ns{}, promo_bytes{};
};
inline Snapshot snapshot(const Stats& s, uint64_t promo_bytes) {
    Snapshot o;
    const auto ld = [](const std::atomic<uint64_t>& a) { return a.load(std::memory_order_relaxed); };
    for (int k = 0; k < kKinds; ++k) o.rec[k] = ld(s.rec[k]), o.rp[k] = ld(s.rp[k]);
    for (int k = 0; k < kWbKinds; ++k) o.wb_bytes[k] = ld(s.wb_bytes[k]);
    o.rec_bytes = ld(s.rec_bytes), o.pay_bytes = ld(s.pay_bytes), o.rec_sampled = ld(s.rec_sampled);
    o.rec_ns = ld(s.rec_ns), o.rp_sampled = ld(s.rp_sampled), o.ctx_ns = ld(s.ctx_ns), o.wb_ns = ld(s.wb_ns);
    o.body_ns = ld(s.body_ns), o.promo_ns = ld(s.promo_ns), o.promo_bytes = promo_bytes;
    return o;
}

// Per-frame line from two snapshots. Sampled times are scaled by (all / sampled) of their own population, so the
// estimate does not depend on kSampleEvery matching exactly. reach = what the stream removes: record overhead,
// context build, the write-back of uniform + other payloads (index and texture payloads stay in guest memory in
// the step-1 design) and the promotion copies.
inline std::string line(uint64_t swap, const Snapshot& a, const Snapshot& b, double frames) {
    if (frames <= 0) frames = 1;
    double d_rec[kKinds], rec_all = 0, d_rp[kKinds], rp_all = 0, d_wb[kWbKinds], wb_all = 0;
    for (int k = 0; k < kKinds; ++k) {
        d_rec[k] = double(b.rec[k] - a.rec[k]), rec_all += d_rec[k];
        d_rp[k] = double(b.rp[k] - a.rp[k]), rp_all += d_rp[k];
    }
    for (int k = 0; k < kWbKinds; ++k) d_wb[k] = double(b.wb_bytes[k] - a.wb_bytes[k]), wb_all += d_wb[k];
    const double rs = double(b.rec_sampled - a.rec_sampled), ps = double(b.rp_sampled - a.rp_sampled);
    const double rec_scale = rs > 0 ? rec_all / rs : 0, rp_scale = ps > 0 ? rp_all / ps : 0;
    const double ms = 1e-6 / frames;
    const double rec_ms = double(b.rec_ns - a.rec_ns) * rec_scale * ms;
    const double ctx_ms = double(b.ctx_ns - a.ctx_ns) * rp_scale * ms;
    const double wb_ms = double(b.wb_ns - a.wb_ns) * rp_scale * ms;
    const double body_ms = double(b.body_ns - a.body_ns) * rp_scale * ms;
    const double promo_ms = double(b.promo_ns - a.promo_ns) * ms;
    const double wb_reach = wb_all > 0 ? (d_wb[kWbUniform] + d_wb[kWbOther]) / wb_all : 0;
    const double reach = rec_ms + ctx_ms + wb_ms * wb_reach + promo_ms;
    char buf[768];
    std::snprintf(buf, sizeof buf,
                  "listdata: swap=%llu rec/f=%.0f (set=%.0f uni=%.0f draw=%.0f other=%.0f) rec_kb/f=%.1f "
                  "pay_kb/f=%.1f | rp/f=%.0f (set=%.0f uni=%.0f draw=%.0f other=%.0f) wb_kb/f=%.1f (idx=%.1f "
                  "uni=%.1f tex=%.1f other=%.1f) | promo_kb/f=%.1f | ms/f rec=%.3f ctx=%.3f wb=%.3f body=%.3f "
                  "promo=%.3f | reach_ms/f=%.3f sampled=%.0f/%.0f\n",
                  static_cast<unsigned long long>(swap), rec_all / frames, d_rec[kSetter] / frames,
                  d_rec[kUniform] / frames, d_rec[kDraw] / frames, d_rec[kOther] / frames,
                  double(b.rec_bytes - a.rec_bytes) / 1024.0 / frames,
                  double(b.pay_bytes - a.pay_bytes) / 1024.0 / frames, rp_all / frames, d_rp[kSetter] / frames,
                  d_rp[kUniform] / frames, d_rp[kDraw] / frames, d_rp[kOther] / frames, wb_all / 1024.0 / frames,
                  d_wb[kWbIndex] / 1024.0 / frames, d_wb[kWbUniform] / 1024.0 / frames,
                  d_wb[kWbTexture] / 1024.0 / frames, d_wb[kWbOther] / 1024.0 / frames,
                  double(b.promo_bytes - a.promo_bytes) / 1024.0 / frames, rec_ms, ctx_ms, wb_ms, body_ms, promo_ms,
                  reach, rs, ps);
    return buf;
}

// 1-in-kSampleEvery decision per thread (record runs on up to three host threads at once).
inline bool sample_now() {
    static thread_local uint32_t n = 0;
    return ++n % kSampleEvery == 0;
}
inline uint64_t now_ticks() { return fastclock::ticks(); }
inline uint64_t ns_since(uint64_t t0) { return fastclock::tick_ns(fastclock::ticks() - t0); }

// Mode of the process (read once; tests use set_mode_for_test).
inline int& mode_ref() {
    static int m = [] {
        const char* notice = nullptr;
        const int v = parse(std::getenv("NWIIU_NX_LIST_DATA"), &notice);
        if (notice) std::fprintf(stderr, "listdata: NWIIU_NX_LIST_DATA=%s not built (profile only): off\n", notice);
        if (v == kProfile) std::fprintf(stderr, "listdata: mode=profile sample=1/%u\n", kSampleEvery);
        return v;
    }();
    return m;
}
inline int mode() { return mode_ref(); }
inline Stats& stats() {
    static Stats s;
    return s;
}
inline void set_mode_for_test(int m) { mode_ref() = m; }

}  // namespace nwii::runtime::listdata
