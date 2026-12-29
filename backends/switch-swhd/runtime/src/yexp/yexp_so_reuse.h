// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
//
// Output reuse for the CPU stream-out (YEXP_SO_REUSE): a draw whose kernel, register words, draw fields and every
// guest byte it can read (yexp_so::draw_deps) are the same as at its last run, and whose output range still holds
// exactly the bytes that run left there, would write those same bytes again: it is skipped and its offsets advance as
// a run would. Exact, never a hash: the bytes are kept and compared (memcmp). A draw whose output overlaps what it
// reads, or larger than the limits, always runs. A slot that misses 8 times in a row is not compared for its next
// 120 draws (animated data: the compare and the copy would only cost).
// Render thread only (one instance, not thread-safe).
#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

#include "yexp_so_cpu.h"

namespace yexp_so {

class ReuseCache {
public:
    explicit ReuseCache(size_t maxBytes = 16u << 20, size_t maxSlots = 128) : maxBytes_(maxBytes), maxSlots_(maxSlots) {}
    struct Stats {
        uint64_t hits = 0, hitVerts = 0, misses = 0, stored = 0, unfit = 0, cold = 0, flushes = 0;
    };
    // Before running a draw (key: the glue's kernel key). True: its records are already in memory as the run would
    // leave them; *r = that run's result and the stream-out offsets in regs are advanced (finish). False: run it, then
    // store() its result.
    bool lookup(uint64_t key, const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount, const Memory& mem,
                const Draw& d, Result* r);
    // after a successful run of the draw the last lookup returned false for (nothing to do if it was not describable)
    void store(const Memory& mem, const Result& r);
    // verify mode: output words that differ between memory and the slot of the last hit (after running it again)
    uint64_t diff_last_hit(const Memory& mem) const;
    void clear();
    const Stats& stats() const { return stats_; }
    size_t bytes() const { return bytes_; }

private:
    struct Slot {
        Deps deps;
        std::vector<uint8_t> data;  // in ranges, then out ranges, in order
        Result result;
        uint32_t misses = 0, coldLeft = 0;
    };
    bool same_bytes(const Slot& s, const Memory& mem) const;
    size_t maxBytes_, maxSlots_, bytes_ = 0;
    std::unordered_map<uint64_t, Slot> slots_;
    bool pending_ = false;
    uint64_t pendKey_ = 0, lastHit_ = 0;
    Deps pend_;
    std::vector<uint8_t> pendIn_;
    Stats stats_;
};

}  // namespace yexp_so
