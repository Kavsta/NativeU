#pragma once
// nxctxkeep (2026-12-25): word NWIIU_NX_CTX_HOST_KEEP=1|verify (alias NWIIU_CTX_HOST_KEEP, any host; default off).
//
// Six CPUContext fields describe the host dispatch in progress, not the guest thread: native_instruction_endpoint,
// native_executor, chain_endpoint, chain_pages, chain_pinned and leaf_jmp (run_slice and the armed pinned entry
// publish them). Machine::restore_guest_context (sync / async callback steps) put the snapshot's copies back over
// the live ones. With the inline words (SYNC_CB_INLINE=2, SYNC_DIRECT, EXIT_FAST) the thread goes on in the same
// slice, so once the snapshot was older than one slice its endpoint lay behind the instruction count and every
// block returned to the executor until run_slice published again (chaining off; the snapshot's leaf_jmp could name
// a dead frame).
//   1       the restore keeps the six live fields. Exact: a chained edge is taken only when the successor fits the
//           published endpoint, the test the executor makes, so with the live endpoint the chain stops at the same
//           block as a slice that was never interrupted. Guest registers, memory and instruction_count at every
//           slice end are unchanged; only the number of returns to the executor changes.
//   verify  today's behaviour; counts restores whose saved endpoint differs from the live one:
//           "nxctx: restores/f= stale/f=" every 300 swaps.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace nwii::runtime::ctxkeep {

enum Mode : int { kOff = 0, kKeep = 1, kVerify = 2 };

inline int mode_from(const char* word) {
    if (word == nullptr) return kOff;
    if (std::strcmp(word, "verify") == 0) return kVerify;
    return std::atoi(word) > 0 ? kKeep : kOff;
}
inline const char* env_word() {
    const char* w = std::getenv("NWIIU_NX_CTX_HOST_KEEP");
    return w != nullptr && w[0] != '\0' ? w : std::getenv("NWIIU_CTX_HOST_KEEP");
}
// Read on first use. Tests may assign before a run.
inline int& mode() {
    static int v = mode_from(env_word());
    return v;
}
inline const char* mode_name() { return mode() == kVerify ? "verify" : mode() == kKeep ? "1" : "0"; }

struct Counters {
    std::atomic<uint64_t> restores{}, stale{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
// Once per guest swap (verify only): every 300 swaps one line with the per-frame rates.
inline void on_swap() {
    if (mode() != kVerify) return;
    static std::atomic<uint64_t> swaps{};
    if ((swaps.fetch_add(1, std::memory_order_relaxed) + 1) % 300 != 0) return;
    static uint64_t last_restores = 0, last_stale = 0;
    const uint64_t r = counters().restores.load(std::memory_order_relaxed);
    const uint64_t s = counters().stale.load(std::memory_order_relaxed);
    std::fprintf(stderr, "nxctx: restores/f=%.1f stale/f=%.1f\n", static_cast<double>(r - last_restores) / 300.0,
                 static_cast<double>(s - last_stale) / 300.0);
    last_restores = r;
    last_stale = s;
}

}  // namespace nwii::runtime::ctxkeep
