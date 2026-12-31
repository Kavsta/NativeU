#pragma once
// macyoshi-recompimpl: "exits:" line for the desktop runner (NWIIU_EXIT_CAUSES=1, default off).
// The Switch bench prints its own "nxguest:" line (platform/switch nx_main.cpp); the desktop renderer prints this one
// every 300 swaps next to "thr:", so the Mac can see lean-loop dispatches per frame (the indirect-chain lever).
//   dispatch_f = ret + ctr + after_import + other  (re-entries of the lean loop per frame)
// Header only; the formatter is a template over the counter struct so a test needs no executor object.
// Notes (review 12-31): the line comes from the render-thread stats window (RENDER_THREAD on); the counts are 0 unless
// the lean loop runs (NWIIU_NATIVE_CHAIN=2). The executor counters are plain integers written by the guest host
// thread(s) and read here without synchronisation: diagnostic and approximate by design (default off; a TSan build
// will report it).
#include <cstdint>
#include <cstdio>
#include <string>

namespace nwii::runtime::exitline {

template <class Causes>
uint64_t dispatches(const Causes& c) {
    return c.ret + c.ctr + c.after_import + c.other;
}

// Counters are monotonic; a counter that went backwards (a reset) counts as 0 for the window.
inline uint64_t delta(uint64_t now, uint64_t prev) { return now >= prev ? now - prev : 0; }

template <class Causes>
std::string line(uint64_t swap, uint64_t frames, const Causes& now, const Causes& prev) {
    const double f = frames == 0 ? 1.0 : static_cast<double>(frames);
    const auto pf = [&](uint64_t n, uint64_t p) { return static_cast<double>(delta(n, p)) / f; };
    char buf[320];
    std::snprintf(buf, sizeof buf,
                  "exits: swap=%llu dispatch_f=%.0f ret_f=%.0f ctr_f=%.0f after_import_f=%.0f other_f=%.0f "
                  "imports_f=%.0f end_budget_f=%.0f end_other_f=%.0f stale_entries_f=%.0f",
                  static_cast<unsigned long long>(swap), pf(dispatches(now), dispatches(prev)), pf(now.ret, prev.ret),
                  pf(now.ctr, prev.ctr), pf(now.after_import, prev.after_import), pf(now.other, prev.other),
                  pf(now.imports, prev.imports), pf(now.end_budget, prev.end_budget),
                  pf(now.end_other, prev.end_other), pf(now.stale_entries, prev.stale_entries));
    return buf;
}

}  // namespace nwii::runtime::exitline
