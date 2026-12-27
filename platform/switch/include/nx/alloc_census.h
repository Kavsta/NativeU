// nxcensus2 (2026-12-24, fablealloc brief 0) NWIIU_NX_ALLOC_CENSUS=2: allocation census v2, pure logic (no libnx;
// unit tested on the host, nx_alloc_census_test). Diagnostic, default off: the NX glue (nx_alloc_census.cpp) builds
// a Census only when the word is on, and every hook is one load + branch until then.
// Per thread role (lock_census.h roles) and per frame:
//   allocations by size bucket (<=64, <=503, <=4096, <=64 KiB, <=1 MiB, larger; newlib's large-bin walk starts
//   around 504 B), frees, frees of a block another role allocated (xfree / known, from a lossy pointer cache), time
//   spent holding newlib's malloc lock split by the request size (<=503, <=4 KiB, >4 KiB, free / other), and the
//   top allocation sites keyed by two return addresses (the .isra container helpers hide the real caller).
// Line, every 300 swaps:
//   "acensus: swap=N frames=F <role>=b0/b1/b2/b3/b4/b5 f=<frees> xfree=<cross>/<known> nlms=a/b/c/d .. sites=K over=O"
//   "acensus-top: swap=N <role> +0x<caller>+0x<caller2>:<n/f>/<n>=504B/f>/<n>4KiB/f>,..."   (by count, top 24)
//   "acensus-big: swap=N <role> ..."                                                  (by count of >=504 B, top 12)
// Offsets are .elf addresses (runtime address - module base).
//
// nxallocgrow (2026-12-24) NWIIU_NX_ALLOC_CENSUS=3: everything of =2 plus live objects per site (allocs minus frees),
// to find containers that keep growing (fable29b-hw58 N1). A pointer side table (LiveTable, sharded, 1 pointer in 8
// sampled by address hash so the free side knows without a lookup) remembers each sampled block's site and size; a
// free of a remembered pointer takes it back from that site, whichever role frees it. Every 300 swaps, per role, the
// 12 sites whose live count grew most since the previous line (estimates = sampled x 8):
//   "acensus-live: swap=N <role> n=<live>/kb=<live KiB> +0x<caller>+0x<caller2>:<live_n>/<live_kb>/<delta_n>,..."
// and " live=<n>/<kb> ptab=<used>/<over>" on the acensus: line. Blocks allocated before the census started are not
// known (their frees are ignored), so live counts start near 0 and only growth matters.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "nx/lock_census.h"

namespace nwii::nx::acensus {

inline bool word_on(const char* v) { return v != nullptr && (std::strcmp(v, "2") == 0 || std::strcmp(v, "3") == 0); }
// nxallocgrow: "3" adds the live table.
inline bool live_word(const char* v) { return v != nullptr && std::strcmp(v, "3") == 0; }

inline constexpr unsigned kRoles = lockcensus::kRoles;
inline constexpr unsigned kBuckets = 6;
inline constexpr size_t kWalkMin = 504;  // newlib's large bins (fablealloc)
inline size_t bucket_of(size_t n) {
    return n <= 64 ? 0 : n < kWalkMin ? 1 : n <= 4096 ? 2 : n <= (64u << 10) ? 3 : n <= (1u << 20) ? 4 : 5;
}

// The request the current thread is inside newlib for (lock-hold time split).
enum Req : uint8_t { kReqSmall = 0, kReqMid = 1, kReqBig = 2, kReqNone = 3, kReqs = 4 };
inline uint8_t req_of(size_t n) { return n < kWalkMin ? kReqSmall : n <= 4096 ? kReqMid : kReqBig; }

// Frame-pointer walk (AArch64 / x86-64 frame record: {previous fp, return address}). Fills up to `want` return
// addresses; stops at a record that is not above `sp`, misaligned, more than 1 MiB away or not ascending.
inline unsigned walk_frames(uintptr_t fp, uintptr_t sp, uintptr_t* ra, unsigned want) {
    unsigned n = 0;
    uintptr_t prev = sp;
    while (n < want && fp >= prev && fp - sp < (uintptr_t{1} << 20) && (fp & 15) == 0 && fp != 0) {
        const uintptr_t* rec = reinterpret_cast<const uintptr_t*>(fp);
        if (rec[1] == 0) break;
        ra[n++] = rec[1];
        prev = fp + 16;
        fp = rec[0];
    }
    return n;
}

// (role, caller, caller's caller) -> counts. Key packs role (3 bits) and two offsets in instructions (30 bits each,
// 4 GiB of code). Open addressing; insert is a CAS of an empty key. A probe run that finds no place counts into
// `overflow` (sized so that it stays 0: kSites is far above the distinct sites of a title).
template <size_t N>
class SiteTable {
    static_assert((N & (N - 1)) == 0, "N must be a power of two");

public:
    static uint64_t key_of(uint8_t role, uintptr_t off0, uintptr_t off1) {
        constexpr uint64_t m = (uint64_t{1} << 30) - 1;
        return (uint64_t{role} << 60) | (((off0 >> 2) & m) << 30) | ((off1 >> 2) & m);
    }
    // Returns the slot index (for live_add), or -1 on overflow.
    int32_t add(uint8_t role, uintptr_t off0, uintptr_t off1, size_t size) {
        uint64_t key = key_of(role, off0, off1);
        if (key == 0) key = uint64_t{1} << 63;  // unknown site, role 0
        size_t i = static_cast<size_t>((key * 0x9E3779B97F4A7C15ull) >> 32) & (N - 1);
        for (size_t p = 0; p < kProbe; ++p, i = (i + 1) & (N - 1)) {
            Slot& s = slots_[i];
            uint64_t k = s.key.load(std::memory_order_relaxed);
            if (k == 0) {
                if (s.key.compare_exchange_strong(k, key, std::memory_order_relaxed)) {
                    used_.fetch_add(1, std::memory_order_relaxed);
                    k = key;
                }
            }
            if (k == key) {
                s.n.fetch_add(1, std::memory_order_relaxed);
                if (size >= kWalkMin) s.big.fetch_add(1, std::memory_order_relaxed);
                if (size > 4096) s.huge.fetch_add(1, std::memory_order_relaxed);
                return static_cast<int32_t>(i);
            }
        }
        overflow_.fetch_add(1, std::memory_order_relaxed);
        return -1;
    }
    // nxallocgrow: live objects / bytes of one site (sampled; may go below 0 for a while: a free can race its add).
    void live_add(int32_t i, int64_t dn, int64_t db) {
        if (i < 0 || static_cast<size_t>(i) >= N) return;
        slots_[static_cast<size_t>(i)].live_n.fetch_add(dn, std::memory_order_relaxed);
        slots_[static_cast<size_t>(i)].live_b.fetch_add(db, std::memory_order_relaxed);
    }
    struct Growth {
        uintptr_t off0, off1;
        int64_t live_n, live_b, delta;
    };
    // Top k sites of one role by live-count growth since the last mark_live() (delta > 0 only), descending; also
    // the role's live totals.
    size_t top_growth(uint8_t role, Growth* out, size_t k, int64_t& tot_n, int64_t& tot_b) const {
        size_t filled = 0;
        tot_n = tot_b = 0;
        for (const Slot& s : slots_) {
            const uint64_t key = s.key.load(std::memory_order_relaxed);
            if (key == 0 || ((key >> 60) & 7) != role) continue;
            const int64_t ln = s.live_n.load(std::memory_order_relaxed);
            const int64_t lb = s.live_b.load(std::memory_order_relaxed);
            tot_n += ln;
            tot_b += lb;
            const int64_t d = ln - s.mark;
            if (d <= 0) continue;
            constexpr uint64_t m = (uint64_t{1} << 30) - 1;
            const Growth g{static_cast<uintptr_t>(((key >> 30) & m) << 2), static_cast<uintptr_t>((key & m) << 2), ln,
                           lb, d};
            size_t at = filled < k ? filled : k;
            while (at > 0 && out[at - 1].delta < d) {
                if (at < k) out[at] = out[at - 1];
                --at;
            }
            if (at < k) {
                out[at] = g;
                if (filled < k) ++filled;
            }
        }
        return filled;
    }
    void mark_live() {
        for (Slot& s : slots_) s.mark = s.live_n.load(std::memory_order_relaxed);
    }
    struct Entry {
        uintptr_t off0, off1;
        uint32_t n, big, huge;
    };
    // Top k of one role by count (by_big: by the count of requests >= 504 B), descending. Does not clear.
    size_t top(uint8_t role, bool by_big, Entry* out, size_t k) const {
        size_t filled = 0;
        for (const Slot& s : slots_) {
            const uint32_t n = s.n.load(std::memory_order_relaxed);
            if (n == 0) continue;
            const uint64_t key = s.key.load(std::memory_order_relaxed);
            if (((key >> 60) & 7) != role) continue;
            const uint32_t big = s.big.load(std::memory_order_relaxed);
            const uint32_t rank = by_big ? big : n;
            if (rank == 0) continue;
            constexpr uint64_t m = (uint64_t{1} << 30) - 1;
            const Entry e{static_cast<uintptr_t>(((key >> 30) & m) << 2), static_cast<uintptr_t>((key & m) << 2), n, big,
                          s.huge.load(std::memory_order_relaxed)};
            size_t at = filled < k ? filled : k;
            while (at > 0 && (by_big ? out[at - 1].big : out[at - 1].n) < rank) {
                if (at < k) out[at] = out[at - 1];
                --at;
            }
            if (at < k) {
                out[at] = e;
                if (filled < k) ++filled;
            }
        }
        return filled;
    }
    // Counts restart; keys stay (steady state: one probe + atomic adds).
    void clear_counts() {
        for (Slot& s : slots_) {
            s.n.store(0, std::memory_order_relaxed);
            s.big.store(0, std::memory_order_relaxed);
            s.huge.store(0, std::memory_order_relaxed);
        }
    }
    uint64_t used() const { return used_.load(std::memory_order_relaxed); }
    uint64_t take_overflow() { return overflow_.exchange(0, std::memory_order_relaxed); }

private:
    static constexpr size_t kProbe = 64;
    struct Slot {
        std::atomic<uint64_t> key{};
        std::atomic<uint32_t> n{}, big{}, huge{};
        std::atomic<int64_t> live_n{}, live_b{};  // nxallocgrow (word 3)
        int64_t mark{};                           // live_n at the previous line (line thread only)
    };
    std::array<Slot, N> slots_{};
    std::atomic<uint64_t> used_{}, overflow_{};
};

// Which role allocated a pointer: a lossy 4-way cache. Per-frame blocks are freed long before their entry is
// replaced; long-lived ones may be evicted, then their free is not "known" (the line prints cross / known).
template <size_t Sets>
class RoleCache {
    static_assert((Sets & (Sets - 1)) == 0, "Sets must be a power of two");

public:
    void put(const void* p, uint8_t role) {
        const uint64_t a = reinterpret_cast<uintptr_t>(p);
        const uint64_t e = (a << 8) | role;
        std::atomic<uint64_t>* w = set_of(a);
        for (unsigned i = 0; i < 4; ++i) {
            const uint64_t v = w[i].load(std::memory_order_relaxed);
            if (v == 0 || (v >> 8) == a) {
                w[i].store(e, std::memory_order_relaxed);
                return;
            }
        }
        w[(a >> 4 ^ next_.fetch_add(1, std::memory_order_relaxed)) & 3].store(e, std::memory_order_relaxed);
    }
    // The allocating role, or -1; forgets the pointer.
    int take(const void* p) {
        const uint64_t a = reinterpret_cast<uintptr_t>(p);
        std::atomic<uint64_t>* w = set_of(a);
        for (unsigned i = 0; i < 4; ++i) {
            const uint64_t v = w[i].load(std::memory_order_relaxed);
            if (v != 0 && (v >> 8) == a) {
                w[i].store(0, std::memory_order_relaxed);
                return static_cast<int>(v & 0xff);
            }
        }
        return -1;
    }

private:
    std::atomic<uint64_t>* set_of(uint64_t a) {
        return &way_[(static_cast<size_t>(((a >> 4) * 0x9E3779B97F4A7C15ull) >> 32) & (Sets - 1)) * 4];
    }
    std::array<std::atomic<uint64_t>, Sets * 4> way_{};
    std::atomic<uint32_t> next_{};
};

// nxallocgrow: 1 block in 2^kLiveShift is tracked, chosen by address so alloc and free agree without a lookup.
inline constexpr unsigned kLiveShift = 3;
inline int64_t est(int64_t sampled) { return sampled * (int64_t{1} << kLiveShift); }
inline bool live_sampled(const void* p) {
    const uint64_t a = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(p)) >> 4;
    return ((a * 0x9E3779B97F4A7C15ull) >> (64 - kLiveShift)) == 0;
}
// Yield hook for the shard spin (NX: svcSleepThread(0)); nullptr = plain spin (host tests).
inline void (*g_live_yield)() = nullptr;

// Pointer -> (site slot, size) for the sampled blocks. Shards of linear-probing tables, each behind a tiny spin lock
// (a few probes held); deletion by backward shift, so no tombstones and lookups end at the first empty entry. Never
// allocates. A shard more than 7/8 full refuses inserts (counted in over()).
template <size_t Shards, size_t PerShard>
class LiveTable {
    static_assert((Shards & (Shards - 1)) == 0 && (PerShard & (PerShard - 1)) == 0);

public:
    struct Ent {
        uintptr_t p;
        int32_t site;
        uint32_t size;
    };
    // false: no room (not tracked). *old: an entry for the same address that was never freed through the wraps
    // (replaced; the caller takes it off its site), old->p == 0 if none.
    bool insert(const void* ptr, int32_t site, uint32_t size, Ent* old) {
        const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
        old->p = 0;
        Shard& sh = shard_of(p);
        Guard g(sh);
        size_t i = home(p);
        for (size_t probe = 0; probe < kProbe; ++probe, i = (i + 1) & (PerShard - 1)) {
            Ent& e = sh.e[i];
            if (e.p == p) {
                *old = e;
                e.site = site;
                e.size = size;
                return true;
            }
            if (e.p == 0) {
                if (sh.used >= PerShard / 8 * 7) break;
                e = Ent{p, site, size};
                ++sh.used;
                used_.fetch_add(1, std::memory_order_relaxed);
                return true;
            }
        }
        over_.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    // Removes the pointer; false if it is not tracked.
    bool take(const void* ptr, Ent* out) {
        const uintptr_t p = reinterpret_cast<uintptr_t>(ptr);
        Shard& sh = shard_of(p);
        Guard g(sh);
        size_t i = home(p);
        for (size_t probe = 0; probe < PerShard; ++probe, i = (i + 1) & (PerShard - 1)) {
            Ent& e = sh.e[i];
            if (e.p == 0) return false;
            if (e.p != p) continue;
            *out = e;
            // backward-shift delete
            size_t hole = i, j = i;
            for (;;) {
                j = (j + 1) & (PerShard - 1);
                if (sh.e[j].p == 0) break;
                const size_t k = home(sh.e[j].p);
                // move j into the hole unless its home lies cyclically in (hole, j]
                const bool in = hole <= j ? (k > hole && k <= j) : (k > hole || k <= j);
                if (!in) {
                    sh.e[hole] = sh.e[j];
                    hole = j;
                }
            }
            sh.e[hole].p = 0;
            --sh.used;
            used_.fetch_sub(1, std::memory_order_relaxed);
            return true;
        }
        return false;
    }
    uint64_t used() const { return used_.load(std::memory_order_relaxed); }
    uint64_t over() const { return over_.load(std::memory_order_relaxed); }

private:
    static constexpr size_t kProbe = 128;
    struct alignas(64) Shard {
        std::atomic<bool> mu{false};
        uint32_t used{};
        Ent e[PerShard]{};
    };
    struct Guard {
        explicit Guard(Shard& s) : sh(s) {
            unsigned spins = 0;
            while (sh.mu.exchange(true, std::memory_order_acquire)) {
                while (sh.mu.load(std::memory_order_relaxed)) {
                    if (++spins > 256 && g_live_yield != nullptr) {
                        g_live_yield();
                        spins = 0;
                    }
                }
            }
        }
        ~Guard() { sh.mu.store(false, std::memory_order_release); }
        Shard& sh;
    };
    static uint64_t mix(uintptr_t p) {
        uint64_t h = (static_cast<uint64_t>(p) >> 4) * 0xC2B2AE3D27D4EB4Full;
        return h ^ (h >> 29);
    }
    Shard& shard_of(uintptr_t p) { return shards_[mix(p) & (Shards - 1)]; }
    static size_t home(uintptr_t p) { return static_cast<size_t>(mix(p) >> 20) & (PerShard - 1); }
    std::array<Shard, Shards> shards_{};
    std::atomic<uint64_t> used_{}, over_{};
};

inline constexpr size_t kSites = size_t{1} << 15;      // ~768 KiB
inline constexpr size_t kRoleSets = size_t{1} << 15;   // x4 ways x 8 B = 1 MiB

// Built only when the word is on (~2.6 MiB; word 3: + 4 MiB live table).
class Census {
public:
    using Live = LiveTable<64, 4096>;
    // The live table comes from malloc (+ placement new), not operator new: a census that hooks operator new
    // must not see (or recurse into) its own table.
    explicit Census(bool live = false) : live_(live ? make_live() : nullptr) {}
    bool live() const { return live_ != nullptr; }
    // role < kRoles (else counted as other). off0 / off1: the site's two return addresses as .elf offsets.
    void on_alloc(uint8_t role, size_t n, const void* p, uintptr_t off0, uintptr_t off1) {
        role = role < kRoles ? role : 0;
        roles_[role].bucket[bucket_of(n)].fetch_add(1, std::memory_order_relaxed);
        if (p != nullptr) owners_.put(p, role);
        const int32_t site = sites_.add(role, off0, off1, n);
        if (live_ != nullptr && p != nullptr && live_sampled(p)) {
            const uint32_t sz = n > 0xFFFFFFFFu ? 0xFFFFFFFFu : static_cast<uint32_t>(n);
            Live::Ent old{};
            if (site >= 0 && live_->insert(p, site, sz, &old)) sites_.live_add(site, 1, sz);
            if (old.p != 0) sites_.live_add(old.site, -1, -static_cast<int64_t>(old.size));
        }
    }
    void on_free(uint8_t role, const void* p) {
        if (p == nullptr) return;
        if (live_ != nullptr && live_sampled(p)) {
            Live::Ent e{};
            if (live_->take(p, &e)) sites_.live_add(e.site, -1, -static_cast<int64_t>(e.size));
        }
        role = role < kRoles ? role : 0;
        Role& r = roles_[role];
        r.frees.fetch_add(1, std::memory_order_relaxed);
        const int from = owners_.take(p);
        if (from < 0) return;
        r.known.fetch_add(1, std::memory_order_relaxed);
        if (from != role) r.cross.fetch_add(1, std::memory_order_relaxed);
    }
    void on_newlib(uint8_t role, uint8_t req, uint64_t ticks) {
        roles_[role < kRoles ? role : 0].nl[req < kReqs ? req : kReqNone].fetch_add(ticks, std::memory_order_relaxed);
    }
    uint64_t overflow() const { return over_total_; }
    uint64_t sites_used() const { return sites_.used(); }

    // Called by one thread at a frame boundary; counts since the previous call, per frame.
    std::string format_lines(uint64_t swap) {
        const uint64_t frames = swap > last_swap_ ? swap - last_swap_ : 1;
        last_swap_ = swap;
        const double f = static_cast<double>(frames);
        char buf[200];
        std::snprintf(buf, sizeof buf, "acensus: swap=%llu frames=%llu", static_cast<unsigned long long>(swap),
                      static_cast<unsigned long long>(frames));
        std::string out = buf, detail;
        for (uint8_t r = 0; r < kRoles; ++r) {
            Role& c = roles_[r];
            uint64_t b[kBuckets], nl[kReqs], total = 0;
            for (unsigned i = 0; i < kBuckets; ++i) total += b[i] = c.bucket[i].exchange(0, std::memory_order_relaxed);
            for (unsigned i = 0; i < kReqs; ++i) total += nl[i] = c.nl[i].exchange(0, std::memory_order_relaxed);
            const uint64_t fr = c.frees.exchange(0, std::memory_order_relaxed);
            const uint64_t kn = c.known.exchange(0, std::memory_order_relaxed);
            const uint64_t cr = c.cross.exchange(0, std::memory_order_relaxed);
            if (total + fr == 0) continue;
            std::snprintf(buf, sizeof buf,
                          " %s=%.1f/%.1f/%.1f/%.1f/%.1f/%.1f f=%.1f xfree=%.1f/%.1f nlms=%.3f/%.3f/%.3f/%.3f",
                          lockcensus::role_name(r), b[0] / f, b[1] / f, b[2] / f, b[3] / f, b[4] / f, b[5] / f, fr / f,
                          cr / f, kn / f, nl[0] / lockcensus::kTicksPerMs / f, nl[1] / lockcensus::kTicksPerMs / f,
                          nl[2] / lockcensus::kTicksPerMs / f, nl[3] / lockcensus::kTicksPerMs / f);
            out += buf;
            append_top(detail, "acensus-top", swap, r, false, 24, f);
            append_top(detail, "acensus-big", swap, r, true, 12, f);
        }
        if (live_ != nullptr) {
            int64_t all_n = 0, all_b = 0;
            for (uint8_t r = 0; r < kRoles; ++r) append_live(detail, swap, r, all_n, all_b);
            sites_.mark_live();
            std::snprintf(buf, sizeof buf, " live=%lld/%lld ptab=%llu/%llu",
                          static_cast<long long>(est(all_n)), static_cast<long long>(est(all_b) / 1024),
                          static_cast<unsigned long long>(live_->used()), static_cast<unsigned long long>(live_->over()));
            out += buf;
        }
        sites_.clear_counts();
        const uint64_t o = sites_.take_overflow();
        over_total_ += o;
        std::snprintf(buf, sizeof buf, " sites=%llu over=%llu\n", static_cast<unsigned long long>(sites_.used()),
                      static_cast<unsigned long long>(o));
        out += buf;
        return out + detail;
    }

private:
    void append_top(std::string& out, const char* tag, uint64_t swap, uint8_t r, bool by_big, size_t k, double f) const {
        SiteTable<kSites>::Entry e[24];
        const size_t n = sites_.top(r, by_big, e, k < 24 ? k : 24);
        if (n == 0) return;
        char buf[128];
        std::snprintf(buf, sizeof buf, "%s: swap=%llu %s ", tag, static_cast<unsigned long long>(swap),
                      lockcensus::role_name(r));
        out += buf;
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(buf, sizeof buf, "%s+0x%llx+0x%llx:%.1f/%.1f/%.1f", i ? "," : "",
                          static_cast<unsigned long long>(e[i].off0), static_cast<unsigned long long>(e[i].off1),
                          e[i].n / f, e[i].big / f, e[i].huge / f);
            out += buf;
        }
        out += '\n';
    }
    // nxallocgrow: "acensus-live:" for one role (estimates = sampled << kLiveShift); adds the role's totals.
    void append_live(std::string& out, uint64_t swap, uint8_t r, int64_t& all_n, int64_t& all_b) const {
        SiteTable<kSites>::Growth g[12];
        int64_t tn = 0, tb = 0;
        const size_t n = sites_.top_growth(r, g, 12, tn, tb);
        all_n += tn;
        all_b += tb;
        if (n == 0 && tn == 0) return;
        char buf[160];
        std::snprintf(buf, sizeof buf, "acensus-live: swap=%llu %s n=%lld/kb=%lld ", static_cast<unsigned long long>(swap),
                      lockcensus::role_name(r), static_cast<long long>(est(tn)),
                      static_cast<long long>(est(tb) / 1024));
        out += buf;
        for (size_t i = 0; i < n; ++i) {
            std::snprintf(buf, sizeof buf, "%s+0x%llx+0x%llx:%lld/%lld/%lld", i ? "," : "",
                          static_cast<unsigned long long>(g[i].off0), static_cast<unsigned long long>(g[i].off1),
                          static_cast<long long>(est(g[i].live_n)),
                          static_cast<long long>(est(g[i].live_b) / 1024),
                          static_cast<long long>(est(g[i].delta)));
            out += buf;
        }
        out += '\n';
    }
    struct alignas(64) Role {
        std::atomic<uint64_t> bucket[kBuckets]{}, nl[kReqs]{}, frees{}, known{}, cross{};
    };
    std::array<Role, kRoles> roles_{};
    SiteTable<kSites> sites_;
    RoleCache<kRoleSets> owners_;
    struct LiveFree {
        void operator()(Live* l) const {
            l->~Live();
            std::free(l);
        }
    };
    static Live* make_live() {
        void* m = std::malloc(sizeof(Live));
        return m != nullptr ? ::new (m) Live() : nullptr;
    }
    std::unique_ptr<Live, LiveFree> live_;
    uint64_t last_swap_{}, over_total_{};
};

}  // namespace nwii::nx::acensus
