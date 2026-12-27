#pragma once

// nxgen (2026-12-23): generation-keyed residency (nx3x brief 2).
//
// Today a draw's by-reference inputs are copied on the guest thread
// (live_snap_capture) and then hashed again on the render thread
// (StreamCache::span_signature, texture content signatures) to prove nothing
// changed. Both sides do the work to discover that nothing changed.
//
// The Wii U contract makes a cheaper answer legal: the GPU reads RAM, so a
// title must make CPU writes visible (DCFlushRange / DCStoreRange /
// GX2Invalidate) before the GPU reads them. Every such notification, and every
// host-side write into guest memory (HLE memcpy / memset / FS reads / DMAE /
// stream-out landing / readbacks through GuestMemory's bulk writers), bumps a
// write generation on the 4 KiB pages it covers. A range whose generation did
// not move has the bytes it had when it was last copied or hashed, so it is
// neither copied nor hashed again.
//
// A guest write with no notification breaks that (stale data). Words:
//   NWIIU_NX_GEN_VERIFY=1  no behaviour change: every reuse that WOULD happen is
//                          checked against the bytes / signature computed the
//                          old way; mismatches are counted per kind and the
//                          first ones logged ("nxgen-mismatch").
//   NWIIU_NX_GEN=1         fast mode: unchanged ranges are served from a
//                          retained copy (guest side) and their signatures are
//                          reused (render side). With VERIFY=1 too, every reuse
//                          is still checked and a mismatch falls back to a
//                          fresh copy / hash (safe, slower).
//   NWIIU_NX_GEN_KINDS     comma list of ublock,index,vertex,tex,span or all.
//                          nxL1: "shader" (never implied by all) keys the per-program
//                          shader hash memo by write generation: a draw whose shader
//                          descriptors and programs did not move reads no guest word.
//                          Default fast: index,vertex,tex,span (ublock only after
//                          a verify table with 0 ublock mismatches); verify: all.
//   NWIIU_NX_GEN_MB        retained-copy store, MiB (default 16; taken from the
//                          snapshot arena when NWIIU_RENDER_THREAD_SNAP_MB is unset)
//   NWIIU_NX_GEN_MIN       smallest range served by the store (default 256 B)
//   NWIIU_NX_GEN_COMPARE=N nxL1 (default 0 = off): a retained range of at most N bytes whose
//                          generation moved is compared with the live bytes; equal = the
//                          block and its index scan are kept (index ranges were never
//                          reused: every one was bumped each frame).
//   NWIIU_NX_GEN_SHIFT=1   nximport (fablemain item 8, default off): the store's hash table
//                          deletes in place (backward-shift, linear probing) instead of
//                          rebuilding all 32 Ki slots after every erase and after each
//                          swap's idle sweep (Store::rebuild, ~1 ms/f on the Switch). Same
//                          set of mapped keys; only slot positions / retire order differ.
//   NWIIU_NX_GEN_WHO=1     nxL1 diag: per kind, which bump source moved the ranges that
//                          could not be reused ("who(fresh/f by source)" on the nxgen line).
//   NWIIU_NX_GEN_INVAL     which GX2Invalidate calls bump (nxgen2, see inval_action):
//                          unset/"all" = every call (no range = everything, the
//                          nxgen behaviour); "narrow" = only CPU-mode calls (bit
//                          0x40) bump as before, GPU-cache-only calls bump just
//                          their range and never everything; "cpu" = GPU-cache-only
//                          calls never bump.
// Both default off. With both off nothing here is allocated and every hook is
// one relaxed load of a null pointer.

#include <algorithm>
#include <array>
#include <cstdio>
#include "runtime/nx_count.h"
#include "runtime/fast_tls.h"  // nxswhd49: per-thread stat slot without a TLS call
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <utility>
#include <vector>

namespace nwii::runtime::wgen {

// ---------------------------------------------------------------- sources
enum Source : uint8_t {
    kSrcDcFlush,     // DCFlushRange(NoSync)
    kSrcDcStore,     // DCStoreRange(NoSync)
    kSrcDcInval,     // DCInvalidateRange
    kSrcDcZero,      // DCZeroRange
    kSrcGx2Inval,    // GX2Invalidate with a range
    kSrcGx2InvalAll, // GX2Invalidate without a usable range (bumps everything)
    kSrcMemWrite,    // GuestMemory bulk writers (write_bytes / fill / move / bulk / mark_written)
    kSrcDma,         // DMAECopyMem / DMAEFillMem
    kSrcStreamOut,   // stream-out landing in guest memory
    kSrcFs,          // FS reads (byte-loop fallback; the bulk path is kSrcMemWrite)
    kSrcOther,
    kSrcGx2InvalSkip, // nxgen2: GX2Invalidate that bumped nothing (counted only, NWIIU_NX_GEN_INVAL)
    kSources
};
inline constexpr const char* kSourceNames[kSources] = {
    "dcflush", "dcstore", "dcinval", "dczero", "gx2inv", "gx2inv_all",
    "memwrite", "dma", "streamout", "fs", "other", "gx2inv_skip"};

// ---------------------------------------------------------------- GX2Invalidate (nxgen2)
// GX2InvalidateMode bits (WUT gx2/enum.h, Decaf gx2_enum.h). Only CPU (0x40)
// is "the CPU wrote this range, flush it to RAM" (Decaf: DCFlushRange on the
// range). Every other bit is a GPU-side cache action (SurfaceSync: vertex /
// texture / constant / shader caches, CB/DB, stream-out, export): it makes the
// GPU re-read RAM but moves no data. RAM only changes through a writer, and
// every GPU-side writer of guest RAM bumps at its own hook (stream-out landing,
// DMAE, surface copy / clear / depth-convert fallbacks and readbacks through
// GuestMemory's bulk writers, movie frames). Render-to-texture without a
// readback never writes guest RAM (the host texture owns the data).
inline constexpr uint32_t kInvAttrib = 0x01, kInvTexture = 0x02, kInvUniform = 0x04,
                          kInvShader = 0x08, kInvColor = 0x10, kInvDepth = 0x20, kInvCpu = 0x40,
                          kInvStreamOut = 0x80, kInvExport = 0x100, kInvModeMask = 0x1FF;
enum class InvalPolicy : uint8_t { all = 0, narrow = 1, cpu = 2 };
inline constexpr const char* kInvalPolicyNames[3] = {"all", "narrow", "cpu"};
enum class InvalAction : uint8_t { none, range, all };
// size 0 / 0xFFFFFFFF = no usable range (Decaf: -1 flushes everything; size 0
// carries no range either). mode 0 = GX2_INVALIDATE_MODE_NONE (returns early).
inline constexpr bool inval_has_range(uint32_t size) { return size != 0 && size != 0xFFFFFFFFu; }
inline constexpr InvalAction inval_action(InvalPolicy p, uint32_t mode, uint32_t size) {
    if ((mode & kInvModeMask) == 0) return InvalAction::none;
    const bool ranged = inval_has_range(size);
    if (p == InvalPolicy::all || (mode & kInvCpu) != 0) return ranged ? InvalAction::range : InvalAction::all;
    if (p == InvalPolicy::narrow && ranged) return InvalAction::range;
    return InvalAction::none;
}
// unset / unknown -> all (the nxgen default)
inline InvalPolicy parse_inval(const char* v) {
    if (v == nullptr) return InvalPolicy::all;
    const std::string_view s(v);
    if (s == "narrow") return InvalPolicy::narrow;
    if (s == "cpu") return InvalPolicy::cpu;
    return InvalPolicy::all;
}

// ---------------------------------------------------------------- kinds
// 0..4 are the snapshot kinds of live_snap_capture (rthread kSnap*).
enum Kind : uint32_t {
    kTexdesc = 0,
    kSampler = 1,
    kUblock = 2,
    kIndex = 3,
    kVertex = 4,
    kTexture = 5,  // render side: texture image content signature
    kSpan = 6,     // render side: vertex span signature (StreamCache)
    // nxL1: render side, per-program shader content hash (drawprep::ShaderMemo).
    // Not part of "all" (kAllKinds): named explicitly, e.g. NWIIU_NX_GEN_KINDS=all,shader.
    kShader = 7,
    kKinds = 8
};
inline constexpr const char* kKindNames[kKinds] = {"texdesc", "sampler", "ublock", "index",
                                                   "vertex", "tex", "span", "shader"};
inline constexpr uint32_t bit(Kind k) { return 1u << k; }
inline constexpr uint32_t kDefaultFastKinds = bit(kIndex) | bit(kVertex) | bit(kTexture) | bit(kSpan);
inline constexpr uint32_t kAllKinds = bit(kUblock) | bit(kIndex) | bit(kVertex) | bit(kTexture) | bit(kSpan);

struct Config {
    bool fast{};
    bool verify{};
    uint32_t kinds{};
    uint32_t store_mb{16};
    uint32_t min_bytes{256};
    uint32_t compare_max{};  // nxL1 NWIIU_NX_GEN_COMPARE (bytes; 0 = off)
    bool shift_erase{};      // nximport NWIIU_NX_GEN_SHIFT
    InvalPolicy inval{InvalPolicy::all};
    bool on() const { return fast || verify; }
    bool has(Kind k) const { return on() && (kinds & bit(k)) != 0; }
};

inline bool parse_flag(const char* v) { return v != nullptr && v[0] == '1' && v[1] == '\0'; }

// "ublock,index" / "all" / "" -> kind bits (unknown names ignored); nullptr -> `fallback`
inline uint32_t parse_kinds(const char* v, uint32_t fallback) {
    if (v == nullptr) return fallback;
    std::string_view s(v);
    uint32_t out = 0;
    while (!s.empty()) {
        const size_t comma = s.find(',');
        const std::string_view name = s.substr(0, comma);
        if (name == "all") out |= kAllKinds;
        for (uint32_t k = kUblock; k < kKinds; ++k)
            if (name == kKindNames[k]) out |= 1u << k;
        if (comma == std::string_view::npos) break;
        s.remove_prefix(comma + 1);
    }
    return out;
}

inline uint32_t parse_u32(const char* v, uint32_t fallback, uint32_t lo, uint32_t hi) {
    if (v == nullptr || *v == '\0') return fallback;
    char* end = nullptr;
    const unsigned long n = std::strtoul(v, &end, 10);
    if (end == v || *end != '\0') return fallback;
    return static_cast<uint32_t>(std::clamp<unsigned long>(n, lo, hi));
}

inline Config parse(const char* gen, const char* verify, const char* kinds, const char* mb,
                    const char* min_bytes) {
    Config c;
    c.fast = parse_flag(gen);
    c.verify = parse_flag(verify);
    c.kinds = parse_kinds(kinds, c.fast ? kDefaultFastKinds : kAllKinds);
    c.store_mb = parse_u32(mb, 16, 1, 256);
    c.min_bytes = parse_u32(min_bytes, 256, 16, 1u << 20);
    return c;
}

inline Config config_from_env() {
    Config c = parse(std::getenv("NWIIU_NX_GEN"), std::getenv("NWIIU_NX_GEN_VERIFY"),
                     std::getenv("NWIIU_NX_GEN_KINDS"), std::getenv("NWIIU_NX_GEN_MB"),
                     std::getenv("NWIIU_NX_GEN_MIN"));
    c.inval = parse_inval(std::getenv("NWIIU_NX_GEN_INVAL"));
    c.compare_max = parse_u32(std::getenv("NWIIU_NX_GEN_COMPARE"), 0, 0, 1u << 20);
    c.shift_erase = parse_flag(std::getenv("NWIIU_NX_GEN_SHIFT"));
    return c;
}

// nxcapdiet commit 2: how Map counts its bump statistics (bumps per source, pages bumped; the "nxgen:" line).
// per_thread (default): plain per-thread counters (relaxed load + store, no read-modify-write) summed when
// read; on an ARMv8.0 core this drops two of the four atomic RMWs of every bump. atomic: the old shared
// fetch_add counters, the way back (NWIIU_NX_GEN_STATS=atomic). Statistics only: the clock, page raises and
// every generation are the same in both modes.
enum class StatsMode : uint8_t { per_thread, atomic };
inline StatsMode parse_stats_mode(const char* v) {
    return v != nullptr && std::string_view(v) == "atomic" ? StatsMode::atomic : StatsMode::per_thread;
}

// ---------------------------------------------------------------- the map
// Write generation per 4 KiB guest page. One global clock hands out
// generations; a bump stores the new value into every covered page with
// fetch-max, so a page's generation only grows and the max over a range
// changes whenever any page in it was bumped. Lock-free (DCFlushRange is a
// gate-free leaf import; bumps come from every guest and host thread).
// nxswhd49: the Map statistics' per-thread slot cache through a libnx user TLS slot (runtime/fast_tls.h).
// -1 = thread_local path (default). Enabled once at boot by the platform (NWIIU_NX_FAST_TLS=1), before the
// threads that bump exist; a thread that already bumped keeps counting into its old slot through find_slot.
inline std::atomic<int>& fast_stat_slot() {
    static std::atomic<int> s{-1};
    return s;
}
inline bool enable_fast_stats() {
    if (fast_stat_slot().load(std::memory_order_relaxed) >= 0) return true;
    const int s = fasttls::alloc();
    if (s < 0) return false;
    fast_stat_slot().store(s, std::memory_order_relaxed);
    return true;
}

class Map {
public:
    static constexpr unsigned kPageShift = 12;
    static constexpr uint64_t kPages = uint64_t{1} << (32 - kPageShift);
    // Past this the clock is treated as worn out: nothing is reused any more
    // (a u32 page generation could otherwise repeat after a wrap). The clock
    // stops here for good (tick()): it must never wrap, or usable() would turn
    // true again while pages still hold generations near 2^32 that no new bump
    // can raise, and every generation-keyed cache would serve stale bytes.
    static constexpr uint32_t kLimit = 0xF0000000u;

    Map() : pages_(new std::atomic<uint32_t>[kPages]()), id_(next_id()) {
        stats_atomic_ = parse_stats_mode(std::getenv("NWIIU_NX_GEN_STATS")) == StatsMode::atomic;
    }
    Map(const Map&) = delete;
    Map& operator=(const Map&) = delete;

    // [address, address + size) was written (or made visible). Returns the new generation.
    uint32_t bump(uint32_t address, uint64_t size, Source src) {
        if (size == 0) return now();
        const uint32_t g = tick();
        const uint64_t end = std::min<uint64_t>(uint64_t{address} + size, uint64_t{1} << 32);
        const uint64_t first = address >> kPageShift, last = (end - 1) >> kPageShift;
        for (uint64_t p = first; p <= last; ++p) raise(pages_[p], g);
        if (who_) {  // nxL1 diag: last source per page (racy by design, a census)
            for (uint64_t p = first; p <= last; ++p) who_[p].store(src, std::memory_order_relaxed);
        }
        count_bump(src, last - first + 1);
        if (observer_ != nullptr) [[unlikely]] observer_(observer_ctx_, address, size, src);
        return g;
    }
    // tests only (revA): called on the bumping thread after every ranged bump,
    // so a test can check that the bytes had already landed when it happened.
    using Observer = void (*)(void* ctx, uint32_t address, uint64_t size, Source src);
    void set_observer_for_test(Observer fn, void* ctx) {
        observer_ctx_ = ctx;
        observer_ = fn;
    }
    // nxL1 diag NWIIU_NX_GEN_WHO=1: remember which source bumped each page last,
    // so a range that is never reused can name its writer (range_who). Call
    // before any bump is of interest; 1 byte per page (1 MiB), only when on.
    void enable_who() {
        if (!who_) {
            who_.reset(new std::atomic<uint8_t>[kPages]);
            for (uint64_t p = 0; p < kPages; ++p) who_[p].store(kSources, std::memory_order_relaxed);
        }
    }
    bool who_enabled() const { return who_ != nullptr; }
    // Source of the newest bump over the range: kSrcGx2InvalAll when a bump-all
    // is the newest, kSources when never bumped or the census is off.
    uint8_t range_who(uint32_t address, uint64_t size) const {
        if (!who_ || size == 0) return kSources;
        uint32_t g = all_.load(std::memory_order_acquire);
        uint8_t who = g != 0 ? uint8_t{kSrcGx2InvalAll} : uint8_t{kSources};
        const uint64_t end = std::min<uint64_t>(uint64_t{address} + size, uint64_t{1} << 32);
        const uint64_t first = address >> kPageShift, last = (end - 1) >> kPageShift;
        for (uint64_t p = first; p <= last; ++p) {
            const uint32_t pg = pages_[p].load(std::memory_order_acquire);
            if (pg > g) {
                g = pg;
                who = who_[p].load(std::memory_order_relaxed);
            }
        }
        return who;
    }
    // Everything may have changed (GX2Invalidate with no usable range).
    uint32_t bump_all(Source src) {
        const uint32_t g = tick();
        raise(all_, g);
        count_bump(src, 0);
        return g;
    }
    // Generation of a range: the newest bump that touched any of its pages.
    uint32_t range_gen(uint32_t address, uint64_t size) const {
        uint32_t g = all_.load(std::memory_order_acquire);
        if (size == 0) return g;
        const uint64_t end = std::min<uint64_t>(uint64_t{address} + size, uint64_t{1} << 32);
        const uint64_t first = address >> kPageShift, last = (end - 1) >> kPageShift;
        for (uint64_t p = first; p <= last; ++p)
            g = std::max(g, pages_[p].load(std::memory_order_acquire));
        return g;
    }
    // The newest generation handed out. Every bump with a generation <= now()
    // started before this call returned.
    uint32_t now() const { return clock_.load(std::memory_order_acquire); }
    bool usable() const { return now() < kLimit; }

    // Counted under `src`, nothing bumped (a GX2Invalidate the policy filtered out).
    void count_only(Source src) { count_bump(src, 0); }
    // nxgen2: GX2Invalidate per policy (set once by the renderer before any
    // entry is keyed; relaxed is enough, a policy change is not ordered with data).
    InvalAction invalidate(uint32_t mode, uint32_t buffer, uint32_t size) {
        const InvalAction a = inval_action(inval_policy(), mode, size);
        const uint32_t m = mode & kInvModeMask;
        if (a == InvalAction::all) {
            inv_all_mode_[m].fetch_add(1, std::memory_order_relaxed);
            bump_all(kSrcGx2InvalAll);
        } else if (a == InvalAction::range) {
            bump(buffer, size, kSrcGx2Inval);
        } else if (m != 0) {
            if (!inval_has_range(size)) inv_all_mode_[m].fetch_add(1, std::memory_order_relaxed);
            count_only(kSrcGx2InvalSkip);
        }
        return a;
    }
    void set_inval_policy(InvalPolicy p) { inval_policy_.store(static_cast<uint8_t>(p), std::memory_order_relaxed); }
    InvalPolicy inval_policy() const { return static_cast<InvalPolicy>(inval_policy_.load(std::memory_order_relaxed)); }
    // GX2Invalidate calls without a usable range, per mode (bumped or skipped), cumulative.
    uint64_t inval_all_mode(uint32_t mode) const { return inv_all_mode_[mode & kInvModeMask].load(std::memory_order_relaxed); }

    // Totals over both counter forms (exact on the bumping thread and after a join; a reader racing
    // other threads' bumps sees each thread's count as of a moment, as with the atomic form).
    uint64_t bumps(Source s) const {
        uint64_t v = bumps_[s].load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(slots_mutex_);
        for (const auto& slot : slots_) v += slot->bumps[s].load(std::memory_order_relaxed);
        return v;
    }
    uint64_t pages_bumped() const {
        uint64_t v = pages_bumped_.load(std::memory_order_relaxed);
        std::lock_guard<std::mutex> lock(slots_mutex_);
        for (const auto& slot : slots_) v += slot->pages.load(std::memory_order_relaxed);
        return v;
    }
    // tests: pick the counter form (sums stay correct across a switch)
    void set_stats_mode_for_test(StatsMode m) { stats_atomic_ = m == StatsMode::atomic; }
    bool stats_atomic() const { return stats_atomic_; }

    // tests only: start the clock near the limit
    void set_clock_for_test(uint32_t v) { clock_.store(v, std::memory_order_release); }

private:
    // one thread's counters (written by that thread only; summed under slots_mutex_)
    struct StatSlot {
        std::atomic<uint64_t> bumps[kSources]{};
        std::atomic<uint64_t> pages{};
        const void* thread_key{};
    };
    static void plain_add(std::atomic<uint64_t>& a, uint64_t v) {
        a.store(a.load(std::memory_order_relaxed) + v, std::memory_order_relaxed);  // single writer
    }
    static uint64_t next_id() {
        static std::atomic<uint64_t> id{1};
        return id.fetch_add(1, std::memory_order_relaxed);
    }
    struct SlotCache {
        uint64_t map_id;
        StatSlot* slot;
    };
    static SlotCache& slot_cache() {
        // nxswhd49 (swhd row 10, NWIIU_NX_FAST_TLS=1): every bump (~6k/f on HW: memwrite, dcflush, dczero) read
        // this through `bl __aarch64_read_tp`; with the fast slot it is one mrs + load (fast_tls.h).
        const int fs = fast_stat_slot().load(std::memory_order_relaxed);
        if (fs >= 0) {
            if (void* p = fasttls::get(fs)) return *static_cast<SlotCache*>(p);
            return claim_fast_cache(fs);
        }
        thread_local SlotCache c{0, nullptr};
        return c;
    }
    // First bump of a thread with the fast slot: its cache lives on the heap (one per thread, never freed: a few
    // dozen bytes per thread that ever bumped; its address stays the thread's key in slots_).
    [[gnu::noinline]] static SlotCache& claim_fast_cache(int fs) {
        auto* c = new SlotCache{0, nullptr};
        fasttls::set(fs, c);
        return *c;
    }
    // Slow path: this thread's slot in this map (found again if the thread alternates between maps).
    StatSlot* find_slot(SlotCache& c) {
        const void* key = &c;  // unique per live thread
        std::lock_guard<std::mutex> lock(slots_mutex_);
        StatSlot* slot = nullptr;
        for (const auto& sl : slots_)
            if (sl->thread_key == key) slot = sl.get();
        if (slot == nullptr) {  // a reused key (exited thread) keeps its slot: the sums do not change
            slots_.push_back(std::make_unique<StatSlot>());
            slot = slots_.back().get();
            slot->thread_key = key;
        }
        c = {id_, slot};
        return slot;
    }
    void count_bump(Source src, uint64_t pages) {
        if (stats_atomic_) {
            bumps_[src].fetch_add(1, std::memory_order_relaxed);
            if (pages != 0) pages_bumped_.fetch_add(pages, std::memory_order_relaxed);
            return;
        }
        SlotCache& c = slot_cache();
        StatSlot* slot = c.map_id == id_ ? c.slot : find_slot(c);
        plain_add(slot->bumps[src], 1);
        if (pages != 0) plain_add(slot->pages, pages);
    }
    // Next generation; saturates at kLimit. The store-back is racy on purpose: the 2^28 values
    // between kLimit and the wrap are far more than concurrent bumps can overshoot by.
    uint32_t tick() {
        const uint32_t g = clock_.fetch_add(1, std::memory_order_acq_rel) + 1;
        if (g < kLimit) [[likely]] return g;
        clock_.store(kLimit, std::memory_order_release);
        return kLimit;
    }
    static void raise(std::atomic<uint32_t>& a, uint32_t g) {
        uint32_t cur = a.load(std::memory_order_relaxed);
        while (cur < g && !a.compare_exchange_weak(cur, g, std::memory_order_release,
                                                   std::memory_order_relaxed)) {
            cnt::add(cnt::k_cas_retry);  // nxcnt
        }
    }
    std::unique_ptr<std::atomic<uint32_t>[]> pages_;
    std::unique_ptr<std::atomic<uint8_t>[]> who_;  // nxL1 diag (null = off)
    std::atomic<uint32_t> clock_{1};  // generation 0 = never written since start
    std::atomic<uint32_t> all_{0};
    std::atomic<uint64_t> bumps_[kSources]{};
    std::atomic<uint64_t> pages_bumped_{};
    std::atomic<uint8_t> inval_policy_{0};
    std::atomic<uint64_t> inv_all_mode_[kInvModeMask + 1]{};
    Observer observer_{};
    void* observer_ctx_{};
    const uint64_t id_;            // nxcapdiet: never reused (a new map at an old address starts at zero)
    bool stats_atomic_{};          // NWIIU_NX_GEN_STATS=atomic
    mutable std::mutex slots_mutex_;
    std::vector<std::unique_ptr<StatSlot>> slots_;
};

// The process-wide map (null = off). Set once by the renderer before it
// creates any entry; bumps before that are irrelevant (nothing was keyed).
inline std::atomic<Map*>& active_slot() {
    static std::atomic<Map*> slot{nullptr};
    return slot;
}
inline Map* active() { return active_slot().load(std::memory_order_acquire); }
// Creates the map on first call (idempotent); returns it.
inline Map* activate() {
    static Map* map = [] {
        Map* m = new Map();
        active_slot().store(m, std::memory_order_release);
        return m;
    }();
    return map;
}

// Hooks (cheap when off: one load + branch).
inline void note_write(uint32_t address, uint64_t size, Source src) {
    if (Map* m = active()) m->bump(address, size, src);
}
inline void note_all(Source src) {
    if (Map* m = active()) m->bump_all(src);
}
// GX2Invalidate(mode, buffer, size), per the map's policy (NWIIU_NX_GEN_INVAL).
inline void note_invalidate(uint32_t mode, uint32_t buffer, uint32_t size) {
    if (Map* m = active()) m->invalidate(mode, buffer, size);
}

// nxgen2 census: the `top` most frequent modes of no-range GX2Invalidate calls
// since `prev` as " inv_all=0x41:20.0,0x2:14.0" (per frame); updates `prev`.
// Returns the snprintf count (0 when there were none).
inline int format_inval_modes(const Map& m, std::array<uint64_t, kInvModeMask + 1>& prev,
                              double frames, char* out, size_t room, unsigned top = 4) {
    std::array<std::pair<uint64_t, uint32_t>, kInvModeMask + 1> d{};
    for (uint32_t i = 0; i <= kInvModeMask; ++i) {
        const uint64_t v = m.inval_all_mode(i);
        d[i] = {v - prev[i], i};
        prev[i] = v;
    }
    std::sort(d.begin(), d.end(), [](const auto& x, const auto& y) { return x.first > y.first; });
    if (room == 0 || d[0].first == 0) return 0;
    int n = std::snprintf(out, room, " inv_all=");
    for (unsigned k = 0; k < top && d[k].first != 0; ++k) {
        if (n < 0 || static_cast<size_t>(n) >= room) break;
        n += std::snprintf(out + n, room - n, "%s0x%x:%.1f", k ? "," : "", d[k].second,
                           d[k].first / (frames > 0 ? frames : 1.0));
    }
    return n;
}

// Address class of a mismatch, for the log (where the unnotified writer lives).
inline const char* address_class(uint32_t a) {
    if (a >= 0xF4000000u && a < 0xF6000000u) return "mem1";
    if (a >= 0x10000000u && a < 0x50000000u) return "mem2";
    if (a >= 0x01000000u && a < 0x10000000u) return "code_data";
    if (a >= 0xE0000000u) return "foreground";
    return "other";
}

// ---------------------------------------------------------------- store
// Retained copies of guest ranges keyed by (address, size), valid while the
// range generation is the one recorded at fill time. Guest (producer) thread
// only; the render thread reads block bytes through its SnapView (blocks live
// in the snapshot arena's unmanaged tail, so view offsets point into it).
//
// Same safety rule as rthread::DescCache: a block is written only when free,
// and it becomes free only when (a) no key maps to it and (b) the consumer
// completed the last ticket that referenced it. A changed generation gives the
// key a NEW block; queued commands keep reading the old one.
//
// Blocks are power-of-two size classes (256 B .. 1 MiB) cut from one bump
// region, recycled through per-class intrusive free lists. When a fill finds no
// room the store drains: every key is unmapped and, once the consumer has
// completed every ticket that referenced a block, the region is reset.
class Store {
public:
    static constexpr uint64_t kMiss = ~uint64_t{0};
    // content_gen of a block whose bytes no generation names (verify refill after an
    // unnotified write). Above Map::kLimit, so never a real generation.
    static constexpr uint32_t kNoLabel = ~uint32_t{0};
    static constexpr uint32_t kMinShift = 8;   // 256 B
    static constexpr uint32_t kMaxShift = 20;  // 1 MiB
    static constexpr uint32_t kClasses = kMaxShift - kMinShift + 1;
    static constexpr uint32_t kIdleFrames = 4;  // keys unused this long are unmapped

    struct Stats {
        uint64_t hits{}, hit_bytes{};
        uint64_t fills{}, fill_bytes{};
        uint64_t refills{};    // same key, generation moved
        uint64_t misses{};     // too large / table full / no room / draining
        uint64_t faults{};     // copy faulted (caller copies as before)
        uint64_t checked{};    // verify: reuses compared byte for byte
        uint64_t bad{};        // verify: reuses whose bytes differed
        uint64_t resets{};
        uint64_t same{}, same_bytes{};  // nxL1 compare: generation moved, bytes equal (block kept)
    };

    // `storage` = `bytes` of block memory at view offset `base_offset`.
    Store(uint8_t* storage, size_t bytes, uint64_t base_offset, uint32_t max_entries = 16384)
        : storage_(storage), bytes_(bytes & ~((uint64_t{1} << kMinShift) - 1)),
          base_offset_(base_offset), max_entries_(max_entries),
          block_cls_(bytes_ >> kMinShift) {
        uint32_t cap = 16;
        while (cap < max_entries * 2u) cap *= 2;
        table_.assign(cap, Entry{});
        keep_.reserve(max_entries);
        retired_.reserve(max_entries * 2u);
        for (auto& f : free_) f = kNone;
    }

    static int size_class(uint64_t size) {
        if (size == 0 || size > (uint64_t{1} << kMaxShift)) return -1;
        uint32_t shift = kMinShift;
        while ((uint64_t{1} << shift) < size) ++shift;
        return static_cast<int>(shift - kMinShift);
    }
    static uint64_t class_bytes(int c) { return uint64_t{1} << (kMinShift + c); }

    // One range of the command with `ticket`. `gen` = the range generation read
    // BEFORE copying; `completed` = the consumer's completed count.
    // copy(uint8_t* dest) copies the live bytes (may throw on a fault).
    // verify: a reuse is compared with fresh live bytes (`read_live(scratch)`);
    // `serve` = the caller will reference the returned block in the command.
    // Returns the block's view offset, or kMiss (caller copies as before).
    // *hit = reused without copying; *bad = verify found different bytes.
    template <class Copy>
    uint64_t get(uint32_t address, uint32_t size, uint32_t gen, uint64_t ticket, uint64_t completed,
                 bool verify, Copy&& copy, bool* hit, bool* bad, uint32_t* content_gen = nullptr) {
        *hit = false;
        *bad = false;
        if (content_gen) *content_gen = gen;
        const int cls = size_class(size);
        if (cls < 0 || address == 0) {
            ++stats_.misses;
            return kMiss;
        }
        const uint64_t key = (uint64_t{size} << 32) | address;
        Entry* e = find(key);
        if (e != nullptr && e->block != kNone && e->gen == gen) {
            if (verify) {
                ++stats_.checked;
                scratch_.resize(size);
                bool same = false;
                try {
                    copy(scratch_.data());
                    same = std::memcmp(scratch_.data(), block(e->block), size) == 0;
                } catch (...) {
                    ++stats_.faults;
                    return kMiss;
                }
                if (!same) {
                    ++stats_.bad;
                    *bad = true;
                    // the reuse would have been stale: new block with the fresh bytes
                    retire(e->block, e->last_ticket);
                    e->block = kNone;
                    const uint64_t o = fill_entry(e, cls, size, gen, ticket, completed, [&](uint8_t* d) {
                        std::memcpy(d, scratch_.data(), size);
                    });
                    // revA: `gen` already named the stale bytes (an unnotified write did not move
                    // it), so it cannot name these: no label until the generation moves (a scan
                    // memo keyed by content_gen would otherwise serve the stale bytes' result).
                    if (o != kMiss) {
                        e->content_gen = kNoLabel;
                        if (content_gen) *content_gen = kNoLabel;
                    }
                    return o;
                }
            }
            e->last_ticket = ticket;
            e->frame = frame_;
            ++stats_.hits;
            stats_.hit_bytes += size;
            *hit = true;
            if (content_gen) *content_gen = e->content_gen;
            return offset(e->block);
        }
        if (draining_) {
            ++stats_.misses;
            return kMiss;
        }
        if (e != nullptr && e->block != kNone && size <= compare_max_) {
            // nxL1 NWIIU_NX_GEN_COMPARE: the generation moved, which for a small
            // range is often a neighbour on its 4 KiB page or a rewrite with the
            // same bytes. The live bytes (read after `gen`) decide: equal = the
            // retained block is the range at `gen`, kept and relabelled.
            scratch_.resize(size);
            try {
                copy(scratch_.data());
            } catch (...) {
                ++stats_.faults;
                return kMiss;
            }
            if (std::memcmp(scratch_.data(), block(e->block), size) == 0) {
                e->gen = gen;
                e->last_ticket = ticket;
                e->frame = frame_;
                ++stats_.same;
                stats_.same_bytes += size;
                *hit = true;
                if (content_gen) *content_gen = e->content_gen;
                return offset(e->block);
            }
            retire(e->block, e->last_ticket);
            e->block = kNone;
            ++stats_.refills;
            return fill_entry(e, cls, size, gen, ticket, completed, [&](uint8_t* d) {
                std::memcpy(d, scratch_.data(), size);
            });
        }
        if (e != nullptr && e->block != kNone) {
            retire(e->block, e->last_ticket);
            e->block = kNone;
            ++stats_.refills;
        }
        if (e == nullptr) {
            if (used_ >= max_entries_) {
                ++stats_.misses;
                return kMiss;
            }
            e = insert(key);
        }
        return fill_entry(e, cls, size, gen, ticket, completed, copy);
    }

    // Swap boundary (guest thread): unmap idle keys; finish a drain.
    void end_frame(uint64_t completed) {
        bool removed = false;
        if (shift_erase_) {
            // nximport NWIIU_NX_GEN_SHIFT: delete in place. A backward shift can
            // move a later entry into slot i (look at i again) or, at the end of
            // the table, a wrapped entry from the front into a visited slot (it
            // is looked at again, the same test).
            for (size_t i = 0; i < table_.size();) {
                Entry& e = table_[i];
                if (e.key != 0 && (draining_ || e.block == kNone || frame_ - e.frame >= kIdleFrames)) {
                    if (e.block != kNone) retire(e.block, e.last_ticket);
                    erase_slot(i);
                    continue;
                }
                ++i;
            }
        } else {
            for (auto& e : table_) {
                if (e.key == 0) continue;
                const bool idle = e.block == kNone || frame_ - e.frame >= kIdleFrames;
                if (draining_ || idle) {
                    if (e.block != kNone) retire(e.block, e.last_ticket);
                    e = Entry{};
                    removed = true;
                }
            }
        }
        if (removed) rebuild();
        if (draining_) {
            uint64_t newest = 0;
            for (const auto& r : retired_) newest = std::max(newest, r.last_ticket);
            if (used_ == 0 && newest <= completed) {
                retired_.clear();
                for (auto& f : free_) f = kNone;
                top_ = 0;
                draining_ = false;
                ++stats_.resets;
            }
        }
        ++frame_;
    }

    const uint8_t* bytes_at(uint64_t view_offset) const {
        return storage_ + (view_offset - base_offset_);
    }
    size_t mapped() const { return used_; }
    size_t used_bytes() const { return top_; }
    size_t capacity() const { return bytes_; }
    bool draining() const { return draining_; }
    const Stats& stats() const { return stats_; }
    // nxL1: ranges up to `bytes` are compared with their retained block when
    // the generation moved (0 = off, the nxgen behaviour).
    void set_compare(uint32_t bytes) { compare_max_ = bytes; }
    // nximport NWIIU_NX_GEN_SHIFT: in-place deletion instead of rebuilds.
    void set_shift_erase(bool on) { shift_erase_ = on; }
    // Tests: every mapped key is reachable from its home slot (no probe chain broken).
    bool table_consistent() const {
        size_t n = 0;
        for (const auto& e : table_) {
            if (e.key == 0) continue;
            ++n;
            const size_t mask = table_.size() - 1;
            for (size_t i = mix(e.key) & mask;; i = (i + 1) & mask) {
                if (table_[i].key == e.key) break;
                if (table_[i].key == 0) return false;
            }
        }
        return n == used_;
    }
    Stats take_stats() {
        const Stats out = stats_;
        stats_ = {};
        return out;
    }

private:
    static constexpr uint64_t kNone = ~uint64_t{0};
    struct Entry {
        uint64_t key{};  // 0 = empty
        uint64_t block{kNone};  // storage offset of the block
        uint64_t last_ticket{};
        uint64_t frame{};
        uint32_t gen{};
        uint32_t content_gen{};  // generation at the block's fill: names its bytes (nxL1)
        uint8_t cls{};
    };
    struct Retired {
        uint64_t block{};
        uint64_t last_ticket{};
        uint8_t cls{};
    };

    template <class Copy>
    uint64_t fill_entry(Entry* e, int cls, uint32_t size, uint32_t gen, uint64_t ticket,
                        uint64_t completed, Copy&& copy) {
        const uint64_t b = take(cls, completed);
        if (b == kNone) {
            ++stats_.misses;
            draining_ = true;  // fragmented or full: start over at the next swap
            erase(e);
            return kMiss;
        }
        try {
            copy(storage_ + b);
        } catch (...) {
            push_free(cls, b);  // never referenced
            erase(e);
            ++stats_.faults;
            return kMiss;
        }
        e->block = b;
        e->cls = static_cast<uint8_t>(cls);
        e->gen = gen;
        e->last_ticket = ticket;
        e->frame = frame_;
        e->content_gen = gen;
        ++stats_.fills;
        stats_.fill_bytes += size;
        return offset(b);
    }
    uint8_t* block(uint64_t b) { return storage_ + b; }
    uint64_t offset(uint64_t b) const { return base_offset_ + b; }

    void push_free(int cls, uint64_t b) {
        std::memcpy(storage_ + b, &free_[cls], sizeof(uint64_t));  // intrusive next
        free_[cls] = b;
    }
    uint64_t pop_free(int cls) {
        const uint64_t b = free_[cls];
        if (b != kNone) std::memcpy(&free_[cls], storage_ + b, sizeof(uint64_t));
        return b;
    }
    void retire(uint64_t b, uint64_t last_ticket) {
        retired_.push_back({b, last_ticket, cls_of_block(b)});
    }
    uint8_t cls_of_block(uint64_t b) const {
        // the class is kept in a side table indexed by 256-B unit
        return block_cls_[static_cast<size_t>(b >> kMinShift)];
    }
    uint64_t take(int cls, uint64_t completed) {
        uint64_t b = pop_free(cls);
        if (b != kNone) return b;
        // recycle retired blocks whose last command completed
        for (size_t i = 0; i < retired_.size();) {
            if (retired_[i].last_ticket <= completed) {
                push_free(retired_[i].cls, retired_[i].block);
                retired_[i] = retired_.back();
                retired_.pop_back();
            } else {
                ++i;
            }
        }
        b = pop_free(cls);
        if (b != kNone) return b;
        // every class is a multiple of 256 B, so the bump pointer stays 256-B aligned
        const uint64_t need = class_bytes(cls);
        const uint64_t at = top_;
        if (at + need > bytes_) return kNone;
        block_cls_[static_cast<size_t>(at >> kMinShift)] = static_cast<uint8_t>(cls);
        top_ = at + need;
        return at;
    }

    static uint64_t mix(uint64_t k) {
        k ^= k >> 29;
        k *= 0xBF58476D1CE4E5B9ull;
        return k ^ (k >> 32);
    }
    Entry* find(uint64_t key) {
        const size_t mask = table_.size() - 1;
        for (size_t i = mix(key) & mask;; i = (i + 1) & mask) {
            if (table_[i].key == key) return &table_[i];
            if (table_[i].key == 0) return nullptr;
        }
    }
    Entry* insert(uint64_t key) {
        const size_t mask = table_.size() - 1;
        size_t i = mix(key) & mask;
        while (table_[i].key != 0) i = (i + 1) & mask;
        table_[i] = Entry{};
        table_[i].key = key;
        ++used_;
        return &table_[i];
    }
    // Linear probing has no tombstones: an erased slot breaks the chains
    // behind it, so the table is rebuilt (cheap: <= 32 Ki slots, rare).
    void erase(Entry* e) {
        if (shift_erase_) {
            erase_slot(static_cast<size_t>(e - table_.data()));
            return;
        }
        *e = Entry{};
        rebuild();
    }
    // nximport NWIIU_NX_GEN_SHIFT: backward-shift deletion. Every entry after
    // the hole in its cluster whose home slot is not cyclically in (hole, j]
    // moves into the hole, which then moves to j; the cluster stays reachable.
    void erase_slot(size_t i) {
        const size_t mask = table_.size() - 1;
        size_t j = i;
        for (;;) {
            j = (j + 1) & mask;
            if (table_[j].key == 0) break;
            const size_t home = mix(table_[j].key) & mask;
            const bool stays = i <= j ? (i < home && home <= j) : (i < home || home <= j);
            if (stays) continue;
            table_[i] = table_[j];
            i = j;
        }
        table_[i] = Entry{};
        --used_;
    }
    void rebuild() {
        keep_.clear();
        for (auto& e : table_) {
            if (e.key != 0) keep_.push_back(e);
            e = Entry{};
        }
        used_ = 0;
        for (const auto& k : keep_) *insert(k.key) = k;
    }

    uint8_t* storage_;
    size_t bytes_;
    uint64_t base_offset_;
    uint32_t max_entries_;
    std::vector<Entry> table_;
    std::vector<Entry> keep_;  // rebuild scratch (reserved: no malloc in steady state)
    std::vector<Retired> retired_;
    std::vector<uint8_t> block_cls_;
    std::vector<uint8_t> scratch_;  // verify
    uint64_t free_[kClasses]{};
    uint64_t top_{};
    size_t used_{};
    uint64_t frame_{};
    bool draining_{};
    uint32_t compare_max_{};  // nxL1
    bool shift_erase_{};      // nximport NWIIU_NX_GEN_SHIFT
    Stats stats_;
};

// ---------------------------------------------------------------- signature memo
// Render-thread memo: (address, size) -> (generation, signature). Fixed
// 2-way set-associative table, no allocation after construction.
class SigMemo {
public:
    explicit SigMemo(uint32_t sets = 4096) : sets_(round(sets)), table_(sets_ * 2) {}

    bool find(uint32_t address, uint32_t size, uint32_t gen, uint64_t& sig) const {
        const size_t s = set_of(address, size);
        for (size_t w = 0; w < 2; ++w) {
            const Slot& e = table_[s * 2 + w];
            if (e.valid && e.address == address && e.size == size) {
                if (e.gen != gen) return false;
                sig = e.sig;
                return true;
            }
        }
        return false;
    }
    void put(uint32_t address, uint32_t size, uint32_t gen, uint64_t sig) {
        const size_t s = set_of(address, size);
        Slot* victim = &table_[s * 2];
        for (size_t w = 0; w < 2; ++w) {
            Slot& e = table_[s * 2 + w];
            if (e.valid && e.address == address && e.size == size) {
                victim = &e;
                break;
            }
            if (!e.valid || e.used < victim->used) victim = &e;
        }
        *victim = Slot{address, size, gen, true, ++clock_, sig};
    }
    void clear() {
        for (auto& e : table_) e = Slot{};
    }

private:
    struct Slot {
        uint32_t address{}, size{}, gen{};
        bool valid{};
        uint64_t used{};
        uint64_t sig{};
    };
    static size_t round(uint32_t n) {
        size_t p = 1;
        while (p < n) p *= 2;
        return p;
    }
    size_t set_of(uint32_t address, uint32_t size) const {
        uint64_t k = (uint64_t{size} << 32) | address;
        k ^= k >> 31;
        k *= 0x9E3779B97F4A7C15ull;
        return static_cast<size_t>(k >> 40) & (sets_ - 1);
    }
    size_t sets_;
    std::vector<Slot> table_;
    uint64_t clock_{};
};

// Counters a renderer thread updates alone and another thread prints.
struct KindCounters {
    std::atomic<uint64_t> reuse[kKinds]{};    // reused without copy / hash
    std::atomic<uint64_t> fresh[kKinds]{};    // copied / hashed (no reuse possible)
    std::atomic<uint64_t> checked[kKinds]{};  // verify comparisons
    std::atomic<uint64_t> bad[kKinds]{};      // verify mismatches
    std::atomic<uint64_t> reuse_bytes[kKinds]{};
    std::atomic<uint64_t> fresh_bytes[kKinds]{};
    static void inc(std::atomic<uint64_t>& a, uint64_t n = 1) {
        a.store(a.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
    }
};

// Global mismatch log budget (first N lines across all kinds / threads).
inline bool mismatch_log_slot() {
    static std::atomic<int> left{24};
    return left.fetch_sub(1, std::memory_order_relaxed) > 0;
}

// ---------------------------------------------------------------- render-side checks
// Generation-keyed signature: reuse `memo`'s signature of [address, size)
// when its generation is unchanged and known for the bytes being hashed.
// `known` = the bytes the caller would hash are the ones at generation `gen`
// (render thread: gen <= the command's capture epoch). mode: fast / verify as Config.
// compute() = the old signature. Returns the signature to use.
template <class Compute>
uint64_t gen_signature(SigMemo& memo, uint32_t address, uint32_t size, uint32_t gen, bool known,
                       bool fast, bool verify, Kind kind, KindCounters& counters, Compute&& compute,
                       bool* mismatch = nullptr) {
    uint64_t old = 0;
    const bool can_reuse = known && memo.find(address, size, gen, old);
    if (can_reuse && fast && !verify) {
        KindCounters::inc(counters.reuse[kind]);
        KindCounters::inc(counters.reuse_bytes[kind], size);
        return old;
    }
    const uint64_t sig = compute();
    if (can_reuse) {
        KindCounters::inc(counters.checked[kind]);
        if (sig != old) {
            KindCounters::inc(counters.bad[kind]);
            if (mismatch) *mismatch = true;
        } else if (fast) {
            KindCounters::inc(counters.reuse[kind]);
            KindCounters::inc(counters.reuse_bytes[kind], size);
        }
    } else {
        KindCounters::inc(counters.fresh[kind]);
    }
    if (known) memo.put(address, size, gen, sig);
    return sig;
}

// ---------------------------------------------------------------- index scan memo
// Guest thread: min/max index scan result per (indices, count, type, base, generation).
// Default: 1024 direct-mapped slots. NWIIU_NX_SCAN_MEMO=2 (set_two_way): 4096 sets x 2 ways, the way that was
// not hit (or filled) last is replaced. A hit needs the same full key in both shapes. Misses are counted by
// reason: fresh (the set has room and no entry of this range), collide (all ways hold other ranges),
// gen (same range, other generation), base (same indices + count, other type / offset).
template <class Range>
class ScanMemo {
public:
    struct Why { uint64_t fresh{}, collide{}, gen{}, base{}; };
    void set_two_way(bool on) {
        two_way_ = on;
        table_.assign(on ? kSets * 2 : kDirect, Slot{});
        mru_.assign(on ? kSets : 0, 0);
    }
    // Negative control for tests (NWIIU_NX_SCAN_MEMO_FAULT=nogen): a memo that ignores the generation.
    void ignore_gen_for_test() { ignore_gen_ = true; }
    Why take_why() { return std::exchange(why_, {}); }
    static size_t set_of(uint32_t indices, uint32_t count) { return mix(indices, count) >> 52; }

    bool find(uint32_t indices, uint32_t count, uint32_t type, uint32_t base, uint32_t gen,
              Range& out) {
        const size_t set = set_index(indices, count), ways = two_way_ ? 2 : 1;
        bool same_key = false, same_range = false, room = false;
        for (size_t w = 0; w < ways; ++w) {
            const Slot& s = table_[set * ways + w];
            if (!s.valid) {
                room = true;
            } else if (s.indices == indices && s.count == count) {
                if (s.type != type || s.base != base) {
                    same_range = true;
                } else if (s.gen != gen && !ignore_gen_) {
                    same_key = true;
                } else {
                    out = s.range;
                    if (two_way_) mru_[set] = static_cast<uint8_t>(w);
                    return true;
                }
            }
        }
        if (same_key) ++why_.gen;
        else if (same_range) ++why_.base;
        else if (room) ++why_.fresh;
        else ++why_.collide;
        return false;
    }
    void put(uint32_t indices, uint32_t count, uint32_t type, uint32_t base, uint32_t gen,
             const Range& r) {
        const size_t set = set_index(indices, count);
        size_t way = 0;
        if (two_way_) {
            Slot* s = &table_[set * 2];
            const auto same = [&](const Slot& e) {
                return e.valid && e.indices == indices && e.count == count && e.type == type && e.base == base;
            };
            if (same(s[0])) way = 0;
            else if (same(s[1])) way = 1;
            else if (!s[0].valid) way = 0;
            else if (!s[1].valid) way = 1;
            else way = mru_[set] ^ 1u;
            mru_[set] = static_cast<uint8_t>(way);
        }
        table_[two_way_ ? set * 2 + way : set] = Slot{indices, count, type, base, gen, true, r};
    }

private:
    static constexpr size_t kDirect = 1024, kSets = 4096;
    struct Slot {
        uint32_t indices{}, count{}, type{}, base{}, gen{};
        bool valid{};
        Range range{};
    };
    static uint64_t mix(uint32_t indices, uint32_t count) {
        uint64_t k = (uint64_t{count} << 32) | indices;
        k ^= k >> 29;
        k *= 0xBF58476D1CE4E5B9ull;
        return k;
    }
    size_t set_index(uint32_t indices, uint32_t count) const {
        return static_cast<size_t>(mix(indices, count) >> (two_way_ ? 52 : 54));
    }
    std::vector<Slot> table_ = std::vector<Slot>(kDirect);
    std::vector<uint8_t> mru_;
    bool two_way_{}, ignore_gen_{};
    Why why_{};
};

}  // namespace nwii::runtime::wgen
