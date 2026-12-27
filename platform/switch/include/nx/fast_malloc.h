// nxfastmalloc (2026-12-24) -DNWIIU_NX_FASTMALLOC=1 + env NWIIU_NX_FASTMALLOC=1: a thread-caching small-block
// allocator in front of newlib's malloc. Pure logic (no libnx), unit tested on the host (nx_fast_malloc_test).
//
// Why: on HW (hw49ana / hw51ana) the render thread spent ~35-39 ms/f in newlib malloc/free and ~12 ms/f waiting for
// newlib's single global malloc lock, and the main thread ~13 ms/f on the same lock. newlib (dlmalloc 2.6.4) takes
// that lock for every call. Here a block of <= kMaxSmall bytes comes from a per-thread free list (no lock, no
// atomics); only a batch refill / batch release takes a per-size-class lock. Larger requests and every block that
// newlib handed out stay with newlib.
//
// Layout: 28 size classes (16 .. 4096 bytes, <= 25 % rounding above 128 bytes). Small blocks live in 256 KiB chunks
// taken from newlib (memalign 256 KiB), one class per chunk, a 64-byte header at the chunk start (so a block's
// class is one mask away). A radix bitmap over the address space marks our chunks: free() of any pointer is
// "ours?" (two loads) -> ours or newlib's. A chunk whose blocks are all free again goes back to newlib once its
// class already holds kSpareEmpty empty chunks, so memory returns.
//
// Memory bound (deterministic): per thread slot <= ~32 KiB per class (<= ~0.9 MiB per thread, kMaxSlots slots);
// per class <= kSpareEmpty empty chunks + the partially used ones. No OS virtual-memory API: chunks are newlib
// memory. Cross-thread free is fine: a freed block goes to the freeing thread's cache (blocks belong to a class,
// not to a thread). A thread that exits flushes its cache (Front::thread_exit, libnx TLS destructor on NX).
//
// Front<> is the malloc / free / realloc / calloc / memalign / usable-size layer the NX glue (nx_fastmalloc.cpp)
// wraps newlib's _malloc_r & co. with. Real::in_real() must say "this thread is inside newlib's allocator" (NX:
// it holds newlib's malloc lock): newlib's own _realloc_r / _memalign_r call _malloc_r, which the link wraps too,
// and those inner calls must get newlib memory (newlib reads its chunk headers), never a small or big block.
// _realloc_r takes the lock before its inner malloc; _memalign_r does NOT (nxbigcache fix, b28.elf: bl
// __wrap__malloc_r at +0x54, bl __wrap___malloc_lock at +0x64), so every call of the real memalign is bracketed
// with Real::enter_real() / leave_real() (NX: take newlib's recursive lock first).
#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cerrno>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include <string>

namespace nwii::nx::fastmalloc {

inline constexpr size_t kClasses = 28;
inline constexpr size_t kMaxSmall = 4096;
inline constexpr unsigned kChunkShift = 18;
inline constexpr size_t kChunk = size_t{1} << kChunkShift;  // 256 KiB
inline constexpr size_t kChunkHeader = 64;
inline constexpr size_t kMaxSlots = 64;
inline constexpr uint32_t kSpareEmpty = 1;              // empty chunks a class keeps before returning one
inline constexpr size_t kCacheBytesPerClass = 32 << 10;  // per thread slot
inline constexpr uint32_t kChunkMagic = 0x464d4331u;    // "FMC1"

// nxbigcache (2026-12-24) env NWIIU_NX_FASTMALLOC_BIG=1 (needs FASTMALLOC): requests kMaxSmall+1 .. kMaxBig with
// align <= 16 get a newlib block with a 16-byte header, cached by size class when freed (per-thread + central), so
// newlib's large-bin walk (_malloc_r+0x228..0x23c, hw51: 30.6 ms/f on render) only runs on a cache miss.
// Header at user-16: (user ^ kBigMagic2), at user-8: kBigTag | class. For a newlib pointer user-8 is its chunk
// size field (< 2^40), so the tag never matches; user-16 is a second check.
inline constexpr size_t kBigClasses = 32;  // 4 per power of two, 5 KiB .. 1 MiB
inline constexpr size_t kMaxBig = size_t{1} << 20;
inline constexpr size_t kBigTC = 16;  // classes <= 64 KiB also have a per-thread cache
inline constexpr size_t kBigHeader = 16;
inline constexpr uint64_t kBigTag = 0xFA57000000000000ull;
inline constexpr uint64_t kBigTagMask = 0xFFFF000000000000ull;
inline constexpr uint64_t kBigMagic2 = 0x6269676361636865ull;  // "bigcache"
inline constexpr size_t kBigDefaultBound = size_t{24} << 20;
inline constexpr uint32_t kBigIdleTicks = 2;
inline constexpr size_t kMaxServedAlign = 64;  // nxfmcover: memalign up to this alignment is served (small or big)

// nxfmcover (2026-12-24): why a call still reached newlib (per slot, per frame on the fmalloc: line as why=).
// hw55 (best28b): main 406 fast vs 1480 newlib per frame with BIG on and no big misses, so the newlib traffic came
// through realloc / memalign / the inner-call guard, not through malloc sizes.
enum Why : unsigned {
    kWhySize,      // > kMaxBig, or > kMaxSmall with the big cache off
    kWhyMemalign,  // memalign with align > kMaxServedAlign (or not served)
    kWhyRealloc,   // realloc of a newlib block that stays with newlib (> kMaxBig)
    kWhyRefill,    // small refill / big alloc returned null (newlib fallback)
    kWhyInReal,    // the call came while this thread was inside newlib (inner call; correct, but counted)
    kWhyMalServed, // memalign served by the front (not a newlib call)
    kWhyMigrated,  // realloc moved a newlib block into the front (one newlib free)
    kWhyN
};  // ticks = fmalloc: lines (300 swaps): a class idle 600 swaps is trimmed

// 16..128 step 16 (8 classes), then 4 classes per power of two up to 4096.
constexpr size_t class_size(size_t i) {
    if (i < 8) return 16 * (i + 1);
    const size_t g = (i - 8) / 4, j = (i - 8) % 4, k = 7 + g;
    return (size_t{1} << k) + (j + 1) * (size_t{1} << (k - 2));
}
static_assert(class_size(kClasses - 1) == kMaxSmall);
inline size_t class_of(size_t n) {  // n <= kMaxSmall
    if (n <= 128) return n == 0 ? 0 : (n - 1) >> 4;
    const size_t m = n - 1;
    const unsigned k = 63u - static_cast<unsigned>(__builtin_clzll(m));
    return 8 + (k - 7) * 4 + ((m - (size_t{1} << k)) >> (k - 2));
}
constexpr uint32_t cache_cap(size_t i) {
    const size_t c = kCacheBytesPerClass / class_size(i);
    return static_cast<uint32_t>(c < 8 ? 8 : c > 256 ? 256 : c);
}
constexpr uint32_t chunk_capacity(size_t i) { return static_cast<uint32_t>((kChunk - kChunkHeader) / class_size(i)); }

constexpr size_t big_class_size(size_t i) {
    const size_t g = i / 4, j = i % 4, k = 12 + g;
    return (size_t{1} << k) + (j + 1) * (size_t{1} << (k - 2));
}
static_assert(big_class_size(0) == 5120 && big_class_size(kBigClasses - 1) == kMaxBig);
inline size_t big_class_of(size_t n) {  // kMaxSmall < n <= kMaxBig
    const size_t m = n - 1;
    const unsigned k = 63u - static_cast<unsigned>(__builtin_clzll(m));
    return (k - 12) * 4 + ((m - (size_t{1} << k)) >> (k - 2));
}
// Per-thread cache depth: 2 blocks up to 16 KiB, 1 up to 64 KiB (<= ~0.5 MiB per thread), none above.
constexpr uint32_t big_tc_cap(size_t i) { return i < 8 ? 2 : i < kBigTC ? 1 : 0; }

// One writer (the slot's thread); any thread may read (line / stats).
inline void bump(std::atomic<uint64_t>& c, uint64_t d = 1) {
    c.store(c.load(std::memory_order_relaxed) + d, std::memory_order_relaxed);
}

struct Slot {
    std::atomic<uint8_t> used{0};
    std::atomic<uint8_t> role{0};
    void* head[kClasses]{};
    uint32_t count[kClasses]{};
    // cumulative counters
    std::atomic<uint64_t> allocs{}, frees{}, hits{}, refills{}, releases{}, lock_waits{}, large{};
    std::atomic<uint64_t> cached_bytes{};  // current
    // nxbigcache: per-thread big-block cache (classes < kBigTC) + counters
    void* bhead[kBigTC]{};
    uint8_t bcount[kBigTC]{};
    std::atomic<uint64_t> big_hits{}, big_miss{};
    std::atomic<uint64_t> why[kWhyN]{};  // nxfmcover
    // nxmainrt (Real::cached_slot): the thread key of the thread that owns the slot while it is claimed, 0 after
    // thread_exit. A cached pointer is used only when this equals the caller's key (stale-pointer guard).
    std::atomic<uintptr_t> owner{0};
};

struct Stats {
    uint64_t chunks{}, chunk_bytes{}, chunks_returned{}, chunk_fail{}, central_free_bytes{}, cached_bytes{};
    uint32_t slots_used{};
};

// Per-line state for format_line (deltas per slot).
struct LineState {
    uint64_t swap{};
    uint64_t last[kMaxSlots][8]{};
    uint64_t blast[3]{};  // nxbigcache: hits, misses, newlib-path calls at the previous line
    uint64_t wlast[kWhyN]{};  // nxfmcover: why counters at the previous line
};

// Backend: void* chunk_alloc(size_t bytes, size_t align); void chunk_free(void*); void* meta_alloc(size_t bytes)
// (zeroed, never freed). Lock: lock() / unlock() / try_lock(). AddrBits: user addresses are below 2^AddrBits.
template <class Backend, class Lock, unsigned AddrBits = 48>
class Heap {
    static_assert(AddrBits > 32 && AddrBits <= 56);

public:
    using LockType = Lock;

private:
    struct Chunk {
        uint32_t magic;
        uint16_t cls;
        uint16_t linked;  // in its class's partial list
        uint32_t capacity, nfree, bump, pad;
        void* free_head;
        Chunk* prev;
        Chunk* next;
    };
    static_assert(sizeof(Chunk) <= kChunkHeader);
    static constexpr size_t kLeafBits = size_t{1} << (32 - kChunkShift);  // chunks per 4 GiB
    struct Leaf {
        std::atomic<uint64_t> w[kLeafBits / 64];
    };
    struct alignas(64) Central {
        Lock mu{};
        Chunk* partial{};
        uint32_t empty{};
        std::atomic<uint64_t> free_blocks{};
        std::atomic<uint64_t> chunks{};  // nxallocgrow: chunks of this class (for live_kb)
    };

public:
    constexpr Heap() = default;
    explicit Heap(const Backend& b) : backend_(b) {}
    Backend& backend() { return backend_; }

    // ---- thread slots ----
    Slot* claim_slot() {
        for (auto& s : slots_) {
            uint8_t z = 0;
            if (s.used.load(std::memory_order_relaxed) == 0 &&
                s.used.compare_exchange_strong(z, 1, std::memory_order_acquire))
                return &s;
        }
        return nullptr;
    }
    // Flushes the cache and frees the slot for another thread (call on the slot's thread or after it ended).
    void release_slot(Slot* s) {
        if (s == nullptr) return;
        flush(s);
        s->role.store(0, std::memory_order_relaxed);
        s->owner.store(0, std::memory_order_relaxed);  // nxmainrt: no cached pointer matches a free slot
        s->used.store(0, std::memory_order_release);
    }
    // Returns every cached block of the slot to the central lists (and empty chunks beyond the spares to newlib).
    void flush(Slot* s) {
        for (size_t c = 0; c < kClasses; ++c)
            if (s->count[c] != 0) release(s, c, s->count[c]);
    }

    // ---- blocks ----
    // n <= kMaxSmall. s may be nullptr (no slot: straight from / to the central lists). nullptr = no chunk memory.
    void* alloc(Slot* s, size_t n) { return alloc_class(s, class_of(n)); }
    // nxfmcover: a block of class c (memalign picks a class whose size is a multiple of the alignment).
    void* alloc_class(Slot* s, size_t c) {
        if (s == nullptr) {
            void* one = nullptr;
            take(nullptr, c, 1, &one, nullptr);
            return one;
        }
        bump(s->allocs);
        if (s->head[c] == nullptr) {
            const uint32_t want = cache_cap(c) / 2;
            void* h = nullptr;
            uint32_t got = 0;
            take(s, c, want, &h, &got);
            if (got == 0) return nullptr;
            bump(s->refills);
            s->head[c] = h;
            s->count[c] = got;
            bump(s->cached_bytes, uint64_t{got} * class_size(c));
        } else {
            bump(s->hits);
        }
        void* p = s->head[c];
        s->head[c] = *static_cast<void**>(p);
        --s->count[c];
        s->cached_bytes.store(s->cached_bytes.load(std::memory_order_relaxed) - class_size(c),
                              std::memory_order_relaxed);
        return p;
    }

    bool owns(const void* p) const {
        const uintptr_t a = reinterpret_cast<uintptr_t>(p);
        if ((a >> AddrBits) != 0) return false;
        const Leaf* leaf = top_[a >> 32].load(std::memory_order_acquire);
        if (leaf == nullptr) return false;
        const size_t bit = (a & 0xFFFFFFFFu) >> kChunkShift;
        return (leaf->w[bit / 64].load(std::memory_order_acquire) >> (bit % 64)) & 1u;
    }
    static size_t usable(const void* p) { return class_size(chunk_of(p)->cls); }
    // Debug check: p is the start of a block of its chunk.
    static bool valid_block(const void* p) {
        const Chunk* ch = chunk_of(p);
        if (ch->magic != kChunkMagic) return false;
        const size_t off = reinterpret_cast<uintptr_t>(p) - reinterpret_cast<uintptr_t>(ch) - kChunkHeader;
        return reinterpret_cast<uintptr_t>(p) >= reinterpret_cast<uintptr_t>(ch) + kChunkHeader &&
               off % class_size(ch->cls) == 0 && off / class_size(ch->cls) < ch->capacity;
    }

    // p must be owned.
    void free(Slot* s, void* p) {
        const size_t c = chunk_of(p)->cls;
        if (s == nullptr) {
            *static_cast<void**>(p) = nullptr;
            give(nullptr, c, p, 1);
            return;
        }
        bump(s->frees);
        *static_cast<void**>(p) = s->head[c];
        s->head[c] = p;
        bump(s->cached_bytes, class_size(c));
        if (++s->count[c] > cache_cap(c)) release(s, c, cache_cap(c) / 2);
    }

    Stats stats() const {
        Stats st;
        st.chunks = chunks_.load(std::memory_order_relaxed);
        st.chunk_bytes = st.chunks * kChunk;
        st.chunks_returned = returned_.load(std::memory_order_relaxed);
        st.chunk_fail = chunk_fail_.load(std::memory_order_relaxed);
        for (size_t c = 0; c < kClasses; ++c)
            st.central_free_bytes += central_[c].free_blocks.load(std::memory_order_relaxed) * class_size(c);
        for (const auto& s : slots_) {
            if (s.used.load(std::memory_order_relaxed) != 0) ++st.slots_used;
            st.cached_bytes += s.cached_bytes.load(std::memory_order_relaxed);
        }
        return st;
    }
    const Slot& slot_at(size_t i) const { return slots_[i]; }
    // nxallocgrow: bytes of class c handed out by the central lists (live blocks + blocks in thread caches, which are
    // bounded by kCacheBytesPerClass per slot): chunks x capacity - central free. No table, no lock.
    uint64_t class_out_bytes(size_t c) const {
        const Central& cl = central_[c];
        const uint64_t total = cl.chunks.load(std::memory_order_relaxed) * chunk_capacity(c);
        const uint64_t fr = cl.free_blocks.load(std::memory_order_relaxed);
        return (total > fr ? total - fr : 0) * class_size(c);
    }

    // "fmalloc: swap=N <role>=a<allocs/f>,f<frees/f>,hit<%>,lw<lock waits/f>,big<newlib/f> .. cache_kb= central_kb=
    // chunk_mb= chunks= ret= fail= slots=" (per frame since the previous line; roles with no traffic left out).
    template <class RoleName>
    std::string format_line(uint64_t swap, LineState& ls, RoleName role_name, unsigned roles) const {
        const double f = swap > ls.swap ? static_cast<double>(swap - ls.swap) : 1.0;
        ls.swap = swap;
        constexpr unsigned kMaxRoles = 16;
        uint64_t agg[kMaxRoles][8]{};
        for (size_t i = 0; i < kMaxSlots; ++i) {
            const Slot& s = slots_[i];
            const uint64_t now[8] = {s.allocs.load(std::memory_order_relaxed), s.frees.load(std::memory_order_relaxed),
                                     s.hits.load(std::memory_order_relaxed), s.lock_waits.load(std::memory_order_relaxed),
                                     s.large.load(std::memory_order_relaxed), s.refills.load(std::memory_order_relaxed),
                                     s.big_hits.load(std::memory_order_relaxed), s.big_miss.load(std::memory_order_relaxed)};
            unsigned r = s.role.load(std::memory_order_relaxed);
            if (r >= roles || r >= kMaxRoles) r = 0;
            for (int k = 0; k < 8; ++k) {
                agg[r][k] += now[k] - ls.last[i][k];
                ls.last[i][k] = now[k];
            }
        }
        std::string out = "fmalloc: swap=" + std::to_string(swap);
        char buf[160];
        for (unsigned r = 0; r < roles && r < kMaxRoles; ++r) {
            const uint64_t* a = agg[r];
            if (a[0] + a[1] + a[4] + a[6] + a[7] == 0) continue;
            std::snprintf(buf, sizeof buf, " %s=a%.0f,f%.0f,hit%.0f,lw%.1f,big%.0f", role_name(r), a[0] / f, a[1] / f,
                          a[0] ? 100.0 * static_cast<double>(a[2]) / static_cast<double>(a[0]) : 0.0, a[3] / f,
                          a[4] / f);
            out += buf;
            if (a[6] + a[7] != 0) {  // nxbigcache: big-cache hits / misses (misses are newlib calls)
                std::snprintf(buf, sizeof buf, ",bh%.0f,bm%.1f", a[6] / f, a[7] / f);
                out += buf;
            }
        }
        const Stats st = stats();
        std::snprintf(buf, sizeof buf, " cache_kb=%llu central_kb=%llu chunk_mb=%.1f chunks=%llu ret=%llu fail=%llu slots=%u\n",
                      static_cast<unsigned long long>(st.cached_bytes >> 10),
                      static_cast<unsigned long long>(st.central_free_bytes >> 10),
                      static_cast<double>(st.chunk_bytes) / 1048576.0, static_cast<unsigned long long>(st.chunks),
                      static_cast<unsigned long long>(st.chunks_returned), static_cast<unsigned long long>(st.chunk_fail),
                      st.slots_used);
        out += buf;
        // nxallocgrow: " live_kb=<total>(<class bytes>:<KiB>,...)" (classes with >= 1 KiB out; includes thread caches)
        out.pop_back();
        std::string cls;
        uint64_t tot = 0;
        for (size_t c = 0; c < kClasses; ++c) {
            const uint64_t kb = class_out_bytes(c) >> 10;
            tot += kb;
            if (kb == 0) continue;
            std::snprintf(buf, sizeof buf, "%s%zu:%llu", cls.empty() ? "" : ",", class_size(c),
                          static_cast<unsigned long long>(kb));
            cls += buf;
        }
        out += " live_kb=" + std::to_string(tot) + "(" + cls + ")\n";
        return out;
    }

private:
    static Chunk* chunk_of(const void* p) {
        return reinterpret_cast<Chunk*>(reinterpret_cast<uintptr_t>(p) & ~(uintptr_t{kChunk} - 1));
    }
    void lock(Slot* s, Lock& mu) {
        if (mu.try_lock()) return;
        if (s != nullptr) bump(s->lock_waits);
        mu.lock();
    }
    static void unlink(Central& cl, Chunk* ch) {
        if (ch->prev) ch->prev->next = ch->next;
        else cl.partial = ch->next;
        if (ch->next) ch->next->prev = ch->prev;
        ch->prev = ch->next = nullptr;
        ch->linked = 0;
    }
    static void link_front(Central& cl, Chunk* ch) {
        ch->prev = nullptr;
        ch->next = cl.partial;
        if (cl.partial) cl.partial->prev = ch;
        cl.partial = ch;
        ch->linked = 1;
    }

    // Up to `want` blocks of class c as a list (*head); *got = count (may be nullptr when want == 1).
    void take(Slot* s, size_t c, uint32_t want, void** head, uint32_t* got) {
        Central& cl = central_[c];
        uint32_t n = 0;
        void* h = nullptr;
        lock(s, cl.mu);
        for (;;) {
            while (n < want && cl.partial != nullptr) {
                Chunk* ch = cl.partial;
                if (ch->nfree == ch->capacity) --cl.empty;
                while (n < want && ch->nfree != 0) {
                    void* p;
                    if (ch->free_head != nullptr) {
                        p = ch->free_head;
                        ch->free_head = *static_cast<void**>(p);
                    } else {
                        p = reinterpret_cast<char*>(ch) + kChunkHeader + size_t{ch->bump++} * class_size(c);
                    }
                    --ch->nfree;
                    *static_cast<void**>(p) = h;
                    h = p;
                    ++n;
                }
                if (ch->nfree == 0) unlink(cl, ch);
            }
            if (n == want) break;
            // No free block: a new chunk from the backend, without the class lock held (the backend is newlib).
            cl.mu.unlock();
            Chunk* ch = new_chunk(c);
            lock(s, cl.mu);
            if (ch == nullptr) break;
            link_front(cl, ch);
            ++cl.empty;
            cl.chunks.store(cl.chunks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
            cl.free_blocks.store(cl.free_blocks.load(std::memory_order_relaxed) + ch->capacity, std::memory_order_relaxed);
        }
        cl.free_blocks.store(cl.free_blocks.load(std::memory_order_relaxed) - n, std::memory_order_relaxed);
        cl.mu.unlock();
        *head = h;
        if (got) *got = n;
    }

    // Gives back the list `h` of n blocks of class c (each block's first word links to the next).
    void give(Slot* s, size_t c, void* h, uint32_t n) {
        Central& cl = central_[c];
        Chunk* to_free = nullptr;  // fully free chunks beyond the spares, linked through next
        lock(s, cl.mu);
        for (uint32_t i = 0; i < n; ++i) {
            void* p = h;
            h = *static_cast<void**>(p);
            Chunk* ch = chunk_of(p);
            *static_cast<void**>(p) = ch->free_head;
            ch->free_head = p;
            if (ch->nfree++ == 0) link_front(cl, ch);
            if (ch->nfree == ch->capacity) {
                if (cl.empty >= kSpareEmpty) {
                    unlink(cl, ch);
                    ch->next = to_free;
                    to_free = ch;
                    cl.chunks.store(cl.chunks.load(std::memory_order_relaxed) - 1, std::memory_order_relaxed);
                    cl.free_blocks.store(cl.free_blocks.load(std::memory_order_relaxed) - (ch->capacity - 1),
                                         std::memory_order_relaxed);
                    continue;
                }
                ++cl.empty;
            }
            cl.free_blocks.store(cl.free_blocks.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        }
        cl.mu.unlock();
        while (to_free != nullptr) {
            Chunk* next = to_free->next;
            drop_chunk(to_free);
            to_free = next;
        }
    }

    // Moves n blocks from the slot's class-c cache to the central list.
    void release(Slot* s, size_t c, uint32_t n) {
        void* h = s->head[c];
        void* last = h;
        for (uint32_t i = 1; i < n; ++i) last = *static_cast<void**>(last);
        s->head[c] = *static_cast<void**>(last);
        *static_cast<void**>(last) = nullptr;
        s->count[c] -= n;
        s->cached_bytes.store(s->cached_bytes.load(std::memory_order_relaxed) - uint64_t{n} * class_size(c),
                              std::memory_order_relaxed);
        bump(s->releases);
        give(s, c, h, n);
    }

    Chunk* new_chunk(size_t c) {
        void* mem = backend_.chunk_alloc(kChunk, kChunk);
        const uintptr_t a = reinterpret_cast<uintptr_t>(mem);
        if (mem == nullptr || (a & (kChunk - 1)) != 0 || (a >> AddrBits) != 0) {
            if (mem != nullptr) backend_.chunk_free(mem);
            chunk_fail_.fetch_add(1, std::memory_order_relaxed);
            return nullptr;
        }
        auto* ch = static_cast<Chunk*>(mem);
        ch->magic = kChunkMagic;
        ch->cls = static_cast<uint16_t>(c);
        ch->linked = 0;
        ch->capacity = chunk_capacity(c);
        ch->nfree = ch->capacity;
        ch->bump = 0;
        ch->pad = 0;
        ch->free_head = nullptr;
        ch->prev = ch->next = nullptr;
        {
            meta_mu_.lock();
            Leaf* leaf = top_[a >> 32].load(std::memory_order_relaxed);
            if (leaf == nullptr) {
                void* m = backend_.meta_alloc(sizeof(Leaf));
                if (m == nullptr) {
                    meta_mu_.unlock();
                    backend_.chunk_free(mem);
                    chunk_fail_.fetch_add(1, std::memory_order_relaxed);
                    return nullptr;
                }
                leaf = new (m) Leaf{};
                top_[a >> 32].store(leaf, std::memory_order_release);
            }
            const size_t bit = (a & 0xFFFFFFFFu) >> kChunkShift;
            leaf->w[bit / 64].fetch_or(uint64_t{1} << (bit % 64), std::memory_order_release);
            meta_mu_.unlock();
        }
        chunks_.fetch_add(1, std::memory_order_relaxed);
        return ch;
    }
    void drop_chunk(Chunk* ch) {
        const uintptr_t a = reinterpret_cast<uintptr_t>(ch);
        meta_mu_.lock();
        Leaf* leaf = top_[a >> 32].load(std::memory_order_relaxed);
        const size_t bit = (a & 0xFFFFFFFFu) >> kChunkShift;
        leaf->w[bit / 64].fetch_and(~(uint64_t{1} << (bit % 64)), std::memory_order_release);
        meta_mu_.unlock();
        ch->magic = 0;
        chunks_.fetch_sub(1, std::memory_order_relaxed);
        returned_.fetch_add(1, std::memory_order_relaxed);
        backend_.chunk_free(ch);
    }

    Backend backend_{};
    Lock meta_mu_{};
    std::atomic<uint64_t> chunks_{0}, returned_{0}, chunk_fail_{0};
    std::array<std::atomic<Leaf*>, (size_t{1} << (AddrBits - 32))> top_{};
    std::array<Central, kClasses> central_{};
    std::array<Slot, kMaxSlots> slots_{};
};

// nxbigcache: the large-block cache (kMaxSmall < n <= kMaxBig, align <= 16). Blocks are newlib blocks with a
// 16-byte header (see kBigTag). Freed blocks go to the freeing thread's cache (classes < kBigTC, big_tc_cap deep),
// else to the class's central LIFO (one Lock per class, try_lock first). Everything cached (thread caches included)
// counts against one byte bound: a free that would pass it goes straight back to newlib. tick() (once per fmalloc:
// line) returns the central list of a class that saw no central traffic for kBigIdleTicks ticks; trim_all() (memory
// pressure: a newlib allocation failed) returns every central block. Real: malloc / free (newlib).
template <class Real, class Lock>
class BigCache {
    struct alignas(64) Central {
        Lock mu{};
        void* head{};
        uint32_t count{};
        uint32_t idle{};
        std::atomic<uint64_t> uses{};
        uint64_t seen{};
    };

public:
    constexpr BigCache() = default;

    void enable(bool v, size_t bound) {
        if (v) {
            bound_.store(bound, std::memory_order_relaxed);
            ever_.store(true, std::memory_order_release);
        }
        on_.store(v, std::memory_order_release);
        if (!v) trim_all();
    }
    bool on() const { return on_.load(std::memory_order_relaxed); }
    bool ever() const { return ever_.load(std::memory_order_relaxed); }

    // p is a malloc'd pointer that is not a small block (the two words below it are readable).
#ifdef NWII_FASTMALLOC_TEST_HOOKS
    static inline std::atomic<bool> force_untagged_for_test{false};  // failing-first test only
#endif
    static bool is_big(const void* p) {
#ifdef NWII_FASTMALLOC_TEST_HOOKS
        if (force_untagged_for_test.load(std::memory_order_relaxed)) return false;
#endif
        const auto* w = static_cast<const uint64_t*>(p);
        return (w[-1] & kBigTagMask) == kBigTag && w[-2] == (reinterpret_cast<uintptr_t>(p) ^ kBigMagic2);
    }
    static size_t cls(const void* p) { return static_cast<size_t>(static_cast<const uint64_t*>(p)[-1] & 0xFF); }
    static size_t usable(const void* p) { return big_class_size(cls(p)); }

    // kMaxSmall < n <= kMaxBig. nullptr = newlib had no memory.
    void* alloc(Slot* s, size_t n) {
        const size_t c = big_class_of(n);
        const size_t sz = big_class_size(c);
        if (s != nullptr && c < kBigTC && s->bcount[c] != 0) {
            void* p = s->bhead[c];
            s->bhead[c] = *static_cast<void**>(p);
            --s->bcount[c];
            cached_.fetch_sub(sz, std::memory_order_relaxed);
            bump(s->big_hits);
            return p;
        }
        Central& cl = central_[c];
        lock(s, cl.mu);
        void* p = cl.head;
        if (p != nullptr) {
            cl.head = *static_cast<void**>(p);
            --cl.count;
        }
        cl.uses.store(cl.uses.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        cl.mu.unlock();
        if (p != nullptr) {
            cached_.fetch_sub(sz, std::memory_order_relaxed);
            if (s != nullptr) bump(s->big_hits);
            else nohits_.fetch_add(1, std::memory_order_relaxed);
            return p;
        }
        if (s != nullptr) bump(s->big_miss);
        else nomiss_.fetch_add(1, std::memory_order_relaxed);
        // nxfmcover: every big block is 64-aligned (so memalign <= 64 can use any cached block): newlib gives 16,
        // the header sits right below the user pointer, the 16-byte step count back to newlib's pointer in bits 8-9.
        auto* q = static_cast<char*>(Real::malloc(kBigHeader + sz + 48));
        if (q == nullptr) return nullptr;
        const uintptr_t u = (reinterpret_cast<uintptr_t>(q) + kBigHeader + 63) & ~uintptr_t{63};
        const uint64_t shift = (u - kBigHeader - reinterpret_cast<uintptr_t>(q)) / 16;
        auto* w = reinterpret_cast<uint64_t*>(u);
        w[-2] = u ^ kBigMagic2;
        w[-1] = kBigTag | c | (shift << 8);
        return w;
    }

    // p: is_big(p).
    void free(Slot* s, void* p) {
        const size_t c = cls(p);
        const size_t sz = big_class_size(c);
        if (!on()) {  // switched off: nothing is cached any more
            release_block(p);
            return;
        }
        if (!reserve(sz)) {  // over the bound: straight back to newlib
            over_.fetch_add(1, std::memory_order_relaxed);
            release_block(p);
            return;
        }
        if (s != nullptr && c < kBigTC && s->bcount[c] < big_tc_cap(c)) {
            *static_cast<void**>(p) = s->bhead[c];
            s->bhead[c] = p;
            ++s->bcount[c];
            return;
        }
        Central& cl = central_[c];
        lock(s, cl.mu);
        *static_cast<void**>(p) = cl.head;
        cl.head = p;
        ++cl.count;
        cl.uses.store(cl.uses.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
        cl.mu.unlock();
    }

    // The slot's thread cache -> central lists (thread exit; or the slot's own thread under memory pressure).
    void flush(Slot* s) {
        for (size_t c = 0; c < kBigTC; ++c) {
            while (s->bcount[c] != 0) {
                void* p = s->bhead[c];
                s->bhead[c] = *static_cast<void**>(p);
                --s->bcount[c];
                Central& cl = central_[c];
                cl.mu.lock();
                *static_cast<void**>(p) = cl.head;
                cl.head = p;
                ++cl.count;
                cl.mu.unlock();
            }
        }
    }
    void note_pressure() { pressure_.fetch_add(1, std::memory_order_relaxed); }
    // Every central block back to newlib. Returns the bytes returned.
    uint64_t trim_all() {
        uint64_t bytes = 0;
        for (size_t c = 0; c < kBigClasses; ++c) bytes += trim_class(c);
        return bytes;
    }
    // Idle trim: once per fmalloc: line.
    void tick() {
        for (size_t c = 0; c < kBigClasses; ++c) {
            Central& cl = central_[c];
            const uint64_t u = cl.uses.load(std::memory_order_relaxed);
            cl.mu.lock();
            const bool idle = u == cl.seen;
            cl.seen = u;
            cl.idle = idle ? cl.idle + 1 : 0;
            const bool trim = cl.idle >= kBigIdleTicks && cl.count != 0;
            cl.mu.unlock();
            if (trim) trim_class(c);
        }
    }

    uint64_t cached_bytes() const { return cached_.load(std::memory_order_relaxed); }
    uint32_t central_count(size_t c) const { return central_[c].count; }  // test / stats (racy read)
    uint64_t trimmed_blocks() const { return trimmed_.load(std::memory_order_relaxed); }
    uint64_t over() const { return over_.load(std::memory_order_relaxed); }
    uint64_t pressure_trims() const { return pressure_.load(std::memory_order_relaxed); }
    size_t bound() const { return bound_.load(std::memory_order_relaxed); }
    uint64_t slotless_hits() const { return nohits_.load(std::memory_order_relaxed); }
    uint64_t slotless_misses() const { return nomiss_.load(std::memory_order_relaxed); }

private:
    static void release_block(void* p) {
        const uint64_t shift = (static_cast<uint64_t*>(p)[-1] >> 8) & 3;
        Real::free(static_cast<char*>(p) - kBigHeader - shift * 16);
    }
    // cached_ += sz unless that passes the bound (CAS: the counter itself never exceeds it).
    bool reserve(size_t sz) {
        const size_t bound = bound_.load(std::memory_order_relaxed);
        uint64_t c = cached_.load(std::memory_order_relaxed);
        do {
            if (c + sz > bound) return false;
        } while (!cached_.compare_exchange_weak(c, c + sz, std::memory_order_relaxed));
        return true;
    }
    static void lock(Slot* s, Lock& mu) {
        if (mu.try_lock()) return;
        if (s != nullptr) bump(s->lock_waits);
        mu.lock();
    }
    uint64_t trim_class(size_t c) {
        Central& cl = central_[c];
        cl.mu.lock();
        void* h = cl.head;
        const uint32_t n = cl.count;
        cl.head = nullptr;
        cl.count = 0;
        cl.mu.unlock();
        const uint64_t bytes = uint64_t{n} * big_class_size(c);
        if (n != 0) {
            cached_.fetch_sub(bytes, std::memory_order_relaxed);
            trimmed_.fetch_add(n, std::memory_order_relaxed);
        }
        while (h != nullptr) {  // newlib calls outside the class lock
            void* next = *static_cast<void**>(h);
            release_block(h);
            h = next;
        }
        return bytes;
    }

    std::atomic<bool> on_{false}, ever_{false};
    std::atomic<size_t> bound_{0};  // set by enable(); 0 keeps the front in .bss
    std::atomic<uint64_t> cached_{0}, trimmed_{0}, over_{0}, pressure_{0}, nohits_{0}, nomiss_{0};
    std::array<Central, kBigClasses> central_{};
};

// Real: static void* malloc(size_t); free(void*); void* realloc(void*, size_t); void* memalign(size_t, size_t);
// size_t usable(void*); bool in_real() (this thread is inside the real allocator); enter_real() / leave_real() (make
// in_real() true on this thread for the bracket; nests); void slot_claimed(Slot*) (arrange
// thread_exit(slot) at thread end). Tag gives each Front type its own thread-local state.
// Optional (nxmainrt NWIIU_NX_FAST_TLS, runtime/fast_tls.h): bool cached_on(); Slot* cached_slot() (this thread's
// slot from a per-thread location that needs no TLS call, nullptr = none); void set_cached_slot(Slot*);
// uintptr_t thread_key() (unique among live threads). A cached slot is taken only when its owner equals the key,
// so a stale value (a dead thread's slot on a reused TLS page) never reaches the heap.
template <class R>
concept CachedSlotReal = requires(Slot* s) {
    { R::cached_on() } -> std::convertible_to<bool>;
    { R::cached_slot() } -> std::convertible_to<Slot*>;
    R::set_cached_slot(s);
    { R::thread_key() } -> std::convertible_to<uintptr_t>;
};
template <class HeapT, class Real>
class Front {
    struct Tls {
        Slot* slot;
        uint8_t claiming, no_slot, dead;
    };
    static inline thread_local Tls t_{};
    static constexpr bool kCached = CachedSlotReal<Real>;

public:
    using BigT = BigCache<Real, typename HeapT::LockType>;
    constexpr Front() = default;
    HeapT heap{};
    BigT big{};

    void enable(bool v) { on_.store(v, std::memory_order_release); }
    bool on() const { return on_.load(std::memory_order_relaxed); }
    // nxbigcache: the large-block cache (only takes effect while on()).
    void enable_big(bool v, size_t bound = kBigDefaultBound) { big.enable(v, bound); }

    void* malloc(size_t n) {
        if (!on()) return Real::malloc(n);
        if (Real::in_real()) {
            note(kWhyInReal, /*claim=*/false);
            return Real::malloc(n);
        }
        if (n <= kMaxSmall) {
            if (void* p = heap.alloc(slot(), n)) return p;
            note_large(kWhyRefill);
        } else if (n <= kMaxBig && big.on()) {
            if (void* p = big.alloc(slot(), n)) return p;
            relieve();
            if (void* p = big.alloc(slot(), n)) return p;
            note(kWhyRefill);
            return nullptr;
        } else {
            note_large(kWhySize);
        }
        void* p = Real::malloc(n);
        if (p == nullptr && big.on()) {
            relieve();
            p = Real::malloc(n);
        }
        return p;
    }
    void free(void* p) {
        if (p == nullptr) return;
        if (heap.owns(p)) heap.free(slot(), p);
        else if (big.ever() && BigT::is_big(p)) big.free(slot(), p);
        else Real::free(p);
    }
    void* realloc(void* p, size_t n) {
        if (p == nullptr) return malloc(n);
        if (!heap.owns(p)) {
            if (big.ever() && BigT::is_big(p)) {
                if (n == 0) n = 1;
                const size_t cs = BigT::usable(p);
                if (n > kMaxSmall && n <= cs && big_class_of(n) == BigT::cls(p)) return p;
                void* q = malloc(n);
                if (q == nullptr) return nullptr;
                std::memcpy(q, p, n < cs ? n : cs);
                free(p);
                return q;
            }
            if (on() && !Real::in_real()) {
                // nxfmcover: a newlib block (allocated before the switch, > 1 MiB, or by newlib-internal code) used to
                // stay with newlib through every realloc (newlib's realloc gets newlib memory). Move it into the
                // front when the new size is one the front serves; one copy, one newlib free.
                if (n == 0) n = 1;
                if (n <= kMaxSmall || (n <= kMaxBig && big.on())) {
                    const size_t old = Real::usable(p);
                    void* q = malloc(n);
                    if (q == nullptr) return nullptr;  // p stays valid
                    std::memcpy(q, p, n < old ? n : old);
                    Real::free(p);
                    note(kWhyMigrated);
                    return q;
                }
                note_large(kWhyRealloc);
            }
            return Real::realloc(p, n);
        }
        if (n == 0) n = 1;
        const size_t cs = HeapT::usable(p);
        if (n <= cs && class_of(n) == class_of(cs)) return p;
        void* q = malloc(n);
        if (q == nullptr) return nullptr;
        std::memcpy(q, p, n < cs ? n : cs);
        free(p);
        return q;
    }
    void* calloc(size_t a, size_t b) {
        size_t n = 0;
        if (__builtin_mul_overflow(a, b, &n)) {
            errno = ENOMEM;
            return nullptr;
        }
        // Never the real calloc: newlib's reads the chunk header of what its inner _malloc_r returned.
        void* p = malloc(n);
        if (p != nullptr) std::memset(p, 0, n);
        return p;
    }
    void* memalign(size_t align, size_t n) {
        if (align <= 16) return malloc(n);
        if (on() && !Real::in_real()) {
            // nxfmcover: align <= 64 (C++ aligned new of alignas(64) types, e.g. Gx2State 12.8 KiB) is served: a small
            // class whose size is a multiple of align (blocks sit at chunk + 64 + k * size), or a big block (always
            // 64-aligned).
            if (align <= kMaxServedAlign && (align & (align - 1)) == 0) {
                if (n <= kMaxSmall) {
                    size_t c = class_of(n == 0 ? 1 : n);
                    while (c < kClasses && class_size(c) % align != 0) ++c;
                    if (c < kClasses) {
                        if (void* p = heap.alloc_class(slot(), c)) {
                            note(kWhyMalServed);
                            return p;
                        }
                    }
                } else if (n <= kMaxBig && big.on()) {
                    if (void* p = big.alloc(slot(), n)) {
                        note(kWhyMalServed);
                        return p;
                    }
                }
            }
            note_large(kWhyMemalign);
        }
        // newlib's _memalign_r calls the wrapped _malloc_r before it takes its lock: bracket it, or the inner block
        // is a small / big block whose header newlib then misreads (best28 6-all abort, va 0xFA57...).
        Real::enter_real();
        void* p = Real::memalign(align, n);
        Real::leave_real();
        return p;
    }
    size_t usable(void* p) {
        if (p == nullptr) return 0;
        if (heap.owns(p)) return HeapT::usable(p);
        if (big.ever() && BigT::is_big(p)) return BigT::usable(p);
        return Real::usable(p);
    }
    // Memory pressure: this thread's big cache and every central big block back to newlib. Returns bytes freed
    // from the central lists.
    uint64_t relieve() {
        if (Slot* s = t_.slot) big.flush(s);
        big.note_pressure();
        return big.trim_all();
    }
    // The fmalloc: line (heap line + " bigc=hit%/newlib_f/kb/trim/over" while the big cache was ever on); also the
    // big cache's idle trim tick. Called by one thread (the renderer).
    template <class RoleName>
    std::string format_line(uint64_t swap, LineState& ls, RoleName role_name, unsigned roles) {
        const uint64_t prev_swap = ls.swap;
        std::string out = heap.format_line(swap, ls, role_name, roles);
        {  // nxfmcover: why=size/memalign/realloc/refill/inreal mal=<memalign served> mig=<realloc moved in>, per frame
            uint64_t w[kWhyN]{};
            for (unsigned k = 0; k < kWhyN; ++k) w[k] = noslot_[k].load(std::memory_order_relaxed);
            for (size_t i = 0; i < kMaxSlots; ++i)
                for (unsigned k = 0; k < kWhyN; ++k) w[k] += heap.slot_at(i).why[k].load(std::memory_order_relaxed);
            const double fw = swap > prev_swap ? static_cast<double>(swap - prev_swap) : 1.0;
            double d[kWhyN];
            for (unsigned k = 0; k < kWhyN; ++k) {
                d[k] = static_cast<double>(w[k] - ls.wlast[k]) / fw;
                ls.wlast[k] = w[k];
            }
            char wb[160];
            std::snprintf(wb, sizeof wb, " why=sz%.1f/al%.1f/ra%.1f/rf%.1f/ir%.1f mal=%.1f mig=%.1f\n", d[kWhySize],
                          d[kWhyMemalign], d[kWhyRealloc], d[kWhyRefill], d[kWhyInReal], d[kWhyMalServed],
                          d[kWhyMigrated]);
            if (!out.empty() && out.back() == '\n') out.pop_back();
            out += wb;
        }
        if (!big.ever()) return out;
        big.tick();
        uint64_t now[3] = {big.slotless_hits(), big.slotless_misses(), 0};
        for (size_t i = 0; i < kMaxSlots; ++i) {
            const Slot& s = heap.slot_at(i);
            now[0] += s.big_hits.load(std::memory_order_relaxed);
            now[1] += s.big_miss.load(std::memory_order_relaxed);
            now[2] += s.large.load(std::memory_order_relaxed);
        }
        const double f = swap > prev_swap ? static_cast<double>(swap - prev_swap) : 1.0;
        const uint64_t h = now[0] - ls.blast[0], m = now[1] - ls.blast[1], l = now[2] - ls.blast[2];
        for (int k = 0; k < 3; ++k) ls.blast[k] = now[k];
        char buf[160];
        std::snprintf(buf, sizeof buf, " bigc=hit%.1f/newlib%.1f/kb%llu/trim%llu/over%llu/pr%llu\n",
                      h + m ? 100.0 * static_cast<double>(h) / static_cast<double>(h + m) : 0.0,
                      static_cast<double>(m + l) / f, static_cast<unsigned long long>(big.cached_bytes() >> 10),
                      static_cast<unsigned long long>(big.trimmed_blocks()), static_cast<unsigned long long>(big.over()),
                      static_cast<unsigned long long>(big.pressure_trims()));
        if (!out.empty() && out.back() == '\n') out.pop_back();
        out += buf;
        return out;
    }
    void set_role(uint8_t r) {
        if (!on()) return;
        if (Slot* s = slot()) s->role.store(r, std::memory_order_relaxed);
    }
    // The thread that owned `s` ends (libnx TLS destructor / pthread key destructor).
    void thread_exit(Slot* s) {
        if (s == t_.slot) {
            t_.slot = nullptr;
            t_.dead = 1;
        }
        if constexpr (kCached) {
            s->owner.store(0, std::memory_order_relaxed);
            if (Real::cached_on() && Real::cached_slot() == s) Real::set_cached_slot(nullptr);
        }
        big.flush(s);
        heap.release_slot(s);
    }
    Slot* current_slot_for_test() const { return t_.slot; }
    static void reset_thread_for_test() { t_ = Tls{}; }

private:
    Slot* slot() {
        if constexpr (kCached) {
            // nxmainrt: no TLS call on the hit path (Horizon: mrs + load); owner check = stale-pointer guard.
            if (Slot* s = Real::cached_slot()) {
                if (s->owner.load(std::memory_order_relaxed) == Real::thread_key()) [[likely]]
                    return s;
            }
            Slot* s = slot_tls();
            if (s != nullptr && Real::cached_on()) {
                s->owner.store(Real::thread_key(), std::memory_order_relaxed);
                Real::set_cached_slot(s);
            }
            return s;
        } else {
            return slot_tls();
        }
    }
    Slot* slot_tls() {
        if (t_.slot != nullptr) return t_.slot;
        if (t_.dead || t_.no_slot || t_.claiming) return nullptr;
        t_.claiming = 1;  // anything slot_claimed allocates goes straight to the central lists
        Slot* s = heap.claim_slot();
        if (s != nullptr) Real::slot_claimed(s);
        else t_.no_slot = 1;
        t_.slot = s;
        t_.claiming = 0;
        return s;
    }
    void note_large(Why w) {
        if (Slot* s = slot()) bump(s->large);
        note(w, false);
    }
    // claim=false: never claims a slot (safe inside newlib); a thread without one counts in the shared row.
    void note(Why w, bool claim = true) {
        Slot* s = claim ? slot() : t_.slot;
        if (s != nullptr) bump(s->why[w]);
        else noslot_[w].fetch_add(1, std::memory_order_relaxed);
    }
    std::atomic<uint64_t> noslot_[kWhyN]{};
    std::atomic<bool> on_{false};
};

}  // namespace nwii::nx::fastmalloc
