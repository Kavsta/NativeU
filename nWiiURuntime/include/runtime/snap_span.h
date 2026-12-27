#pragma once
// nxsnapspan step 1 (fablecopy brief 2): NWIIU_NX_SNAPSPAN=1|verify (default off).
// A render-side structure (descriptor, sampler, uniform vector run, vertex stream, index run) is resolved with ONE
// lookup (RenderMemory::struct_span: the overlay copy holding the whole range, or live memory when no captured
// range touches it) and its words are read flat, instead of one SnapView::find per word. Anything else (a range
// partly captured, a snapshot bound, a read check set) keeps the per-word path.
//   =1       use the span when there is one
//   verify   read both ways, return the per-word result, count every word that differs (bad=)
// One line per 300 swaps from the render thread: sspan: swap=<n> frames=<f> used/f= fallback/f= words/f= bad=
// Counters are plain atomics (relaxed); the S1 helper thread may count too.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

namespace nwii::runtime::snapspan {

enum class Mode : uint8_t { off = 0, on = 1, verify = 2 };

inline Mode parse(const char* v) {
    if (v == nullptr) return Mode::off;
    const std::string_view s(v);
    if (s == "1") return Mode::on;
    if (s == "verify") return Mode::verify;
    return Mode::off;
}
// Lazy (the NX env file is applied after static init). 0xFF = not read yet.
inline std::atomic<uint8_t> g_mode{0xFF};
inline Mode mode() {
    uint8_t v = g_mode.load(std::memory_order_relaxed);
    if (v == 0xFF) [[unlikely]] {
        v = static_cast<uint8_t>(parse(std::getenv("NWIIU_NX_SNAPSPAN")));
        g_mode.store(v, std::memory_order_relaxed);
    }
    return static_cast<Mode>(v);
}
inline bool on() { return mode() != Mode::off; }
inline bool verify() { return mode() == Mode::verify; }
inline void set_mode_for_test(Mode m) { g_mode.store(static_cast<uint8_t>(m), std::memory_order_relaxed); }

struct Counters {
    std::atomic<uint64_t> used{}, fallback{}, words{}, bad{};
};
inline Counters g_counters{};
inline void note_used(uint64_t words) {
    g_counters.used.fetch_add(1, std::memory_order_relaxed);
    g_counters.words.fetch_add(words, std::memory_order_relaxed);
}
inline void note_fallback() { g_counters.fallback.fetch_add(1, std::memory_order_relaxed); }
inline void note_bad(uint64_t n) {
    if (n) g_counters.bad.fetch_add(n, std::memory_order_relaxed);
}
inline uint64_t bad_total() { return g_counters.bad.load(std::memory_order_relaxed); }

inline uint32_t be32(const uint8_t* p) {
    return (uint32_t{p[0]} << 24) | (uint32_t{p[1]} << 16) | (uint32_t{p[2]} << 8) | uint32_t{p[3]};
}
inline uint16_t be16(const uint8_t* p) { return static_cast<uint16_t>((p[0] << 8) | p[1]); }

struct Snapshot {
    uint64_t used{}, fallback{}, words{}, bad{};
};
inline Snapshot snapshot() {
    return {g_counters.used.load(std::memory_order_relaxed), g_counters.fallback.load(std::memory_order_relaxed),
            g_counters.words.load(std::memory_order_relaxed), g_counters.bad.load(std::memory_order_relaxed)};
}
inline std::string line(uint64_t swap, uint64_t frames, const Snapshot& now, const Snapshot& prev) {
    const double fr = frames ? static_cast<double>(frames) : 1.0;
    char b[200];
    std::snprintf(b, sizeof b, "sspan: swap=%llu frames=%llu mode=%s used/f=%.0f fallback/f=%.0f words/f=%.0f bad=%llu",
                  static_cast<unsigned long long>(swap), static_cast<unsigned long long>(frames),
                  mode() == Mode::verify ? "verify" : "1", (now.used - prev.used) / fr,
                  (now.fallback - prev.fallback) / fr, (now.words - prev.words) / fr,
                  static_cast<unsigned long long>(now.bad));
    return b;
}

// Read `n` big-endian words at `address` + 4*i into out[i]: from the span when there is one, else with `word(addr)`.
// verify: both, the per-word values win, differences counted. `span(addr, bytes)` = RenderMemory::struct_span.
template <class SpanFn, class WordFn>
inline void read_words(uint32_t address, uint32_t n, uint32_t* out, SpanFn&& span, WordFn&& word) {
    const Mode m = mode();
    const uint8_t* p = m != Mode::off ? span(address, uint64_t{n} * 4) : nullptr;
    if (p != nullptr && m == Mode::on) {
        for (uint32_t i = 0; i < n; ++i) out[i] = be32(p + 4 * i);
        note_used(n);
        return;
    }
    for (uint32_t i = 0; i < n; ++i) out[i] = word(address + 4 * i);
    if (m == Mode::off) return;
    if (p == nullptr) {
        note_fallback();
        return;
    }
    uint64_t bad = 0;
    for (uint32_t i = 0; i < n; ++i) bad += be32(p + 4 * i) != out[i];
    note_used(n);
    note_bad(bad);
}

}  // namespace nwii::runtime::snapspan
