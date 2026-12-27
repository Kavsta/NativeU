#pragma once

// nxrecalloc NWIIU_NX_GX2_REC_ARENA=1|check (default off, only with NWIIU_GX2_REC active): per-Cafe-core payload
// arenas for recorded display-list commands (RecordedDisplayListCommand::data).
//
// Why: with REC the three recording cores append commands without any lock, and every payload command allocated
// its data vector from the host heap. The heap lock then serialised them (+4.7 ms/f malloc on the rig, nxgx2cap).
//
// How:
//  - One region per Cafe core, allocated once (cap NWIIU_NX_GX2_REC_ARENA_KB, default 4096 KiB per core) and never
//    freed (payloads of destroyed machines may still be released later). The region is cut into 32-KiB chunks.
//  - Only the host thread serving a core allocates from its arena (REC's invariant: the worker -> core map is
//    static; enforced by RecorderSlots / gx2rec-check). Allocation = bump inside the current chunk + one relaxed
//    increment of the chunk's live count. No lock, no heap call.
//  - Any thread releases a payload: one atomic decrement. The thread that drops a chunk's count to 0 pushes the
//    chunk on the owner's lock-free return list (Treiber push; the owner takes the whole list with one exchange,
//    so there is no ABA). The owner's own reference keeps the current chunk alive until it moves on.
//    So a chunk is reused only after every payload in it was released (acq_rel on the count gives TSan and the
//    hardware the happens-before from the last reader's free to the owner's next write).
//  - Bounded: a payload larger than kBigLimit, or no free chunk within the cap, falls back to operator new
//    (counted: fallback_big / fallback_cap). deallocate() tells the two apart by the region's address range.
//  - Scope: the allocator only uses an arena inside a recarena::Scope (record_display_list_command, the COPY_REPLAY
//    append of GX2CopyDisplayList). Every other copy of a command (save-state load, tests, replays) uses the heap.
//  - check: freed payload bytes are poisoned (0xDD), so a reader of a released payload sees garbage.
//
// nxrecarena2 (generations, same word): a chunk is reused only when ALL its payloads are released, so a few
// long-lived lists (recorded once at level load, replayed for minutes) pinned every chunk and the arena fell back to
// the heap for 100 % of allocations (Yoshi rig, arm H). Now:
//  - Every GX2EndDisplayList that stores a recording enters it in a young FIFO (address, generation, due swap).
//    Gx2Runtime pumps the FIFO at End (the list-table lock): a recording still in the table with the same generation
//    after NWIIU_NX_GX2_REC_ARENA_AGE swaps (default 2) has its arena payloads COPIED to the shared old arena (or the
//    heap when NWIIU_NX_GX2_REC_ARENA_OLD_KB=0 / the old arena is full). Per-frame lists are replaced before they are
//    due (cheap stale pop); only survivors are copied, once. Recordings in an active replay are retried later.
//  - The old arena (one region, default 4096 KiB) ages the same way to the heap after ..._OLD_AGE swaps (default 120).
//  - Pressure: a cap fallback sets the arena's pressure flag; the next pump promotes the oldest entries regardless
//    of age (bounded per pump), so an exhausted arena recovers without waiting for swaps.
//  - Contents, command order and list lifetimes are unchanged: only where the bytes live changes (copies are exact,
//    the old storage is released through the same refcounts). Word off: none of this runs.
// Ownership: the bump state of an arena is single-writer. The young arenas follow REC's worker -> core map; the old
// arena is written only by the list-table lock holder. An arena MAY change host thread (idle steal, new host
// threads), but only across a synchronising hand-off (the gate / the GX2 lock): check counts `handover` (info) and
// `foreign` = two threads inside alloc() at once (must be 0). The static-core-map assumption is no longer needed.
#include "runtime/nx_count.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

#if defined(__has_feature)
#if __has_feature(address_sanitizer)
#define NWII_RECARENA_ASAN 1
#endif
#endif
#if !defined(NWII_RECARENA_ASAN) && defined(__SANITIZE_ADDRESS__)
#define NWII_RECARENA_ASAN 1
#endif
#ifdef NWII_RECARENA_ASAN
#include <sanitizer/asan_interface.h>
#define NWII_RECARENA_POISON(p, n) ASAN_POISON_MEMORY_REGION((p), (n))
#define NWII_RECARENA_UNPOISON(p, n) ASAN_UNPOISON_MEMORY_REGION((p), (n))
#else
#define NWII_RECARENA_POISON(p, n) ((void)(p), (void)(n))
#define NWII_RECARENA_UNPOISON(p, n) ((void)(p), (void)(n))
#endif

namespace nwii::runtime::recarena {

inline constexpr size_t kChunk = 32 * 1024;
inline constexpr size_t kBigLimit = 8 * 1024;
inline constexpr size_t kAlign = 16;
inline constexpr uint32_t kNone = ~0u;
inline constexpr size_t kCores = 3;
inline constexpr size_t kOld = kCores;  // nxrecarena2: the shared old generation (list-table lock holder only)
inline constexpr size_t kArenas = kCores + 1;

struct Stats {
    std::atomic<uint64_t> allocs{}, bytes{}, frees{}, fallback_big{}, fallback_cap{}, chunks_new{}, chunks_reused{};
    std::atomic<uint64_t> foreign{};   // check: two threads inside alloc() at once (must stay 0)
    std::atomic<uint64_t> handover{};  // check: the allocating host thread changed (legal across a hand-off; info)
};
// Gx2Runtime's buffer pools (GX2EndDisplayList): heap reserves for want of a fitting pooled buffer, buffers freed
// because the pool was full.
struct Counters {
    std::atomic<uint64_t> end_heap{}, vec_dropped{};
    // nxrecarena2 promotion (lists = recordings visited with payloads moved; payloads / bytes moved):
    //   young: young -> old (or heap), old: old -> heap, to_heap: young payloads the old arena could not take,
    //   stale: entries replaced / dropped before due, busy: in an active replay (retried), pressure: pumps run early.
    std::atomic<uint64_t> promo_young{}, promo_young_payloads{}, promo_young_bytes{}, promo_old{}, promo_old_bytes{},
        promo_to_heap{}, promo_stale{}, promo_busy{}, promo_pressure{};
};
inline Counters& counters() {
    static Counters c;
    return c;
}
inline thread_local char t_thread_tag = 0;  // its address names the calling thread (owner check)

class Arena {
public:
    // Once, before the owner allocates (single-threaded setup; later calls are no-ops).
    void init(size_t cap_bytes) {
        if (base_.load(std::memory_order_acquire) != nullptr) return;
        const size_t n = cap_bytes / kChunk;
        if (n == 0) return;
        chunks_ = std::unique_ptr<Chunk[]>(new Chunk[n]);
        count_ = static_cast<uint32_t>(n);
        auto* region = static_cast<uint8_t*>(::operator new(n * kChunk, std::align_val_t{64}));
        end_ = region + n * kChunk;
        NWII_RECARENA_POISON(region, n * kChunk);  // ASan builds: only live payloads are addressable
        base_.store(region, std::memory_order_release);
    }
    bool ready() const { return base_.load(std::memory_order_relaxed) != nullptr; }
    bool owns(const void* p) const {
        const uint8_t* b = base_.load(std::memory_order_acquire);
        const auto* q = static_cast<const uint8_t*>(p);
        return b != nullptr && q >= b && q < end_;
    }

    // Owner thread only. nullptr = fall back to the heap (counted).
    void* alloc(size_t n) {
        if (n == 0) n = 1;
        if (poison_) {
            enter_check();
            void* p = alloc_impl(n);
            busy_.store(false, std::memory_order_release);
            return p;
        }
        return alloc_impl(n);
    }
    void* alloc_impl(size_t n) {
        if (n > kBigLimit) {
            stats.fallback_big.fetch_add(1, std::memory_order_relaxed);
            return nullptr;
        }
        const size_t need = (n + kAlign - 1) & ~(kAlign - 1);
        if (cur_ == kNone || bump_ + need > kChunk) {
            if (!next_chunk()) {
                stats.fallback_cap.fetch_add(1, std::memory_order_relaxed);
                if (!pressure.load(std::memory_order_relaxed)) pressure.store(true, std::memory_order_relaxed);
                return nullptr;
            }
        }
        uint8_t* p = base_.load(std::memory_order_relaxed) + size_t{cur_} * kChunk + bump_;
        bump_ += static_cast<uint32_t>(need);
        NWII_RECARENA_UNPOISON(p, n);
        chunks_[cur_].refs.fetch_add(1, std::memory_order_relaxed);
        stats.allocs.fetch_add(1, std::memory_order_relaxed);
        stats.bytes.fetch_add(need, std::memory_order_relaxed);
        return p;
    }
    // Any thread.
    void free(void* p, size_t n) {
        const uint32_t c = chunk_of(p);
        if (poison_) std::memset(p, 0xDD, n);
        NWII_RECARENA_POISON(p, n);
        stats.frees.fetch_add(1, std::memory_order_relaxed);
        release(c);
    }

    // Chunks the owner can hand out without waiting for a release (tests / census).
    uint32_t chunks_total() const { return count_; }
    uint32_t chunks_fresh_left() const { return count_ - fresh_; }
    void set_poison(bool on) { poison_ = on; }
    // A new set of host threads (run_host_threads / tests): the next allocating thread becomes the owner.
    void reset_owner() { owner_.store(0, std::memory_order_relaxed); }
    // Negative control (rec_arena_test early): a retired chunk is recycled at once, live payloads or not.
    static std::atomic<bool>& early_reuse_for_test() {
        static std::atomic<bool> v{false};
        return v;
    }
    // Owner thread, between runs (tests): forget the current chunk so the next alloc takes a new one.
    void retire_current() {
        if (cur_ != kNone) {
            const uint32_t c = cur_;
            cur_ = kNone;
            if (early_reuse_for_test().load(std::memory_order_relaxed)) {
                push_private(c);
                return;
            }
            release(c);
        }
    }

    Stats stats;
    // nxrecarena2: set by the owner on a cap fallback, taken by the promotion pump (promote the oldest now).
    std::atomic<bool> pressure{false};

private:
    struct alignas(64) Chunk {
        std::atomic<uint32_t> refs{0};
        std::atomic<uint32_t> next{kNone};
    };
    uint32_t chunk_of(const void* p) const {
        return static_cast<uint32_t>((static_cast<const uint8_t*>(p) - base_.load(std::memory_order_relaxed)) /
                                     kChunk);
    }
    void release(uint32_t c) {
        if (chunks_[c].refs.fetch_sub(1, std::memory_order_acq_rel) != 1) return;
        if (early_reuse_for_test().load(std::memory_order_relaxed)) return;  // already recycled at retire
        // Last reference: back to the owner (lock-free push, many producers).
        uint32_t head = returned_.load(std::memory_order_relaxed);
        do {
            chunks_[c].next.store(head, std::memory_order_relaxed);
        } while (!returned_.compare_exchange_weak(head, c, std::memory_order_release, std::memory_order_relaxed));
    }
    void push_private(uint32_t c) {
        chunks_[c].next.store(private_, std::memory_order_relaxed);
        private_ = c;
    }
    bool next_chunk() {
        retire_current();
        if (private_ == kNone) private_ = returned_.exchange(kNone, std::memory_order_acquire);
        uint32_t c = kNone;
        if (private_ != kNone) {
            c = private_;
            private_ = chunks_[c].next.load(std::memory_order_relaxed);
            stats.chunks_reused.fetch_add(1, std::memory_order_relaxed);
        } else if (fresh_ < count_) {
            c = fresh_++;
            stats.chunks_new.fetch_add(1, std::memory_order_relaxed);
        } else {
            return false;
        }
        cnt::add(cnt::k_arena_refill);  // nxcnt
        chunks_[c].refs.store(1, std::memory_order_relaxed);  // the owner's reference while it is current
        cur_ = c;
        bump_ = 0;
        return true;
    }

    // check: overlap (two writers at once) is the bug; a change of thread between allocations is a hand-off.
    void enter_check() {
        if (busy_.exchange(true, std::memory_order_acquire)) {
            if (stats.foreign.fetch_add(1, std::memory_order_relaxed) < 8)
                std::fprintf(stderr, "recarena-check: two host threads allocate from one arena at once\n");
        }
        const auto me = reinterpret_cast<uintptr_t>(&t_thread_tag);
        const uintptr_t was = owner_.exchange(me, std::memory_order_relaxed);
        if (was != 0 && was != me) stats.handover.fetch_add(1, std::memory_order_relaxed);
    }
    std::atomic<uintptr_t> owner_{0};
    std::atomic<bool> busy_{false};
    std::atomic<uint8_t*> base_{nullptr};
    uint8_t* end_{};
    std::unique_ptr<Chunk[]> chunks_;
    uint32_t count_{};
    bool poison_{};
    // owner-only
    uint32_t cur_{kNone}, bump_{}, fresh_{}, private_{kNone};
    alignas(64) std::atomic<uint32_t> returned_{kNone};
};

// Process-lifetime arenas (never destroyed: payloads may outlive any machine).
inline Arena* arenas() {
    static Arena* a = new Arena[kArenas];
    return a;
}
inline Arena& arena(size_t core) { return arenas()[core]; }

// 0 = off, 1 = on, 2 = check (poison on free). Set by run_host_threads (needs REC active) or by tests.
inline std::atomic<int>& active_storage() {
    static std::atomic<int> v{0};
    return v;
}
inline std::atomic<bool>& any_ready() {
    static std::atomic<bool> v{false};
    return v;
}
inline int active() { return active_storage().load(std::memory_order_relaxed); }

// -1 = follow NWIIU_NX_GX2_REC_ARENA, else forced (tests).
inline std::atomic<int>& word_override() {
    static std::atomic<int> v{-1};
    return v;
}
// NWIIU_NX_GX2_REC_ARENA: 0 off, 1 on, 2 check.
inline int word() {
    const int forced = word_override().load(std::memory_order_relaxed);
    if (forced >= 0) return forced;
    static const int level = [] {
        const char* v = std::getenv("NWIIU_NX_GX2_REC_ARENA");
        if (v == nullptr) return 0;
        if (std::strcmp(v, "1") == 0) return 1;
        if (std::strcmp(v, "check") == 0) return 2;
        return 0;
    }();
    return level;
}
inline size_t cap_bytes() {
    static const size_t cap = [] {
        const char* v = std::getenv("NWIIU_NX_GX2_REC_ARENA_KB");
        long long kb = v != nullptr ? std::atoll(v) : 4096;
        if (kb < 64) kb = 64;
        if (kb > 262144) kb = 262144;
        return static_cast<size_t>(kb) * 1024;
    }();
    return cap;
}
namespace detail {
inline long long env_ll(const char* name, long long def, long long lo, long long hi) {
    const char* v = std::getenv(name);
    long long x = v != nullptr ? std::atoll(v) : def;
    if (v != nullptr && *v == '\0') x = def;
    return x < lo ? lo : x > hi ? hi : x;
}
}  // namespace detail
// nxrecarena2 NWIIU_NX_GX2_REC_ARENA_OLD_KB: the old generation's region (0 = promote straight to the heap).
inline size_t old_cap_bytes() {
    static const size_t cap =
        static_cast<size_t>(detail::env_ll("NWIIU_NX_GX2_REC_ARENA_OLD_KB", 4096, 0, 262144)) * 1024;
    return cap;
}
// Swaps a recording stays young (..._AGE, default 2) / old (..._OLD_AGE, default 120) before it is promoted.
inline uint32_t age_young() {
    static const uint32_t v = static_cast<uint32_t>(detail::env_ll("NWIIU_NX_GX2_REC_ARENA_AGE", 2, 1, 100000));
    return v;
}
inline uint32_t age_old() {
    static const uint32_t v = static_cast<uint32_t>(detail::env_ll("NWIIU_NX_GX2_REC_ARENA_OLD_AGE", 120, 1, 1000000));
    return v;
}
// Turn the arenas on (level 1|2) or off (0). Single-threaded setup: before the host workers start.
// old_cap: 0 = old_cap_bytes(), SIZE_MAX = no old arena (young payloads promote to the heap).
inline void activate(int level, size_t cap = 0, size_t old_cap = 0) {
    if (level != 0) {
        for (size_t c = 0; c < kCores; ++c) {
            arena(c).init(cap != 0 ? cap : cap_bytes());
            arena(c).set_poison(level == 2);
            arena(c).reset_owner();
        }
        const size_t oc = old_cap == 0 ? old_cap_bytes() : old_cap == SIZE_MAX ? 0 : old_cap;
        if (oc != 0) arena(kOld).init(oc);
        arena(kOld).set_poison(level == 2);
        arena(kOld).reset_owner();
        any_ready().store(true, std::memory_order_release);
    }
    active_storage().store(level, std::memory_order_relaxed);
}

inline thread_local Arena* t_arena = nullptr;
// Test probe: depth of the recording hot path on this thread (record_display_list_command, the COPY_REPLAY
// append, GX2EndDisplayList). rec_arena_test's operator new counts heap calls made inside it.
inline thread_local uint32_t t_hot = 0;
struct Hot {
    Hot() { ++t_hot; }
    ~Hot() { --t_hot; }
    Hot(const Hot&) = delete;
    Hot& operator=(const Hot&) = delete;
};

// Payload allocations of this thread go to `core`'s arena while the scope lives (when active).
struct Scope {
    Arena* prev;
    explicit Scope(uint32_t core) : prev(t_arena) {
        t_arena = active() != 0 && core < kCores ? &arena(core) : nullptr;
    }
    ~Scope() { t_arena = prev; }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

inline void* allocate_bytes(size_t n) {
    if (Arena* a = t_arena) {
        if (void* p = a->alloc(n)) return p;
    }
    return ::operator new(n);
}
inline void deallocate_bytes(void* p, size_t n) {
    if (p == nullptr) return;
    if (any_ready().load(std::memory_order_relaxed)) {
        Arena* a = arenas();
        for (size_t c = 0; c < kArenas; ++c)
            if (a[c].owns(p)) {
                a[c].free(p, n);
                return;
            }
    }
    ::operator delete(p);
}

// Stateless allocator: all instances are equal (moves steal storage, copies allocate via the calling thread).
template <class T>
struct Alloc {
    using value_type = T;
    using is_always_equal = std::true_type;
    Alloc() noexcept = default;
    template <class U>
    Alloc(const Alloc<U>&) noexcept {}
    T* allocate(size_t n) { return static_cast<T*>(allocate_bytes(n * sizeof(T))); }
    void deallocate(T* p, size_t n) noexcept { deallocate_bytes(p, n * sizeof(T)); }
    template <class U>
    bool operator==(const Alloc<U>&) const noexcept { return true; }
};

// ---- nxrecarena2: generations ------------------------------------------------------------------------------------

// Payload allocations of this thread go to `a` (nullptr = the heap) while the scope lives.
struct ScopeTo {
    Arena* prev;
    explicit ScopeTo(Arena* a) : prev(t_arena) { t_arena = a; }
    ~ScopeTo() { t_arena = prev; }
    ScopeTo(const ScopeTo&) = delete;
    ScopeTo& operator=(const ScopeTo&) = delete;
};
// Which arena holds `p`: 0..kCores-1 young, kOld, -1 = heap / none.
inline int arena_index(const void* p) {
    if (p == nullptr || !any_ready().load(std::memory_order_relaxed)) return -1;
    Arena* a = arenas();
    for (size_t c = 0; c < kArenas; ++c)
        if (a[c].owns(p)) return static_cast<int>(c);
    return -1;
}

// Copy one payload out of a young arena (from_young) or out of the old arena (!from_young) into the next
// generation: old arena (young stage, when ready) else the heap. Exact bytes, same size; the old storage is released
// through its chunk's refcount. Caller: the list-table lock holder (the old arena's only writer). Returns the bytes
// moved, 0 if the payload is not in the source generation.
template <class V>
size_t promote(V& data, bool from_young) {
    if (data.empty()) return 0;
    const int at = arena_index(data.data());
    if (from_young ? !(at >= 0 && at < static_cast<int>(kCores)) : at != static_cast<int>(kOld)) return 0;
    Arena* to = from_young && arena(kOld).ready() ? &arena(kOld) : nullptr;
    V copy;
    {
        const ScopeTo scope(to);
        copy.reserve(data.size());
        copy.assign(data.begin(), data.end());
    }
    if (from_young && arena_index(copy.data()) != static_cast<int>(kOld))
        counters().promo_to_heap.fetch_add(1, std::memory_order_relaxed);
    data.swap(copy);  // `copy` now holds the old storage: released below
    return data.size();
}

struct AgeItem {
    uint32_t address;
    uint64_t gen;  // the recording's generation (Gx2Runtime: RecordedDisplayList::arena_gen)
    uint64_t due;  // swap count at which it is promoted
};
// FIFO with amortised compaction (no heap call once the capacity has grown). Owner: the list-table lock holder.
class AgeQueue {
public:
    static constexpr size_t kReserve = 8192;
    void push(const AgeItem& item) {
        if (q_.capacity() == 0) q_.reserve(kReserve);  // once
        if (head_ >= 1024 && head_ * 2 >= q_.size()) {
            q_.erase(q_.begin(), q_.begin() + static_cast<std::ptrdiff_t>(head_));
            head_ = 0;
        }
        q_.push_back(item);
    }
    bool empty() const { return head_ == q_.size(); }
    size_t size() const { return q_.size() - head_; }
    const AgeItem& front() const { return q_[head_]; }
    void pop() {
        if (++head_ == q_.size()) {
            q_.clear();
            head_ = 0;
        }
    }
    void clear() {
        q_.clear();
        head_ = 0;
    }

private:
    std::vector<AgeItem> q_;
    size_t head_{};
};

// What the table says about a due item.
enum class Visit { gone, busy, none, moved };
inline constexpr uint32_t kPumpLists = 16;  // recordings promoted per pump
inline constexpr uint32_t kPumpPops = 96;   // queue items looked at per pump (stale / busy / nothing to move)
inline constexpr size_t kQueueSoft = 4096;  // beyond this the young FIFO drains before due (no swaps, e.g. loads)

// One pump (the list-table lock holder, after each stored recording). `visit(item, from_young)` looks the item up
// and, if it is still the same recording and not in an active replay, promotes its payloads (promote() on each
// command's data) and says whether any payload moved. A young item that moved into the old arena enters the old
// queue. Pressure (a cap fallback since the last pump) promotes the oldest items before they are due.
// Negative control (tests): no promotion at all (the nxrecalloc behaviour: long-lived lists pin their chunks).
inline std::atomic<bool>& pump_disabled_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
template <class F>
void pump(AgeQueue& young, AgeQueue& old, uint64_t now, F&& visit) {
    if (pump_disabled_for_test().load(std::memory_order_relaxed)) {
        young.clear();
        old.clear();
        return;
    }
    const auto take_pressure = [](size_t first, size_t last) {
        bool p = false;
        for (size_t c = first; c < last; ++c)
            if (arena(c).pressure.load(std::memory_order_relaxed)) p |= arena(c).pressure.exchange(false);
        return p;
    };
    const bool pressure_young = take_pressure(0, kCores);
    const bool pressure_old = take_pressure(kOld, kArenas);
    if (pressure_young || pressure_old) counters().promo_pressure.fetch_add(1, std::memory_order_relaxed);
    uint32_t moved = 0, pops = 0;
    const auto drain = [&](AgeQueue& q, bool from_young, bool pressure) {
        // items pushed back during this pass (busy) are not looked at again in the same pass
        size_t left = q.size();
        while (left != 0 && !q.empty() && moved < kPumpLists && pops < kPumpPops) {
            const AgeItem item = q.front();
            if (item.due > now && !pressure) break;
            q.pop();
            --left;
            switch (visit(item, from_young)) {
            case Visit::gone:
                ++pops;
                counters().promo_stale.fetch_add(1, std::memory_order_relaxed);
                break;
            case Visit::busy:
                ++pops;
                counters().promo_busy.fetch_add(1, std::memory_order_relaxed);
                q.push({item.address, item.gen, now + 1});
                break;
            case Visit::none:
                ++pops;
                break;
            case Visit::moved:
                ++moved;
                if (from_young) {
                    counters().promo_young.fetch_add(1, std::memory_order_relaxed);
                    if (arena(kOld).ready()) old.push({item.address, item.gen, now + age_old()});
                } else {
                    counters().promo_old.fetch_add(1, std::memory_order_relaxed);
                }
                break;
            }
        }
    };
    drain(young, true, pressure_young || young.size() > kQueueSoft);
    drain(old, false, pressure_old);
}
// Promote every payload of one recording's commands (a range of objects with a `data` member).
template <class Commands>
bool promote_commands(Commands& commands, bool from_young) {
    bool any = false;
    for (auto& c : commands) {
        const size_t n = promote(c.data, from_young);
        if (n == 0) continue;
        any = true;
        if (from_young) {
            counters().promo_young_payloads.fetch_add(1, std::memory_order_relaxed);
            counters().promo_young_bytes.fetch_add(n, std::memory_order_relaxed);
        } else {
            counters().promo_old_bytes.fetch_add(n, std::memory_order_relaxed);
        }
    }
    return any;
}

// Census suffix (per report; deltas of the cumulative counters, per frame): " recarena=alloc:..,kb:..,big:..,cap:..,
// new:..,reuse:..,free:..,end_heap:..,vec_drop:..,foreign:<total>,fresh_left:c0/c1/c2,hit:<%>,promo:<lists>,
// promo_kb:..,to_heap:..,old:<lists old->heap>,old_kb:..,old_alloc:..,old_cap:..,stale:..,busy:..,pressure:..,
// handover:<total>,old_fresh:<chunks>". hit = young arena allocations / all payload allocations of the record path
// (alloc / (alloc + big + cap)). Empty when off.
inline std::string census(double frames) {
    if (active() == 0 || frames <= 0) return {};
    enum { kAlloc, kBig, kCap, kNew, kReuse, kFree, kBytes, kEndHeap, kVecDrop, kForeign, kPromo, kPromoB, kToHeap,
           kOldP, kOldB, kOldAlloc, kOldCap, kStale, kBusy, kPressure, kHand, kN };
    static uint64_t last[kN]{};
    uint64_t now[kN]{};
    for (size_t c = 0; c < kCores; ++c) {
        const Stats& s = arena(c).stats;
        now[kAlloc] += s.allocs.load(std::memory_order_relaxed);
        now[kBig] += s.fallback_big.load(std::memory_order_relaxed);
        now[kCap] += s.fallback_cap.load(std::memory_order_relaxed);
        now[kNew] += s.chunks_new.load(std::memory_order_relaxed);
        now[kReuse] += s.chunks_reused.load(std::memory_order_relaxed);
        now[kFree] += s.frees.load(std::memory_order_relaxed);
        now[kBytes] += s.bytes.load(std::memory_order_relaxed);
        now[kHand] += s.handover.load(std::memory_order_relaxed);
    }
    for (size_t c = 0; c < kArenas; ++c) now[kForeign] += arena(c).stats.foreign.load(std::memory_order_relaxed);
    const Stats& o = arena(kOld).stats;
    now[kOldAlloc] = o.allocs.load(std::memory_order_relaxed);
    now[kOldCap] = o.fallback_cap.load(std::memory_order_relaxed);
    const Counters& k = counters();
    now[kEndHeap] = k.end_heap.load(std::memory_order_relaxed);
    now[kVecDrop] = k.vec_dropped.load(std::memory_order_relaxed);
    now[kPromo] = k.promo_young.load(std::memory_order_relaxed);
    now[kPromoB] = k.promo_young_bytes.load(std::memory_order_relaxed);
    now[kToHeap] = k.promo_to_heap.load(std::memory_order_relaxed);
    now[kOldP] = k.promo_old.load(std::memory_order_relaxed);
    now[kOldB] = k.promo_old_bytes.load(std::memory_order_relaxed);
    now[kStale] = k.promo_stale.load(std::memory_order_relaxed);
    now[kBusy] = k.promo_busy.load(std::memory_order_relaxed);
    now[kPressure] = k.promo_pressure.load(std::memory_order_relaxed);
    double d[kN];
    for (int i = 0; i < kN; ++i) d[i] = static_cast<double>(now[i] - last[i]);
    const double tries = d[kAlloc] + d[kBig] + d[kCap];
    char buf[640];
    std::snprintf(buf, sizeof buf,
                  " recarena=alloc:%.1f,kb:%.1f,big:%.1f,cap:%.1f,new:%.1f,reuse:%.1f,free:%.1f,end_heap:%.1f,"
                  "vec_drop:%.1f,foreign:%llu,fresh_left:%u/%u/%u,hit:%.1f,promo:%.2f,promo_kb:%.1f,to_heap:%.2f,"
                  "old:%.2f,old_kb:%.1f,old_alloc:%.1f,old_cap:%.2f,stale:%.1f,busy:%.2f,pressure:%.2f,handover:%llu,"
                  "old_fresh:%u",
                  d[kAlloc] / frames, d[kBytes] / 1024.0 / frames, d[kBig] / frames, d[kCap] / frames,
                  d[kNew] / frames, d[kReuse] / frames, d[kFree] / frames, d[kEndHeap] / frames, d[kVecDrop] / frames,
                  static_cast<unsigned long long>(now[kForeign]), arena(0).chunks_fresh_left(),
                  arena(1).chunks_fresh_left(), arena(2).chunks_fresh_left(),
                  tries > 0 ? 100.0 * d[kAlloc] / tries : 100.0, d[kPromo] / frames, d[kPromoB] / 1024.0 / frames,
                  d[kToHeap] / frames, d[kOldP] / frames, d[kOldB] / 1024.0 / frames, d[kOldAlloc] / frames,
                  d[kOldCap] / frames, d[kStale] / frames, d[kBusy] / frames, d[kPressure] / frames,
                  static_cast<unsigned long long>(now[kHand]), arena(kOld).chunks_fresh_left());
    for (int i = 0; i < kN; ++i) last[i] = now[i];
    return buf;
}

}  // namespace nwii::runtime::recarena
