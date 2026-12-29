// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base) licence TBD by USER: new file of the Yoshi Switch base, not from SwitchWakerHD or Cemu.
// Output reuse for the CPU stream-out (yexp_so_reuse.h).
#include "yexp_so_reuse.h"

#include <cstring>

namespace yexp_so {

bool ReuseCache::same_bytes(const Slot& s, const Memory& mem) const {
    size_t at = 0;
    for (const auto* list : {&s.deps.in, &s.deps.out})
        for (const Range& r : *list) {
            if (memcmp(mem.base + r.addr, s.data.data() + at, r.size)) return false;
            at += r.size;
        }
    return true;
}

bool ReuseCache::lookup(uint64_t key, const Kernel& k, uint32_t* regs, const Attr* attrs, uint32_t attrCount,
                        const Memory& mem, const Draw& d, Result* r) {
    pending_ = false;
    Deps dp;
    if (!draw_deps(k, regs, attrs, attrCount, mem, d, &dp)) {
        stats_.unfit++;
        return false;
    }
    // a slot per kernel and output place (one kernel can feed several buffers in a frame)
    uint64_t sk = fnv(&key, sizeof key);
    for (const Range& o : dp.out) sk = fnv(&o.addr, sizeof o.addr, sk);
    auto it = slots_.find(sk);
    if (it != slots_.end()) {
        Slot& s = it->second;
        if (s.coldLeft) {
            s.coldLeft--;
            stats_.cold++;
            return false;
        }
        if (s.deps.sig == dp.sig && s.deps.in == dp.in && s.deps.out == dp.out && same_bytes(s, mem)) {
            finish(k, regs, s.result);
            if (r) *r = s.result;
            s.misses = 0;
            stats_.hits++;
            stats_.hitVerts += s.result.vertices;
            lastHit_ = sk;
            return true;
        }
        if (++s.misses >= 8) {
            s.misses = 0;
            s.coldLeft = 120;
        }
    }
    stats_.misses++;
    pending_ = true;
    pendKey_ = sk;
    pend_ = std::move(dp);
    // the input bytes as the run will read them (taken before it: a guest thread writing them meanwhile cannot leave
    // a slot whose kept inputs do not match its output)
    pendIn_.clear();
    for (const Range& x : pend_.in) pendIn_.insert(pendIn_.end(), mem.base + x.addr, mem.base + x.addr + x.size);
    return false;
}

void ReuseCache::store(const Memory& mem, const Result& r) {
    if (!pending_) return;
    pending_ = false;
    size_t need = 0;
    for (const auto* list : {&pend_.in, &pend_.out})
        for (const Range& x : *list) need += x.size;
    if (need > maxBytes_ / 4) {
        stats_.unfit++;
        return;
    }
    auto it = slots_.find(pendKey_);
    const size_t had = it == slots_.end() ? 0 : it->second.data.size();
    if (bytes_ - had + need > maxBytes_ || (it == slots_.end() && slots_.size() >= maxSlots_)) {
        clear();  // (simple: a frame's draws fit many times over; past the limits start again)
        stats_.flushes++;
        it = slots_.end();
    }
    Slot& s = it == slots_.end() ? slots_[pendKey_] : it->second;
    bytes_ = bytes_ - s.data.size() + need;
    s.data.resize(need);
    memcpy(s.data.data(), pendIn_.data(), pendIn_.size());
    size_t at = pendIn_.size();
    for (const Range& x : pend_.out) {
        memcpy(s.data.data() + at, mem.base + x.addr, x.size);
        at += x.size;
    }
    s.deps = std::move(pend_);
    s.result = r;
    s.result.verifyDiffs = 0;
    stats_.stored++;
}

uint64_t ReuseCache::diff_last_hit(const Memory& mem) const {
    auto it = slots_.find(lastHit_);
    if (it == slots_.end()) return 0;
    const Slot& s = it->second;
    size_t at = 0;
    for (const Range& x : s.deps.in) at += x.size;
    uint64_t diffs = 0;
    for (const Range& x : s.deps.out) {
        for (uint32_t i = 0; i + 4 <= x.size; i += 4) diffs += memcmp(mem.base + x.addr + i, s.data.data() + at + i, 4) != 0;
        at += x.size;
    }
    return diffs;
}

void ReuseCache::clear() {
    slots_.clear();
    bytes_ = 0;
    pending_ = false;
}

}  // namespace yexp_so
