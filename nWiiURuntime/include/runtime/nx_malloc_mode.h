#pragma once

// nxmalloc (2026-12-23) NWIIU_NX_MALLOC=1: hot-path allocation cuts (default off).
//
// The Switch census (nxgate NWIIU_NX_LOCK_CENSUS, rig nxgate-b8B, symbolised at module base 0x8500000) showed
// the render thread ~12-16 ms/f contended on newlib's single malloc lock (~9-12k malloc/free per frame, ~5k
// operator new), and the guest/cafe threads 6-9 ms/f each on the same lock. The top operator-new callers were
// per-draw temporaries. With the word on:
//   render: decide_binds compares the sampler lists in place (no temporary vector); a pass reset keeps the
//           BindState capacity; target_formats goes to an inline array; Stream refs_ and the span memo use
//           flat tables that keep their capacity across clears; NWIIU_DRAW_SCRATCH is implied.
//   guest:  synchronous callbacks (default-heap hooks, MP task runs) keep their per-thread batch vector, and
//           the call queue is inline (CallQueue); bpe::run decodes into thread-local scratch buffers.
// Every cut is output-identical (unit tests: nx_malloc_test).
#include <atomic>
#include <cstdlib>

namespace nwii::runtime::nxmalloc {

inline int parse_mode(const char* v) { return v != nullptr && v[0] == '1' ? 1 : 0; }

inline std::atomic<int>& mode_ref() {
    // Read once, at the first hot-path use (long after the NX platform applied env.txt).
    static std::atomic<int> m{parse_mode(std::getenv("NWIIU_NX_MALLOC"))};
    return m;
}

inline bool on() { return mode_ref().load(std::memory_order_relaxed) != 0; }

// Tests only.
inline void set_mode_for_test(int mode) { mode_ref().store(mode, std::memory_order_relaxed); }

}  // namespace nwii::runtime::nxmalloc
