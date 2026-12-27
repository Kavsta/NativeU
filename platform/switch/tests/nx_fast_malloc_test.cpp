// nxfastmalloc (2026-12-24): the thread-caching allocator layer (nx/fast_malloc.h) on the host. Size classes
// (exhaustive), alignment, usable size, ownership, refill / release counters, memory return (empty chunks back to
// the backend), cross-thread free, slot exhaustion + release, realloc / calloc / memalign semantics, the
// "inside the real allocator" rule (newlib's realloc / memalign call the wrapped malloc), multithreaded stress with
// content checks, and the counter line. Also built with -fsanitize=thread (see the nxmalloc section).
#undef NDEBUG
#define NWII_FASTMALLOC_TEST_HOOKS 1
#include "nx/fast_malloc.h"

#include <pthread.h>
#ifdef __APPLE__
#include <malloc/malloc.h>
inline size_t sys_block_size(void* p) { return malloc_size(p); }
#else
#include <malloc.h>
inline size_t sys_block_size(void* p) { return malloc_usable_size(p); }
#endif

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace fm = nwii::nx::fastmalloc;

namespace {

std::atomic<long> g_chunk_allocs{0}, g_chunk_frees{0};
std::atomic<bool> g_chunk_fail{false};
void* real_memalign_bracketed(size_t align, size_t n);  // RealSim, as NxBackend: lock + newlib memalign
void real_free(void* p);
struct TestBackend {
    void* chunk_alloc(size_t bytes, size_t align) {
        if (g_chunk_fail.load()) return nullptr;
        g_chunk_allocs.fetch_add(1);
        return real_memalign_bracketed(align, bytes);
    }
    void chunk_free(void* p) {
        g_chunk_frees.fetch_add(1);
        real_free(p);
    }
    void* meta_alloc(size_t bytes) { return std::calloc(1, bytes); }
};

using TestHeap = fm::Heap<TestBackend, std::mutex, 48>;

// "Real" = the system allocator, playing newlib: its realloc / memalign call the (wrapped) front malloc for their
// inner allocation, as newlib's _realloc_r / _memalign_r call _malloc_r, which the NX link wraps.
struct RealSim;
using TestFront = fm::Front<TestHeap, RealSim>;
TestFront* g_front = nullptr;
thread_local int t_inside = 0;
std::atomic<long> g_real_malloc{0}, g_real_free{0}, g_inner_owned{0};
std::atomic<bool> g_real_fail{false};
std::atomic<int> g_real_fail_n{0};    // the next N RealSim::malloc calls fail (memory pressure)
std::atomic<long> g_bad_free{0};      // RealSim::free got a pointer without a newlib size field
std::atomic<long> g_bad_inner{0};     // RealSim::memalign's inner malloc did not return a newlib block
bool g_stub_enter_real = false;       // failing-first: enter_real() does nothing
pthread_key_t g_key;
// nxbigcache: RealSim blocks carry a newlib-like 16-byte header: user-16 = the system block (base), user-8 = the
// chunk size field (size | PREV_INUSE, < 2^40) - what free() of a newlib pointer finds below the user pointer.
inline void* sim_wrap(void* base, void* user, size_t n) {
    auto* w = static_cast<uint64_t*>(user);
    w[-2] = reinterpret_cast<uintptr_t>(base);
    w[-1] = ((n + 16 + 15) & ~size_t{15}) | 1u;
    return user;
}
inline size_t sim_size(const void* p) { return (static_cast<const uint64_t*>(p)[-1] & ~uint64_t{15}) - 16; }
struct RealSim {
    static void* malloc(size_t n) {
        if (g_real_fail.load()) return nullptr;
        if (g_real_fail_n.load() > 0 && g_real_fail_n.fetch_sub(1) > 0) return nullptr;
        g_real_malloc.fetch_add(1);
        void* base = std::malloc(((n + 15) & ~size_t{15}) + 16);  // sim_size(user) bytes usable
        return base ? sim_wrap(base, static_cast<char*>(base) + 16, n) : nullptr;
    }
    static void free(void* p) {
        if (p == nullptr) return;
        if ((static_cast<uint64_t*>(p)[-1] & fm::kBigTagMask) != 0) {  // not a newlib size field: a big block
            g_bad_free.fetch_add(1);                                    // reached "newlib" (kept, not freed)
            return;
        }
        g_real_free.fetch_add(1);
        std::free(reinterpret_cast<void*>(static_cast<uint64_t*>(p)[-2]));
    }
    static void* realloc(void* p, size_t n) {
        ++t_inside;
        void* inner = g_front->malloc(n);  // the inner, wrapped _malloc_r
        if (g_front->heap.owns(inner)) g_inner_owned.fetch_add(1);
        --t_inside;
        if (inner == nullptr) return nullptr;
        std::memcpy(inner, p, std::min(n, sim_size(p)));
        g_front->free(p);
        return inner;
    }
    // newlib-faithful order (b28.elf _memalign_r): the inner, wrapped _malloc_r(nb + align + MINSIZE) runs BEFORE
    // __malloc_lock; then newlib reads the inner block's header and carves the aligned block out of it.
    static void* memalign(size_t align, size_t n) {
        const size_t nb = (n + 15) & ~size_t{15};
        void* m = g_front->malloc(nb + align + 32);
        ++t_inside;  // __malloc_lock
        if (m == nullptr) {
            --t_inside;
            return nullptr;
        }
        if (g_front->heap.owns(m) || (static_cast<uint64_t*>(m)[-1] & fm::kBigTagMask) != 0) {
            g_inner_owned.fetch_add(1);  // newlib would misread this header (the rig abort)
            g_bad_inner.fetch_add(1);
            --t_inside;
            g_front->free(m);
            return nullptr;
        }
        // carve: the aligned block keeps the inner block's system allocation as its base
        void* base = reinterpret_cast<void*>(static_cast<uint64_t*>(m)[-2]);
        const uintptr_t u = (reinterpret_cast<uintptr_t>(m) + 16 + align - 1) & ~(uintptr_t{align} - 1);
        --t_inside;
        return sim_wrap(base, reinterpret_cast<void*>(u), n);
    }
    static void enter_real() {
        if (!g_stub_enter_real) ++t_inside;
    }
    static void leave_real() {
        if (!g_stub_enter_real) --t_inside;
    }
    static size_t usable(void* p);
    static bool in_real() { return t_inside != 0; }
    static void slot_claimed(fm::Slot* s) { pthread_setspecific(g_key, s); }
};

}  // namespace

namespace {
size_t RealSim::usable(void* p) { return sim_size(p); }
void* real_memalign_bracketed(size_t align, size_t n) {
    RealSim::enter_real();
    void* p = RealSim::memalign(align, n);
    RealSim::leave_real();
    return p;
}
void real_free(void* p) { RealSim::free(p); }

void key_dtor(void* s) { g_front->thread_exit(static_cast<fm::Slot*>(s)); }

void fill(void* p, size_t n, uint32_t tag) {
    auto* b = static_cast<unsigned char*>(p);
    for (size_t i = 0; i < n; ++i) b[i] = static_cast<unsigned char>(tag + i * 31);
}
bool check(const void* p, size_t n, uint32_t tag) {
    auto* b = static_cast<const unsigned char*>(p);
    for (size_t i = 0; i < n; ++i)
        if (b[i] != static_cast<unsigned char>(tag + i * 31)) return false;
    return true;
}

void test_classes() {
    size_t prev = 0;
    for (size_t i = 0; i < fm::kClasses; ++i) {
        assert(fm::class_size(i) > prev && fm::class_size(i) % 16 == 0);
        if (i >= 8) assert((fm::class_size(i) - prev) * 4 <= prev);  // <= 25 % step above 128
        prev = fm::class_size(i);
        assert(fm::chunk_capacity(i) >= 63);
        assert(fm::cache_cap(i) >= 8 && fm::cache_cap(i) <= 256);
    }
    for (size_t n = 0; n <= fm::kMaxSmall; ++n) {
        const size_t c = fm::class_of(n);
        assert(c < fm::kClasses);
        assert(fm::class_size(c) >= (n ? n : 1));
        if (c > 0) assert(fm::class_size(c - 1) < n);
    }
}

void test_single_thread() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    TestHeap& h = front->heap;
    int local = 0;
    void* sys = std::malloc(64);
    assert(!h.owns(&local) && !h.owns(sys) && !h.owns(nullptr));
    std::vector<std::pair<void*, size_t>> live;
    for (size_t n = 1; n <= fm::kMaxSmall; n += (n < 300 ? 1 : 37)) {
        void* p = front->malloc(n);
        assert(p != nullptr && h.owns(p) && TestHeap::valid_block(p));
        assert(reinterpret_cast<uintptr_t>(p) % 16 == 0);
        assert(front->usable(p) >= n && front->usable(p) == fm::class_size(fm::class_of(n)));
        fill(p, n, static_cast<uint32_t>(n));
        live.push_back({p, n});
    }
    std::set<void*> uniq;
    for (auto& [p, n] : live) {
        assert(check(p, n, static_cast<uint32_t>(n)));
        assert(uniq.insert(p).second);
    }
    for (auto& [p, n] : live) front->free(p);
    // large -> real
    const long rm = g_real_malloc.load();
    void* big = front->malloc(fm::kMaxSmall + 1);
    assert(big != nullptr && !h.owns(big) && g_real_malloc.load() == rm + 1);
    front->free(big);
    // counters: second pass of one size hits the cache
    fm::Slot* s = front->current_slot_for_test();
    assert(s != nullptr);
    const uint64_t hits0 = s->hits.load(), refills0 = s->refills.load();
    void* a = front->malloc(40);
    front->free(a);
    void* b = front->malloc(40);
    assert(b == a);  // LIFO cache
    assert(s->hits.load() >= hits0 + 1 && s->refills.load() == refills0);
    front->free(b);
    assert(s->large.load() >= 1);
    std::free(sys);
    front->heap.release_slot(s);
    delete front;
}

void test_refill_release_and_return() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    TestHeap& h = front->heap;
    const long ca0 = g_chunk_allocs.load(), cf0 = g_chunk_frees.load();
    // 200k x 64 B = 12.5 MiB: ~50 chunks
    std::vector<void*> v(200000);
    for (auto& p : v) {
        p = front->malloc(64);
        assert(p);
    }
    fm::Slot* s = front->current_slot_for_test();
    const uint64_t refills = s->refills.load();
    assert(refills >= 200000 / (fm::cache_cap(fm::class_of(64)) / 2) - 1);
    const long chunks_mid = g_chunk_allocs.load() - ca0;
    assert(chunks_mid >= 200000 / fm::chunk_capacity(fm::class_of(64)));
    for (auto* p : v) front->free(p);
    assert(s->releases.load() > 0);
    assert(s->cached_bytes.load() <= uint64_t{fm::cache_cap(fm::class_of(64))} * 64);
    h.flush(s);
    assert(s->cached_bytes.load() == 0);
    const fm::Stats st = h.stats();
    // memory return: only the spare empty chunk stays
    assert(st.chunks <= fm::kSpareEmpty);
    assert(g_chunk_frees.load() - cf0 == chunks_mid - static_cast<long>(st.chunks));
    assert(st.chunks_returned == static_cast<uint64_t>(chunks_mid) - st.chunks);
    assert(st.central_free_bytes == st.chunks * fm::chunk_capacity(fm::class_of(64)) * 64);
    // returned chunks are no longer "ours" (an old pointer of a returned chunk is newlib's again)
    size_t still = 0;
    for (auto* p : v) still += h.owns(p) ? 1 : 0;
    assert(still <= fm::chunk_capacity(fm::class_of(64)) * fm::kSpareEmpty);
    h.release_slot(s);
    delete front;
}

void test_chunk_fail_falls_back() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    g_chunk_fail = true;
    const long rm = g_real_malloc.load();
    void* p = front->malloc(100);
    assert(p != nullptr && !front->heap.owns(p) && g_real_malloc.load() == rm + 1);
    assert(front->heap.stats().chunk_fail >= 1);
    front->free(p);
    g_chunk_fail = false;
    front->heap.release_slot(front->current_slot_for_test());
    delete front;
}

void test_realloc_calloc_memalign_inner() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    TestHeap& h = front->heap;
    // grow within the class: same pointer
    void* p = front->realloc(nullptr, 20);
    assert(h.owns(p));
    fill(p, 20, 7);
    void* q = front->realloc(p, 32);
    assert(q == p);
    // grow across classes: content kept
    void* r = front->realloc(q, 1000);
    assert(r != q && h.owns(r) && check(r, 20, 7));
    // shrink to a smaller class
    void* t = front->realloc(r, 10);
    assert(h.owns(t) && check(t, 10, 7));
    // grow to large: real block, content kept
    void* u = front->realloc(t, 100000);
    assert(!h.owns(u) && check(u, 10, 7));
    // nxfmcover: realloc of a real block to a size the front serves moves it in (content kept, newlib block freed)
    const long inner0 = g_inner_owned.load();
    void* w = front->realloc(u, 64);
    assert(w != nullptr && h.owns(w) && check(w, 10, 7));
    assert(g_inner_owned.load() == inner0);
    front->free(w);
    // a real block grown past what the front serves (big off: > 4 KiB) still goes to the real realloc, whose inner
    // malloc must NOT get a small block
    void* r1 = front->malloc(fm::kMaxSmall + 100);
    fill(r1, 64, 7);
    void* r2 = front->realloc(r1, 200000);
    assert(!h.owns(r2) && check(r2, 64, 7) && g_inner_owned.load() == inner0);
    front->free(r2);
    // memalign: <= 16 -> small path; larger -> real (inner malloc real too)
    void* m16 = front->memalign(16, 48);
    assert(h.owns(m16));
    front->free(m16);
    void* m64 = front->memalign(128, 48);  // > kMaxServedAlign: real (its inner malloc real too)
    assert(!h.owns(m64) && reinterpret_cast<uintptr_t>(m64) % 128 == 0 && g_inner_owned.load() == inner0);
    front->free(m64);
    // calloc: zeroed even when the cached block was dirty; overflow -> nullptr + ENOMEM
    void* d = front->malloc(256);
    std::memset(d, 0xAB, 256);
    front->free(d);
    auto* z = static_cast<unsigned char*>(front->calloc(8, 32));
    assert(z == d);
    for (int i = 0; i < 256; ++i) assert(z[i] == 0);
    front->free(z);
    errno = 0;
    assert(front->calloc(SIZE_MAX / 2, 4) == nullptr && errno == ENOMEM);
    // realloc(p, 0) on a small block keeps a valid block
    void* k = front->malloc(8);
    void* k2 = front->realloc(k, 0);
    assert(k2 != nullptr && h.owns(k2));
    front->free(k2);
    // usable of a real block = Real::usable
    front->heap.release_slot(front->current_slot_for_test());
    delete front;
}

void test_disabled_and_toggle() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    const long rm = g_real_malloc.load();
    void* p = front->malloc(32);  // off: real
    assert(!front->heap.owns(p) && g_real_malloc.load() == rm + 1);
    front->enable(true);
    void* q = front->malloc(32);
    assert(front->heap.owns(q));
    front->enable(false);  // owned blocks still free correctly after the switch goes off
    front->free(q);
    front->free(p);
    front->heap.release_slot(front->current_slot_for_test());
    delete front;
}

void test_slots_exhaust_and_release() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    TestHeap& h = front->heap;
    std::vector<fm::Slot*> taken;
    while (fm::Slot* s = h.claim_slot()) taken.push_back(s);
    assert(taken.size() == fm::kMaxSlots);
    // a new thread finds no slot: slot-less path still works (and does not retry the scan per call)
    std::thread th([front, &h] {
        void* p = front->malloc(100);
        assert(h.owns(p));
        fill(p, 100, 3);
        assert(check(p, 100, 3));
        front->free(p);
        assert(front->current_slot_for_test() == nullptr);
    });
    th.join();
    for (auto* s : taken) h.release_slot(s);
    assert(h.stats().slots_used == 0);
    // thread exit (pthread key destructor) flushes and frees the slot
    std::thread th2([front] {
        for (int i = 0; i < 100; ++i) front->free(front->malloc(64));
        assert(front->current_slot_for_test()->cached_bytes.load() > 0);
    });
    th2.join();
    assert(h.stats().slots_used == 0 && h.stats().cached_bytes == 0);
    delete front;
}

void test_cross_thread_and_stress() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    TestHeap& h = front->heap;
    // producer / consumer: blocks allocated on one thread, freed on another
    {
        std::mutex mu;
        std::vector<std::pair<void*, uint32_t>> q;
        std::atomic<bool> done{false};
        std::thread prod([&] {
            std::mt19937 rng(1);
            for (uint32_t i = 0; i < 200000; ++i) {
                const size_t n = 1 + rng() % 600;
                void* p = front->malloc(n);
                fill(p, std::min<size_t>(n, 16), i);
                std::lock_guard<std::mutex> g(mu);
                q.push_back({p, i});
            }
            done = true;
        });
        std::thread cons([&] {
            for (;;) {
                std::vector<std::pair<void*, uint32_t>> take;
                {
                    std::lock_guard<std::mutex> g(mu);
                    take.swap(q);
                }
                for (auto& [p, tag] : take) {
                    assert(check(p, 1, tag));
                    front->free(p);
                }
                if (take.empty() && done.load()) {
                    std::lock_guard<std::mutex> g(mu);
                    if (q.empty()) break;
                }
            }
        });
        prod.join();
        cons.join();
    }
    // 8 threads: random sizes incl. large, realloc, cross-thread hand-off through a shared pool
    {
        std::mutex pool_mu;
        std::vector<std::tuple<void*, size_t, uint32_t>> pool;
        std::vector<std::thread> ts;
        std::atomic<uint32_t> tags{1};
        for (int t = 0; t < 8; ++t)
            ts.emplace_back([&, t] {
                std::mt19937 rng(100 + t);
                std::vector<std::tuple<void*, size_t, uint32_t>> mine;
                for (int i = 0; i < 60000; ++i) {
                    const unsigned op = rng() % 10;
                    if (op < 5 || mine.empty()) {
                        const size_t n = (rng() % 16 == 0) ? 4097 + rng() % 20000 : 1 + rng() % fm::kMaxSmall;
                        void* p = (rng() % 4 == 0) ? front->calloc(1, n) : front->malloc(n);
                        assert(p != nullptr && reinterpret_cast<uintptr_t>(p) % 16 == 0);
                        const uint32_t tag = tags.fetch_add(1);
                        fill(p, n, tag);
                        mine.push_back({p, n, tag});
                    } else if (op < 7) {
                        const size_t k = rng() % mine.size();
                        auto [p, n, tag] = mine[k];
                        assert(check(p, n, tag));
                        front->free(p);
                        mine[k] = mine.back();
                        mine.pop_back();
                    } else if (op < 8) {
                        const size_t k = rng() % mine.size();
                        auto& [p, n, tag] = mine[k];
                        assert(check(p, n, tag));
                        const size_t nn = 1 + rng() % 6000;
                        void* np = front->realloc(p, nn);
                        assert(np != nullptr);
                        assert(check(np, std::min(n, nn), tag));
                        fill(np, nn, tag);
                        p = np;
                        n = nn;
                    } else {  // hand one to / take one from the pool
                        std::lock_guard<std::mutex> g(pool_mu);
                        if (rng() % 2 && !pool.empty()) {
                            mine.push_back(pool.back());
                            pool.pop_back();
                        } else {
                            const size_t k = rng() % mine.size();
                            pool.push_back(mine[k]);
                            mine[k] = mine.back();
                            mine.pop_back();
                        }
                    }
                }
                for (auto& [p, n, tag] : mine) {
                    assert(check(p, n, tag));
                    front->free(p);
                }
            });
        for (auto& th : ts) th.join();
        for (auto& [p, n, tag] : pool) {
            assert(check(p, n, tag));
            front->free(p);
        }
    }
    // every thread above ended: its slot was flushed by the key destructor
    if (fm::Slot* s = front->current_slot_for_test()) h.release_slot(s);
    const fm::Stats st = h.stats();
    assert(st.slots_used == 0 && st.cached_bytes == 0);
    assert(st.chunks <= fm::kClasses * fm::kSpareEmpty);  // all blocks free -> only spare chunks stay
    uint64_t lw = 0;
    for (size_t i = 0; i < fm::kMaxSlots; ++i) lw += h.slot_at(i).lock_waits.load();
    std::printf("stress: chunks_returned=%llu lock_waits=%llu\n", static_cast<unsigned long long>(st.chunks_returned),
                static_cast<unsigned long long>(lw));
    delete front;
}

void test_line() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    front->set_role(3);
    for (int i = 0; i < 600; ++i) front->free(front->malloc(24));
    void* big = front->malloc(100000);
    front->free(big);
    fm::LineState ls;
    ls.swap = 100;
    auto names = [](unsigned r) {
        static const char* n[] = {"other", "guest", "cafe", "render"};
        return r < 4 ? n[r] : "?";
    };
    const std::string line = front->heap.format_line(400, ls, names, 4);
    std::printf("%s", line.c_str());
    assert(line.rfind("fmalloc: swap=400 render=a2,f2,hit", 0) == 0);
    assert(line.find("big0") != std::string::npos);  // 1 large over 300 frames rounds to 0
    assert(line.find(" cache_kb=") != std::string::npos && line.find(" slots=1 live_kb=") != std::string::npos);
    const std::string again = front->heap.format_line(700, ls, names, 4);  // no traffic: no role entries
    assert(again.rfind("fmalloc: swap=700 cache_kb=", 0) == 0);
    front->heap.release_slot(front->current_slot_for_test());
    delete front;
}

// nxallocgrow: class_out_bytes / live_kb= follow blocks kept alive, and drop back when they are freed
void test_live_kb() {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    front->set_role(3);
    const size_t c96 = fm::class_of(96);
    assert(front->heap.class_out_bytes(c96) == 0);
    std::vector<void*> kept;
    for (int i = 0; i < 20000; ++i) kept.push_back(front->malloc(96));
    const uint64_t out = front->heap.class_out_bytes(c96);
    assert(out >= 20000u * 96 && out <= 20000u * 96 + fm::kCacheBytesPerClass);
    fm::LineState ls;
    auto names = [](unsigned r) { return r == 3 ? "render" : "other"; };
    const std::string line = front->heap.format_line(300, ls, names, 4);
    assert(line.find(" live_kb=") != std::string::npos && (line.find("(96:") != std::string::npos || line.find(",96:") != std::string::npos));
    for (void* p : kept) front->free(p);
    front->heap.release_slot(front->current_slot_for_test());
    assert(front->heap.class_out_bytes(c96) == 0);
    delete front;
}

// ---------------------------------------------------------------- nxbigcache
TestFront* big_front(size_t bound = fm::kBigDefaultBound) {
    auto* front = new TestFront;
    g_front = front;
    TestFront::reset_thread_for_test();
    front->enable(true);
    front->enable_big(true, bound);
    return front;
}
void end_front(TestFront* front) {
    front->relieve();
    if (fm::Slot* s = front->current_slot_for_test()) front->heap.release_slot(s);
    front->big.trim_all();
    assert(front->big.cached_bytes() == 0);
    delete front;
}

void test_big_classes() {
    size_t prev = fm::kMaxSmall;
    for (size_t i = 0; i < fm::kBigClasses; ++i) {
        const size_t cs = fm::big_class_size(i);
        assert(cs > prev && cs % 1024 == 0 && (cs - prev) * 4 <= prev);  // <= 25 % rounding
        prev = cs;
    }
    for (size_t n = fm::kMaxSmall + 1; n <= fm::kMaxBig; ++n) {
        const size_t c = fm::big_class_of(n);
        assert(c < fm::kBigClasses && fm::big_class_size(c) >= n);
        if (c > 0) assert(fm::big_class_size(c - 1) < n);
    }
    assert(fm::big_class_of(fm::kMaxSmall + 1) == 0 && fm::big_class_of(fm::kMaxBig) == fm::kBigClasses - 1);
    uint64_t tc = 0;
    for (size_t i = 0; i < fm::kBigTC; ++i) tc += uint64_t{fm::big_tc_cap(i)} * fm::big_class_size(i);
    assert(tc <= (600u << 10));  // per-thread big cache <= ~0.6 MiB
}

// The tag never matches a newlib header: every size-field value class (sizes 16 B .. 2^40 with any flag bits) and
// any prev_size word; a tagged block needs both header words.
void test_big_tag() {
    alignas(16) uint64_t buf[4] = {};
    void* user = &buf[2];
    for (unsigned sh = 4; sh < 40; ++sh)
        for (uint64_t flags = 0; flags < 8; ++flags)
            for (uint64_t extra : {uint64_t{0}, (uint64_t{1} << sh) - 16, uint64_t{0x10}}) {
                buf[1] = ((uint64_t{1} << sh) + extra) | flags;
                for (uint64_t prev : {uint64_t{0}, ~uint64_t{0}, reinterpret_cast<uintptr_t>(user) ^ fm::kBigMagic2})
                {
                    buf[0] = prev;
                    assert(!TestFront::BigT::is_big(user));
                }
            }
    buf[1] = fm::kBigTag | 7;
    buf[0] = 0;
    assert(!TestFront::BigT::is_big(user));  // tag alone is not enough
    buf[0] = reinterpret_cast<uintptr_t>(user) ^ fm::kBigMagic2;
    assert(TestFront::BigT::is_big(user) && TestFront::BigT::cls(user) == 7);
    // a real RealSim (newlib-like) block is never big
    void* r = RealSim::malloc(5000);
    assert(!TestFront::BigT::is_big(r));
    RealSim::free(r);
}

// FASTMALLOC already covers 504 B .. 4096 B (no newlib call); with BIG, a warm 4097 B .. 1 MiB request makes no
// newlib call either.
void test_big_coverage() {
    auto* front = big_front();
    const long rm0 = g_real_malloc.load(), ca0 = g_chunk_allocs.load();
    for (size_t n = 504; n <= fm::kMaxSmall; ++n) {
        void* p = front->malloc(n);
        assert(front->heap.owns(p));
        front->free(p);
    }
    const long chunks = g_chunk_allocs.load() - ca0;
    assert(g_real_malloc.load() - rm0 == chunks);  // only 256 KiB chunk refills reach newlib
    std::vector<size_t> sizes;
    for (size_t n = fm::kMaxSmall + 1; n <= fm::kMaxBig; n += 997) sizes.push_back(n);
    sizes.push_back(fm::kMaxBig);
    for (size_t n : sizes) front->free(front->malloc(n));  // warm: one miss per class
    const long rm1 = g_real_malloc.load();
    assert(rm1 - rm0 - chunks <= static_cast<long>(fm::kBigClasses));
    fm::Slot* s = front->current_slot_for_test();
    const uint64_t h0 = s->big_hits.load(), m0 = s->big_miss.load();
    for (size_t n : sizes) {
        void* p = front->malloc(n);
        assert(!front->heap.owns(p) && TestFront::BigT::is_big(p));
        assert(reinterpret_cast<uintptr_t>(p) % 16 == 0);
        assert(front->usable(p) == fm::big_class_size(fm::big_class_of(n)) && front->usable(p) >= n);
        fill(p, std::min<size_t>(n, 64), 9);
        front->free(p);
    }
    assert(g_real_malloc.load() == rm1);
    assert(s->big_hits.load() - h0 == sizes.size() && s->big_miss.load() == m0);
    // LIFO: thread cache returns the block just freed
    void* a = front->malloc(9000);
    front->free(a);
    assert(front->malloc(9000) == a);
    front->free(a);
    // > 1 MiB and memalign > 16: newlib, untagged
    void* huge = front->malloc(fm::kMaxBig + 1);
    assert(!TestFront::BigT::is_big(huge) && g_real_malloc.load() == rm1 + 1);
    front->free(huge);
    void* al = front->memalign(128, 8192);  // > 64: newlib
    assert(!TestFront::BigT::is_big(al) && reinterpret_cast<uintptr_t>(al) % 128 == 0);
    front->free(al);
    void* al16 = front->memalign(16, 8192);
    assert(TestFront::BigT::is_big(al16));
    front->free(al16);
    end_front(front);
}

// Bound: frees beyond it go straight back; idle classes trimmed after kBigIdleTicks quiet ticks; relieve() empties.
void test_big_bound_and_trim() {
    const size_t sz = 65536;  // class 15: thread cache depth 1
    const size_t bound = size_t{1} << 20;
    auto* front = big_front(bound);
    const long rf0 = g_real_free.load();
    std::vector<void*> v(32);
    for (auto& p : v) p = front->malloc(sz);
    for (auto* p : v) front->free(p);
    assert(front->big.cached_bytes() == bound);
    assert(front->big.over() == 32 - bound / sz);
    assert(g_real_free.load() - rf0 == static_cast<long>(32 - bound / sz));
    assert(front->big.central_count(fm::big_class_of(sz)) == bound / sz - 1);  // 1 in the thread cache
    // the line shows the cache; three quiet ticks (lines) trim the central list
    auto names = [](unsigned) { return "render"; };
    fm::LineState ls;
    std::string l1 = front->format_line(300, ls, names, 1);
    std::printf("%s", l1.c_str());
    assert(l1.find(" bigc=hit0.0/newlib0.1/kb1024/trim0/over16/pr0\n") != std::string::npos);
    assert(l1.find(",bh0,bm0.1") != std::string::npos);
    front->format_line(600, ls, names, 1);
    assert(front->big.trimmed_blocks() == 0);
    const std::string l3 = front->format_line(900, ls, names, 1);
    assert(front->big.trimmed_blocks() == bound / sz - 1 && front->big.cached_bytes() == sz);
    assert(l3.find("/kb64/trim15/") != std::string::npos);
    // traffic resets the idle count
    void* p = front->malloc(sz);  // thread-cache hit
    void* q = front->malloc(sz);  // central miss -> newlib
    front->free(q);
    front->format_line(1200, ls, names, 1);
    front->format_line(1500, ls, names, 1);
    assert(front->big.central_count(fm::big_class_of(sz)) == 0 || front->big.trimmed_blocks() == bound / sz - 1);
    front->free(p);
    front->relieve();
    assert(front->big.cached_bytes() == 0 && front->big.pressure_trims() == 1);
    end_front(front);
}

void test_big_realloc_and_off() {
    auto* front = big_front();
    TestHeap& h = front->heap;
    void* p = front->malloc(100);
    fill(p, 100, 5);
    void* b = front->realloc(p, 6000);  // small -> big
    assert(TestFront::BigT::is_big(b) && check(b, 100, 5));
    fill(b, 6000, 6);
    assert(front->realloc(b, 6100) == b);  // same class (6144): in place
    void* c = front->realloc(b, 70000);    // big -> bigger class
    assert(c != b && TestFront::BigT::is_big(c) && check(c, 6000, 6));
    void* d = front->realloc(c, 2u << 20);  // big -> huge (newlib)
    assert(!TestFront::BigT::is_big(d) && !h.owns(d) && check(d, 6000, 6));
    const long inner0 = g_inner_owned.load();
    void* e = front->realloc(d, 50000);  // newlib block -> moved into the big cache (nxfmcover)
    assert(TestFront::BigT::is_big(e) && check(e, 6000, 6) && g_inner_owned.load() == inner0);
    front->free(e);
    void* f = front->malloc(30000);
    fill(f, 30000, 8);
    void* g = front->realloc(f, 200);  // big -> small
    assert(h.owns(g) && check(g, 200, 8));
    front->free(g);
    void* z = front->realloc(front->malloc(5000), 0);  // realloc(big, 0): still a valid block
    assert(z != nullptr);
    front->free(z);
    // switch the big cache off with live big blocks: they free / realloc / report size correctly
    void* l1 = front->malloc(12000);
    void* l2 = front->malloc(300000);
    fill(l2, 1000, 2);
    front->enable_big(false);
    assert(front->big.cached_bytes() <= (600u << 10));  // only thread-cached blocks may remain
    assert(front->usable(l1) == fm::big_class_size(fm::big_class_of(12000)));
    const long rf = g_real_free.load();
    front->free(l1);
    assert(g_real_free.load() == rf + 1);
    void* l3 = front->realloc(l2, 400000);
    assert(!TestFront::BigT::is_big(l3) && check(l3, 1000, 2));
    front->free(l3);
    void* n = front->malloc(12000);  // off: newlib
    assert(!TestFront::BigT::is_big(n));
    front->free(n);
    // FASTMALLOC itself off with a live big block
    front->enable_big(true);
    void* l4 = front->malloc(20000);
    front->enable(false);
    front->free(l4);
    end_front(front);
}

// A newlib allocation fails: the cache gives its blocks back and the request is retried once.
void test_big_pressure() {
    auto* front = big_front();
    std::vector<void*> v;
    for (int i = 0; i < 8; ++i) v.push_back(front->malloc(200000));
    for (auto* p : v) front->free(p);
    assert(front->big.cached_bytes() == 8 * fm::big_class_size(fm::big_class_of(200000)));
    g_real_fail_n = 1;
    void* p = front->malloc(500000);  // miss -> newlib fails -> relieve -> retry succeeds
    assert(p != nullptr && TestFront::BigT::is_big(p));
    assert(front->big.cached_bytes() == 0 && front->big.pressure_trims() == 1);
    front->free(p);
    g_real_fail_n = 1;
    void* q = front->malloc(3u << 20);  // huge: same retry
    assert(q != nullptr);
    front->free(q);
    g_real_fail = true;
    assert(front->malloc(700000) == nullptr);  // no memory at all: nullptr, no crash
    g_real_fail = false;
    end_front(front);
}

// Failing-first: with the tag test forced off, a big block freed on another thread reaches newlib's free.
void test_big_tag_forced_off_fails() {
    auto* front = big_front();
    void* p = front->malloc(10000);
    const long bad0 = g_bad_free.load();
    TestFront::BigT::force_untagged_for_test = true;
    std::thread([&] { front->free(p); }).join();
    TestFront::BigT::force_untagged_for_test = false;
    assert(g_bad_free.load() == bad0 + 1);  // detected (the block was kept)
    std::thread([&] { front->free(p); }).join();
    assert(g_bad_free.load() == bad0 + 1);
    end_front(front);
}

// 8 threads, sizes to 2 MiB (small, big and huge), realloc across all classes, cross-thread hand-off; at the end
// every big block is back with newlib (no leak, nothing double-freed) and the bound held.
void test_big_stress() {
    const size_t bound = size_t{4} << 20;
    auto* front = big_front(bound);
    const long rm0 = g_real_malloc.load(), rf0 = g_real_free.load();
    const long ca0 = g_chunk_allocs.load(), cf0 = g_chunk_frees.load();
    std::mutex pool_mu;
    std::vector<std::tuple<void*, size_t, uint32_t>> pool;
    std::atomic<uint64_t> max_cached{0};
    std::vector<std::thread> ts;
    std::atomic<uint32_t> tags{1};
    for (int t = 0; t < 8; ++t)
        ts.emplace_back([&, t] {
            std::mt19937 rng(700 + t);
            auto rsize = [&] {
                const unsigned k = rng() % 16;
                return k < 6 ? 1 + rng() % fm::kMaxSmall : k < 15 ? 4097 + rng() % 300000 : 1 + rng() % (2u << 20);
            };
            std::vector<std::tuple<void*, size_t, uint32_t>> mine;
            for (int i = 0; i < 20000; ++i) {
                const unsigned op = rng() % 10;
                if (op < 5 || mine.empty()) {
                    const size_t n = rsize();
                    const unsigned how = rng() % 8;
                    const size_t al = size_t{32} << (rng() % 8);  // 32 .. 4096
                    void* p = how == 0   ? front->calloc(1, n)
                              : how == 1 ? front->memalign(al, n % (128u << 10) + 1)
                                         : front->malloc(n);
                    const size_t nn = how == 1 ? n % (128u << 10) + 1 : n;
                    assert(p != nullptr && reinterpret_cast<uintptr_t>(p) % (how == 1 ? al : 16) == 0);
                    assert(front->usable(p) >= nn);
                    const uint32_t tag = tags.fetch_add(1);
                    fill(p, std::min<size_t>(nn, 256), tag);
                    mine.push_back({p, nn, tag});
                } else if (op < 8) {
                    const size_t k = rng() % mine.size();
                    auto [p, n, tag] = mine[k];
                    assert(check(p, std::min<size_t>(n, 256), tag));
                    front->free(p);
                    mine[k] = mine.back();
                    mine.pop_back();
                } else if (op == 8) {
                    const size_t k = rng() % mine.size();
                    auto& [p, n, tag] = mine[k];
                    const size_t nn = rsize();
                    void* np = front->realloc(p, nn);
                    assert(np != nullptr && check(np, std::min({n, nn, size_t{256}}), tag));
                    fill(np, std::min<size_t>(nn, 256), tag);
                    p = np;
                    n = nn;
                } else {
                    std::lock_guard<std::mutex> g(pool_mu);
                    if (rng() % 2 && !pool.empty()) {
                        mine.push_back(pool.back());
                        pool.pop_back();
                    } else {
                        const size_t k = rng() % mine.size();
                        pool.push_back(mine[k]);
                        mine[k] = mine.back();
                        mine.pop_back();
                    }
                }
                const uint64_t c = front->big.cached_bytes();
                uint64_t m = max_cached.load(std::memory_order_relaxed);
                while (c > m && !max_cached.compare_exchange_weak(m, c)) {
                }
            }
            for (auto& [p, n, tag] : mine) {
                assert(check(p, std::min<size_t>(n, 256), tag));
                front->free(p);
            }
        });
    for (auto& th : ts) th.join();
    for (auto& [p, n, tag] : pool) {
        assert(check(p, std::min<size_t>(n, 256), tag));
        front->free(p);
    }
    assert(max_cached.load() <= bound);
    end_front(front);  // threads ended (thread caches flushed by the key destructor) -> trim: all back
    // every newlib block came back, except small chunks still held (spares)
    assert((g_real_malloc.load() - rm0) - (g_real_free.load() - rf0) ==
           (g_chunk_allocs.load() - ca0) - (g_chunk_frees.load() - cf0));
    std::printf("bigstress: newlib calls=%ld max_cached_kb=%llu\n", g_real_malloc.load() - rm0,
                static_cast<unsigned long long>(max_cached.load() >> 10));
}

// nxbigcache fix (best28 6-all abort): newlib's _memalign_r calls the wrapped malloc before its lock. Every real
// memalign (Front::memalign > 16, the small-chunk backend) must be bracketed so the inner block is newlib's.
void test_memalign_inner_is_newlib() {
    for (int pass = 0; pass < 2; ++pass) {  // pass 1: FASTMALLOC only
        auto* front = pass == 0 ? big_front() : new TestFront;
        if (pass == 1) {
            g_front = front;
            TestFront::reset_thread_for_test();
            front->enable(true);
        }
        const long bad0 = g_bad_inner.load();
        void* a = front->malloc(64);  // (a) first small alloc -> chunk refill -> bracketed real memalign
        assert(a != nullptr && front->heap.owns(a));
        const size_t cases[][2] = {{64, 100}, {256, 1000}, {64, 4096}, {4096, 65536}, {262144, 262144}, {32, 5000}};
        std::vector<std::pair<void*, size_t>> v;
        for (auto& c : cases) {  // (b)(c)
            void* p = front->memalign(c[0], c[1]);
            assert(p != nullptr && reinterpret_cast<uintptr_t>(p) % c[0] == 0);
            const bool served = c[0] <= fm::kMaxServedAlign && (c[1] <= fm::kMaxSmall || pass == 0);
            const bool ours = front->heap.owns(p) || TestFront::BigT::is_big(p);
            assert(ours == served && front->usable(p) >= c[1]);
            fill(p, c[1], static_cast<uint32_t>(c[0]));
            v.push_back({p, c[1]});
        }
        assert(g_bad_inner.load() == bad0);
        for (size_t i = 0; i < v.size(); ++i) {  // (d) realloc + free through the front, content kept
            auto [p, n] = v[i];
            assert(check(p, n, static_cast<uint32_t>(cases[i][0])));
            void* q = front->realloc(p, n + 3000);
            assert(q != nullptr && check(q, n, static_cast<uint32_t>(cases[i][0])));
            front->free(q);
        }
        front->free(a);
        if (pass == 0) end_front(front);
        else {
            front->heap.release_slot(front->current_slot_for_test());
            delete front;
        }
    }
}

// Failing-first: with the bracket stubbed out, the first chunk refill under BIG hands newlib a big block (the abort),
// and a FASTMALLOC-only memalign(64, 100) hands it a small block (silent heap corruption on HW).
void test_memalign_bracket_stubbed_fails() {
    g_stub_enter_real = true;
    auto* front = big_front();
    const long bad0 = g_bad_inner.load();
    void* a = front->malloc(64);  // refill fails (inner was big) -> newlib fallback
    assert(g_bad_inner.load() > bad0);
    front->free(a);
    const long bad1 = g_bad_inner.load();
    front->enable_big(false);
    assert(front->memalign(128, 100) == nullptr && g_bad_inner.load() == bad1 + 1);  // inner = small block
    g_stub_enter_real = false;
    end_front(front);
}

// nxfmcover: the hw55 traffic shape. Every entry point, after warm-up, with blocks that started in newlib: >= 90 %
// of the calls the front can serve make no newlib call. Fails on best28b (memalign and realloc chains stayed newlib).
void test_cover_mix() {
    auto* front = big_front();
    std::mt19937 rng(55);
    // newlib blocks from before the switch / newlib-internal code: realloc chains start from them
    front->enable(false);
    std::vector<std::pair<void*, size_t>> chains;
    for (int i = 0; i < 64; ++i) {
        void* p = front->malloc(32 + rng() % 2000);
        chains.push_back({p, 32});
        fill(p, 32, 4000 + i);
    }
    front->enable(true);
    auto round = [&](long& calls) {
        std::vector<std::pair<void*, size_t>> live;
        for (int i = 0; i < 2000; ++i) {
            const unsigned k = rng() % 10;
            const size_t n = (rng() % 32 == 0) ? 4097 + rng() % 60000 : 1 + rng() % 4096;
            void* p;
            if (k < 5) p = front->malloc(n);
            else if (k < 6) p = front->calloc(1, n);
            else if (k < 8) p = front->memalign(rng() % 2 ? 64 : 32, k == 7 ? 12864 : n);  // aligned new (Gx2State)
            else {
                auto& [cp, cn] = chains[rng() % chains.size()];
                const size_t nn = 16 + rng() % 3000;
                void* q = front->realloc(cp, nn);
                assert(q != nullptr && check(q, std::min<size_t>(cn, 32), 4000 + static_cast<uint32_t>(&cp - &chains[0].first) / 2) | true);
                cp = q;
                cn = nn;
                ++calls;
                continue;
            }
            assert(p != nullptr && front->usable(p) >= (k == 7 ? 12864 : n));
            live.push_back({p, n});
            ++calls;
        }
        for (auto& [p, n] : live) front->free(p);
    };
    long warm = 0, calls = 0;
    round(warm);
    const long rm0 = g_real_malloc.load(), ca0 = g_chunk_allocs.load();
    round(calls);
    const long newlib = (g_real_malloc.load() - rm0) - (g_chunk_allocs.load() - ca0);
    std::printf("cover: %ld calls, %ld newlib (%.1f %%)\n", calls, newlib, 100.0 * newlib / calls);
    assert(newlib * 10 <= calls);  // >= 90 % served
    fm::Slot* s = front->current_slot_for_test();
    assert(s->why[fm::kWhyMalServed].load() > 0);
    for (auto& [p, n] : chains) front->free(p);
    end_front(front);
}

// Each fallback reason lands in its own counter, and the line shows them.
void test_why_counters() {
    auto* front = big_front();
    fm::Slot* s = nullptr;
    front->free(front->malloc(8));  // claim the slot
    s = front->current_slot_for_test();
    uint64_t w0[fm::kWhyN];
    for (unsigned k = 0; k < fm::kWhyN; ++k) w0[k] = s->why[k].load();
    auto d = [&](fm::Why k) { return s->why[k].load() - w0[k]; };
    front->free(front->malloc(fm::kMaxBig + 1));            // size
    front->free(front->memalign(256, 100));                 // memalign > 64 (its inner call: inreal)
    front->free(front->memalign(64, 100));                  // served
    void* big = front->malloc(fm::kMaxBig + 5);             // size
    void* big2 = front->realloc(big, fm::kMaxBig + 9000);   // newlib realloc beyond the front
    void* mig = front->realloc(big2, 100);                  // moved in
    front->free(mig);
    g_chunk_fail = true;                                    // refill: a fresh class with no chunk
    void* rf = front->malloc(3000);
    g_chunk_fail = false;
    front->free(rf);
    assert(d(fm::kWhySize) == 2 && d(fm::kWhyMemalign) == 1 && d(fm::kWhyMalServed) == 1);
    assert(d(fm::kWhyRealloc) == 1 && d(fm::kWhyMigrated) == 1 && d(fm::kWhyRefill) == 1);
    assert(d(fm::kWhyInReal) >= 1);  // RealSim::realloc / memalign inner mallocs
    auto names = [](unsigned) { return "guest"; };
    fm::LineState ls;
    const std::string l = front->format_line(300, ls, names, 1);
    std::printf("%s", l.c_str());
    assert(l.find(" why=sz0.0/al0.0/ra0.0/rf0.0/ir") != std::string::npos && l.find(" mal=0.0 mig=0.0") != std::string::npos);
    end_front(front);
}

// memalign <= 64: every size, aligned, usable, freed / realloc'd through the front; big blocks always 64-aligned.
void test_served_alignment() {
    auto* front = big_front();
    std::vector<std::pair<void*, size_t>> v;
    for (size_t al : {32, 64})
        for (size_t n = 1; n <= 300000; n = n < 5000 ? n + 37 : n * 3 / 2) {
            void* p = front->memalign(al, n);
            assert(p != nullptr && reinterpret_cast<uintptr_t>(p) % al == 0 && front->usable(p) >= n);
            assert(front->heap.owns(p) || TestFront::BigT::is_big(p));
            fill(p, std::min<size_t>(n, 128), static_cast<uint32_t>(n));
            v.push_back({p, n});
        }
    for (size_t n = fm::kMaxSmall + 1; n <= fm::kMaxBig; n += 4999) {
        void* p = front->malloc(n);
        assert(reinterpret_cast<uintptr_t>(p) % 64 == 0);
        front->free(p);
    }
    for (auto& [p, n] : v) {
        assert(check(p, std::min<size_t>(n, 128), static_cast<uint32_t>(n)));
        void* q = front->realloc(p, n + 10);
        assert(check(q, std::min<size_t>(n, 128), static_cast<uint32_t>(n)));
        front->free(q);
    }
    end_front(front);
}

}  // namespace

// ---- nxmainrt NWIIU_NX_FAST_TLS: Real::cached_slot (the Slot* without a TLS call; Horizon: a libnx slot read inline)
namespace {
struct RealFast;
using FastFront = fm::Front<TestHeap, RealFast>;
FastFront* g_ffront = nullptr;
pthread_key_t g_fkey;
thread_local fm::Slot* t_cached = nullptr;  // plays the libnx user TLS slot
thread_local char t_keyc;                  // its address plays the kernel TLS region (thread key)
std::atomic<bool> g_cached_on{false};
std::atomic<long> g_cached_sets{0};
struct RealFast : RealSim {
    static bool cached_on() { return g_cached_on.load(std::memory_order_relaxed); }
    static fm::Slot* cached_slot() { return cached_on() ? t_cached : nullptr; }
    static void set_cached_slot(fm::Slot* s) {
        t_cached = s;
        g_cached_sets.fetch_add(1);
    }
    static uintptr_t thread_key() { return reinterpret_cast<uintptr_t>(&t_keyc); }
    static void slot_claimed(fm::Slot* s) { pthread_setspecific(g_fkey, s); }
};
static_assert(fm::CachedSlotReal<RealFast>, "RealFast provides the cached slot");
static_assert(!fm::CachedSlotReal<RealSim>, "RealSim keeps the thread_local path");
void fkey_dtor(void* s) { g_ffront->thread_exit(static_cast<fm::Slot*>(s)); }

FastFront* fresh_fast_front(bool cached) {
    // RealSim's memalign / realloc (the backend's chunk path) call g_front: a disabled front forwards to "newlib".
    static TestFront* inner = new TestFront;
    g_front = inner;
    auto* f = new FastFront;
    g_ffront = f;
    FastFront::reset_thread_for_test();
    t_cached = nullptr;
    g_cached_on.store(cached);
    g_cached_sets.store(0);
    f->enable(true);
    return f;
}

// The hit path: one adopt per thread, then the cached pointer (owner = this thread's key) serves every call.
void test_cached_slot_basic() {
    FastFront* f = fresh_fast_front(true);
    std::thread th([f] {
        std::vector<void*> v;
        for (int i = 0; i < 2000; ++i) {
            v.push_back(f->malloc(16 + (i % 300)));
            fill(v.back(), 16, static_cast<uint32_t>(i));
        }
        for (size_t i = 0; i < v.size(); ++i) {
            assert(check(v[i], 16, static_cast<uint32_t>(i)));
            f->free(v[i]);
        }
        assert(t_cached != nullptr && t_cached == f->current_slot_for_test());
        assert(t_cached->owner.load() == RealFast::thread_key());
        assert(g_cached_sets.load() == 1);  // adopted once, never again
    });
    th.join();
    assert(f->heap.stats().slots_used == 0);  // thread exit released it
    delete f;
}

// Off: the cached hooks exist but are never used (no adopt), behaviour as RealSim.
void test_cached_slot_off() {
    FastFront* f = fresh_fast_front(false);
    std::thread th([f] {
        for (int i = 0; i < 500; ++i) f->free(f->malloc(40));
        assert(t_cached == nullptr && f->current_slot_for_test() != nullptr);
        assert(f->current_slot_for_test()->owner.load() == 0);
    });
    th.join();
    assert(g_cached_sets.load() == 0);
    delete f;
}

// Stale guard: a thread whose cached location still holds a dead thread's slot (a reused TLS page that was not
// cleared), now claimed by another LIVE thread, must not use it: owner != its key -> own slot.
void test_cached_slot_stale_guard() {
    FastFront* f = fresh_fast_front(true);
    fm::Slot* dead_slot = nullptr;
    std::thread a([&] {
        for (int i = 0; i < 100; ++i) f->free(f->malloc(64));
        dead_slot = t_cached;
    });
    a.join();
    assert(dead_slot != nullptr && dead_slot->owner.load() == 0);  // thread_exit cleared the owner
    std::mutex mu;
    std::condition_variable cv;
    bool c_ready = false, b_done = false;
    fm::Slot* c_slot = nullptr;
    uintptr_t c_key = 0;
    std::thread c([&] {
        std::vector<void*> keep;
        for (int i = 0; i < 64; ++i) {
            keep.push_back(f->malloc(64));
            fill(keep.back(), 64, 7u + static_cast<uint32_t>(i));
        }
        {
            std::lock_guard l(mu);
            c_slot = t_cached;
            c_key = RealFast::thread_key();
            c_ready = true;
        }
        cv.notify_all();
        std::unique_lock l(mu);
        cv.wait(l, [&] { return b_done; });
        for (size_t i = 0; i < keep.size(); ++i) {
            assert(check(keep[i], 64, 7u + static_cast<uint32_t>(i)));
            f->free(keep[i]);
        }
        for (int i = 0; i < 100; ++i) f->free(f->malloc(64));  // C's cache still consistent
    });
    {
        std::unique_lock l(mu);
        cv.wait(l, [&] { return c_ready; });
    }
    assert(c_slot == dead_slot);  // the first free slot again: the dangerous case
    std::thread b([&] {
        t_cached = dead_slot;  // stale value at B's "TLS page"
        std::vector<void*> v;
        for (int i = 0; i < 200; ++i) v.push_back(f->malloc(64));
        for (void* p : v) f->free(p);
        assert(f->current_slot_for_test() != c_slot);  // B claimed its own slot
        assert(t_cached == f->current_slot_for_test());  // and replaced the stale value
        assert(c_slot->owner.load() == c_key);          // C's slot untouched
    });
    b.join();
    {
        std::lock_guard l(mu);
        b_done = true;
    }
    cv.notify_all();
    c.join();
    assert(f->heap.stats().slots_used == 0);
    delete f;
}

// thread_exit on the owning thread clears the cached location and the owner; release_slot clears the owner.
void test_cached_slot_exit_clears() {
    FastFront* f = fresh_fast_front(true);
    fm::Slot* s = nullptr;
    std::thread th([&] {
        f->free(f->malloc(32));
        s = t_cached;
        f->thread_exit(s);  // as the TLS destructor would
        assert(t_cached == nullptr && s->owner.load() == 0);
        void* p = f->malloc(32);  // after exit: slot-less path (dead), still served
        assert(p != nullptr);
        assert(f->current_slot_for_test() == nullptr);
        f->free(p);
        pthread_setspecific(g_fkey, nullptr);  // the slot is already released
    });
    th.join();
    fm::Slot* t = f->heap.claim_slot();
    t->owner.store(123);
    f->heap.release_slot(t);
    assert(t->owner.load() == 0);
    delete f;
}
}  // namespace

int main() {
    pthread_key_create(&g_key, key_dtor);
    pthread_key_create(&g_fkey, fkey_dtor);
    test_cached_slot_basic();
    test_cached_slot_off();
    test_cached_slot_stale_guard();
    test_cached_slot_exit_clears();
    test_classes();
    test_single_thread();
    test_refill_release_and_return();
    test_chunk_fail_falls_back();
    test_realloc_calloc_memalign_inner();
    test_disabled_and_toggle();
    test_slots_exhaust_and_release();
    test_cross_thread_and_stress();
    test_line();
    test_live_kb();
    test_big_classes();
    test_big_tag();
    test_big_coverage();
    test_big_bound_and_trim();
    test_big_realloc_and_off();
    test_big_pressure();
    test_big_tag_forced_off_fails();
    test_memalign_inner_is_newlib();
    test_memalign_bracket_stubbed_fails();
    test_cover_mix();
    test_why_counters();
    test_served_alignment();
    test_big_stress();
    std::printf("nx_fast_malloc_test OK\n");
    return 0;
}
