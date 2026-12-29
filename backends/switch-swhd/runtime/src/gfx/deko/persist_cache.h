// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base drawcpu) licence TBD by USER.
//
// Cross-frame copies of guest data in GPU memory (YEXP_IDX_PERSIST, YEXP_VTX_PERSIST; glue in gfx/deko/drawcpu.cpp).
//
// The draw path copies every index list (converted to host order) and every vertex stream into the frame's stream
// slice; within a frame a copy is reused until the next GX2Invalidate / GX2DrawDone (index lists: g_indexGen,
// vertices: R.streamGen), which Yoshi's 1-1 does ~100 times a frame, so most of the copies are made again and again
// (HW 2026-12-28: 186-211 index conversions a frame at 3.7-5.4 us, ~5 us of vertex copies per draw). Here a copy
// lives in its own GPU memory (an arena) across frames: the next draw that wants the same guest range finds it by
// (key, identity words, content hash of the guest bytes) and binds it without converting or copying.
//
// Exactness: an entry is used only when its identity words (address, count, type, ...) are equal and the 64-bit
// content hash (XXH3) of the guest bytes is the one the copy was made from (the texture path's rule: Surface
// contentHash). YEXP_*_PERSIST=2 (verify) also redoes the copy at every hit and compares bytes (rig proof).
//
// Lifetime: the arena is a ring. A new copy goes after the newest one; the oldest copies in its way are dropped,
// but only once the last frame that drew with them is retired (GPU done): otherwise the insert fails and the caller
// uses the frame's stream as before. A copy replaced by newer content stays in the ring (dead) until the same rule
// lets it go. Keys whose content changes at every look (dynamic buffers) are left to the stream for kSkipFrames
// after kVolatileAfter changes in a row, so they cost neither a hash nor ring space. A copy still in use that blocks
// the ring (drawn every frame: it would never retire) is made dead at the block, so it stops being renewed, retires
// within the frames in flight and the next draw that wants it copies it again at the head.
//
// Pure logic (no deko3d): host unit tests tools/swhdbase/test_persist_cache.sh, mutations mutate_persist_cache.py.
#pragma once

#include <cstdint>
#include <cstring>
#include <deque>
#include <unordered_map>

namespace persist {

constexpr uint32_t kNone = ~0u;
constexpr uint32_t kVolatileAfter = 2;  // content changes in a row before a key is left to the stream
constexpr uint64_t kSkipFrames = 60;    // ... for this many frames

// the words a copy is exact for besides its content (the caller's: address, count, type, primitive, ...)
struct Ident {
    uint32_t w[6] = {};
    bool operator==(const Ident& o) const { return !memcmp(w, o.w, sizeof w); }
};

// a copy found or made: where it is in the arena and the caller's output words (index count, format, min, max)
struct Hit {
    uint32_t offset = kNone, size = 0;
    uint32_t out[4] = {};
};

struct Stats {
    uint64_t hits = 0, missNew = 0, missChanged = 0, skipped = 0;
    uint64_t inserts = 0, insertBlocked = 0, insertTooBig = 0, evicted = 0;
    uint64_t hitBytes = 0, insertBytes = 0, forgotten = 0;
};

class Cache {
public:
    // capacity: arena bytes; align: every copy's offset is a multiple of it (a power of two)
    void reset(uint32_t capacity, uint32_t align) {
        fifo_.clear();
        byKey_.clear();
        vol_.clear();
        frontId_ = 0;
        cap_ = capacity;
        align_ = align ? align : 1;
        head_ = 0;
        wrapped_ = false;
    }
    uint32_t capacity() const { return cap_; }

    // true while `key` is left to the stream (its content kept changing)
    bool skipped(uint64_t key, uint64_t frame) {
        const auto v = vol_.find(key);
        if (v == vol_.end() || v->second.skipUntil <= frame) return false;
        stats.skipped++;
        return true;
    }

    // the key's copy is not to be found any more (its guest bytes changed while it was made, or verify disagreed)
    void forget(uint64_t key) {
        const auto k = byKey_.find(key);
        if (k == byKey_.end()) return;
        fifo_[k->second - frontId_].live = false;
        byKey_.erase(k);
        stats.forgotten++;
    }

    // the live copy for key with these identity words and content hash; marks it used by `frame`
    bool find(uint64_t key, const Ident& id, uint64_t hash, uint64_t frame, Hit& hit) {
        const auto k = byKey_.find(key);
        if (k == byKey_.end()) {
            stats.missNew++;
            return false;
        }
        Rec& r = fifo_[k->second - frontId_];
        if (!(r.id == id) || r.hash != hash) {
            stats.missChanged++;
            Vol& v = vol_[key];
            if (++v.streak >= kVolatileAfter) v.skipUntil = frame + kSkipFrames;
            return false;
        }
        if (r.lastUse < frame) r.lastUse = frame;
        if (const auto v = vol_.find(key); v != vol_.end()) vol_.erase(v);
        hit.offset = r.offset;
        hit.size = r.size;
        memcpy(hit.out, r.out, sizeof hit.out);
        stats.hits++;
        stats.hitBytes += r.size;
        return true;
    }

    // space for a new copy of `size` bytes for key (it replaces the key's copy); retired(frame): the GPU is done with
    // that frame. kNone when the copies in the way are still in use (nothing changes then) or size exceeds the arena.
    template <class Retired>
    uint32_t insert(uint64_t key, const Ident& id, uint64_t hash, uint32_t size, const uint32_t out[4], uint64_t frame,
                    Retired&& retired) {
        const uint64_t want = (uint64_t(size) + align_ - 1) / align_ * align_;
        if (!size || want > cap_) {
            stats.insertTooBig++;
            return kNone;
        }
        if (const auto v = vol_.find(key); v != vol_.end() && v->second.skipUntil > frame) {
            stats.skipped++;  // (left to the stream: no copy that would sit unused)
            return kNone;
        }
        const uint32_t sz = uint32_t(want);
        // what would be dropped, checked before anything is: an insert that fails leaves the ring as it was
        uint32_t head = head_;
        bool wrapped = wrapped_;
        size_t drop = 0;  // oldest records to drop
        uint32_t at = kNone;
        for (;;) {
            if (drop == fifo_.size()) {  // (empty after the drops)
                at = 0;
                break;
            }
            const uint32_t f = fifo_[drop].offset;
            if (!wrapped) {  // live: [f, head)
                if (uint64_t(head) + sz <= cap_) {
                    at = head;
                    break;
                }
                if (sz <= f) {
                    at = 0;
                    wrapped = true;
                    break;
                }
            } else if (uint64_t(head) + sz <= f) {  // live: [f, end) and [0, head)
                at = head;
                break;
            }
            if (!retired(fifo_[drop].lastUse)) {
                // nothing dropped; the copy in the way stops being found (see above)
                Rec& r = fifo_[drop];
                if (r.live) {
                    byKey_.erase(r.key);
                    r.live = false;
                }
                stats.insertBlocked++;
                return kNone;
            }
            drop++;
            if (drop < fifo_.size() && wrapped && fifo_[drop].offset < head) wrapped = false;
        }
        for (size_t i = 0; i < drop; i++) {
            const Rec& r = fifo_.front();
            if (r.live) byKey_.erase(r.key);
            fifo_.pop_front();
            frontId_++;
            stats.evicted++;
        }
        if (fifo_.empty()) wrapped = false;
        if (const auto k = byKey_.find(key); k != byKey_.end()) fifo_[k->second - frontId_].live = false;
        Rec r;
        r.key = key;
        r.id = id;
        r.hash = hash;
        r.offset = at;
        r.size = size;
        if (out) memcpy(r.out, out, sizeof r.out);
        r.lastUse = frame;
        r.live = true;
        fifo_.push_back(r);
        byKey_[key] = frontId_ + fifo_.size() - 1;
        head_ = at + sz;
        wrapped_ = wrapped;
        stats.inserts++;
        stats.insertBytes += size;
        if (vol_.size() > 65536) vol_.clear();  // (bounded: forgetting only costs a few more hashes)
        return at;
    }

    // (tests) the records in ring order: offset, size, last use, live
    template <class F> void each(F&& f) const {
        for (const Rec& r : fifo_) f(r.offset, r.size, r.lastUse, r.live);
    }
    size_t records() const { return fifo_.size(); }
    size_t liveKeys() const { return byKey_.size(); }

    Stats stats;

private:
    struct Rec {
        uint64_t key = 0;
        Ident id;
        uint64_t hash = 0;
        uint32_t offset = 0, size = 0;
        uint32_t out[4] = {};
        uint64_t lastUse = 0;
        bool live = false;
    };
    struct Vol {
        uint32_t streak = 0;
        uint64_t skipUntil = 0;
    };
    std::deque<Rec> fifo_;  // in allocation order: the front is the oldest
    uint64_t frontId_ = 0;  // the id of fifo_.front()
    std::unordered_map<uint64_t, uint64_t> byKey_;  // key -> id of its live record
    std::unordered_map<uint64_t, Vol> vol_;
    uint32_t cap_ = 0, align_ = 256, head_ = 0;
    bool wrapped_ = false;
};

}  // namespace persist
