// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (base/p8) licence TBD by USER: new file of the Yoshi Switch base.
//
// The stream-out kernel key of a draw's programs without hashing them every draw (YEXP_SO_WHOLE's memo, yexp_so_glue.cpp).
// Slots are direct-mapped by the programs' addresses and sizes and hold copies of both programs plus the semantic table.
//  - p7 rule (byInval false): the copies are compared whole (memcmp) at every use: exact, ~10 us a draw on the console
//    in the late 1-1 stretch (yexpp7prof section 1, [I]).
//  - p8 rule (byInval true, YEXP_SO_MEMO_INVAL=1): a slot stays valid while no GX2Invalidate touched the programs' pages
//    since its last compare (idxkeep::PageSeq of every guest invalidate, any flags; a state load marks every page), and
//    every kRecheck-th use compares anyway. verify (YEXP_SO_WHOLE=2) compares at every use as before.
// Counters: cmp = compares made, skipped = uses answered without one, stale = the same addresses with other bytes (a
// program rebuilt in place, then looked up as new), noinval = such a change that no invalidate had announced (in the
// p8 rule found only at a recheck: the risk the recheck bounds; in verify / p7 rule found at once).
// Pure (no runtime): tools/swhdbase/test_so_memo.cpp. Render thread only.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>

#include "../gfx/deko/idx_keep.h"

namespace yexp_so {

struct ProgMemo {
    static constexpr uint32_t kSlots = 64, kRecheck = 256;
    struct Slot {
        uint32_t vsAddr = 0, vsSize = 0, fsAddr = 0, fsSize = 0;
        uint32_t sem[32] = {};
        std::vector<uint8_t> vs, fs;
        uint64_t key = 0, seq = 0;
        uint32_t uses = 0;
        bool used = false;
    };
    struct Counts {
        uint64_t cmp = 0, skipped = 0, stale = 0, noinval = 0;
    };
    Slot slot[kSlots];
    Counts n;

    // vs / fs: the programs' bytes (host pointers to vsAddr / fsAddr); sem: the 32 semantic registers; keyOf(): the full
    // key (hash) when the memo cannot answer
    template <class KeyOf>
    uint64_t key(const uint8_t* vs, uint32_t vsAddr, uint32_t vsSize, const uint8_t* fs, uint32_t fsAddr, uint32_t fsSize,
                 const uint32_t* sem, const idxkeep::PageSeq& pages, bool byInval, bool verify, KeyOf keyOf) {
        Slot& m = slot[((vsAddr >> 8) ^ (fsAddr >> 4) ^ vsSize) % kSlots];
        const bool addrSame = m.used && m.vsAddr == vsAddr && m.vsSize == vsSize && m.fsAddr == fsAddr && m.fsSize == fsSize;
        if (addrSame && !memcmp(m.sem, sem, sizeof m.sem)) {
            const bool touched = pages.changed_since(vsAddr, vsSize, m.seq) || pages.changed_since(fsAddr, fsSize, m.seq);
            if (byInval && !verify && !touched && ++m.uses % kRecheck != 0) {
                n.skipped++;
                return m.key;
            }
            n.cmp++;
            if (!memcmp(m.fs.data(), fs, fsSize) && !memcmp(m.vs.data(), vs, vsSize)) {
                m.seq = pages.now();
                return m.key;
            }
            if (!touched) n.noinval++;
        }
        const uint64_t k = keyOf();
        if (addrSame && m.key != k) n.stale++;
        m.used = true;
        m.vsAddr = vsAddr;
        m.vsSize = vsSize;
        m.fsAddr = fsAddr;
        m.fsSize = fsSize;
        memcpy(m.sem, sem, sizeof m.sem);
        m.vs.assign(vs, vs + vsSize);
        m.fs.assign(fs, fs + fsSize);
        m.key = k;
        m.seq = pages.now();
        m.uses = 0;
        return k;
    }
};

}  // namespace yexp_so
