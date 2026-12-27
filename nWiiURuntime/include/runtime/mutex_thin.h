#pragma once

// nxmutex (2026-12-24) NWIIU_NX_MUTEX_THIN=1 (default off): thin guest mutexes. The uncontended
// OSLockMutex / OSUnlockMutex / OSTryLockMutex / __ghs_mtx_lock / __ghs_mtx_unlock (recursive counts included)
// run in the lean import loop without the big HLE gate, on one atomic word per mutex. Contention, waiters,
// condition waits, hand-off, save states and the park policies still run under the gate on the host MutexState.
//
// Word (per mutex, in a lock-free open-addressing table filled under the gate):
//   bits  0..31  owner thread (0 = free)
//   bits 32..61  recursion count (owner 0 <=> 0)
//   bit  62      M: a fast path is writing the guest mirror (owner / recursion fields of the OSMutex)
//   bit  63      S: gated. The host MutexState is the truth; fast paths do not touch the word.
// S = 0 means: the word is the truth for owner / recursion, the MutexState has no waiters and no pending
// hand-off (`granted` 0), and no parked thread waits on an unlock of this mutex (YieldPark wait set, TaskWait
// key) - so a gated unlock would do nothing a fast one does not.
//
// Protocol
//   fast (no gate): CAS the word from S=0,M=0 to the new owner / count with M set, write the guest mirror, store
//     the word without M (release). Contended lock (owned by another thread), a non-owner unlock, S set or a
//     count at the 30-bit limit = not handled: the executor takes the gate and calls the normal handler.
//   claim (gate): CAS S into the word once M is clear. If S was clear, the MutexState takes owner / recursion
//     from the word. Every gated reader of a MutexState claims it first (CafeCoreinit::mutex()).
//   publish (gate, after the handler): word = owner | recursion, S only while waiters / granted / a park wait
//     remain (those mutexes stay on the claimed list and are published again after the next gated mutex op).
//   pin (gate): a thread parks on an unlock of mutex m (YieldPark parks with m in its wait set; TaskWait parks
//     on key m). A fast unlock after the pin fails its CAS and takes the gate, which wakes the parked thread.
//     Pinned mutexes stay gated until no parked thread waits on them. TaskWait claims m before its re-check, so
//     a fast unlock before the pin is seen by the check (the pin's RMW reads its release): no lost wake-up.
//     YieldPark has no re-check and pins the wait set after on_yield chose to park, before the sleep. on_yield
//     reads no thin word, so pinning before it would order no differently; a fast unlock before the pin (also
//     one during the yield handler, which a gated unlock could not do) is not an early wake: the thread sleeps
//     until its park timeout or the next gated unlock. Bounded latency, never a hang.
// The M bit makes the guest mirror single-writer: a claim waits (spin, then yield) until no fast path is
// writing it, and a fast path cannot start while S is set.
//
// YieldPark records the mutexes a thread locked since its last yield (on_lock). A fast lock appends the
// address to its guest thread's log (Machine::Thread, touched only by the host thread running it); the gated
// OSLockMutex / OSYieldThread handlers merge the log into the policy first (same order, same set).

#include "runtime/nx_count.h"
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string_view>
#include <thread>

namespace nwii::runtime {
class CafeCoreinit;
struct CPUContext;
}

namespace nwii::runtime::mutexthin {

enum : uint8_t { kNone = 0, kLock = 1, kUnlock = 2, kTryLock = 3, kGhsLock = 4, kGhsUnlock = 5 };
inline uint8_t classify(std::string_view module, std::string_view symbol) {
    if (module != "coreinit") return kNone;
    if (symbol == "OSLockMutex") return kLock;
    if (symbol == "OSUnlockMutex") return kUnlock;
    if (symbol == "OSTryLockMutex") return kTryLock;
    if (symbol == "__ghs_mtx_lock") return kGhsLock;
    if (symbol == "__ghs_mtx_unlock") return kGhsUnlock;
    return kNone;
}

inline std::atomic<int>& override_storage() {
    static std::atomic<int> v{-1};
    return v;
}
// Tests: -1 = follow the environment, 0 = off, 1 = on (read when a CafeCoreinit is built).
inline void set_override(int mode) { override_storage().store(mode, std::memory_order_relaxed); }
inline bool env_on() {
    static const bool on = [] {
        const char* v = std::getenv("NWIIU_NX_MUTEX_THIN");
        return v != nullptr && v[0] != '\0' && !(v[0] == '0' && v[1] == '\0');
    }();
    return on;
}
inline bool enabled() {
    const int forced = override_storage().load(std::memory_order_relaxed);
    if (forced >= 0) return forced != 0;
    return env_on();
}

constexpr uint64_t kSlow = uint64_t{1} << 63;
constexpr uint64_t kMirror = uint64_t{1} << 62;
constexpr uint32_t kRecShift = 32;
constexpr uint32_t kRecMax = (uint32_t{1} << 30) - 1;
constexpr uint64_t pack(uint32_t owner, uint32_t recursion) {
    return uint64_t{owner} | (uint64_t{recursion} << kRecShift);
}
constexpr uint32_t owner_of(uint64_t w) { return static_cast<uint32_t>(w); }
constexpr uint32_t rec_of(uint64_t w) { return static_cast<uint32_t>(w >> kRecShift) & kRecMax; }

// Test hooks (negative controls): the fast unlock skips "pinned => gated" (a lost wake-up), or the claim
// ignores the word (stale owner in the gated state).
inline std::atomic<bool>& ignore_pin_for_test() {
    static std::atomic<bool> v{false};
    return v;
}
inline std::atomic<bool>& stale_claim_for_test() {
    static std::atomic<bool> v{false};
    return v;
}

inline void relax(uint32_t& spins) {
    cnt::add(cnt::k_spin_relax);  // nxcnt
    if (++spins < 64) {
#if defined(__aarch64__)
        asm volatile("yield");
#elif defined(__x86_64__)
        __builtin_ia32_pause();
#endif
    } else {
        std::this_thread::yield();
    }
}

enum class Fast : uint8_t { done, busy, slow };  // busy: trylock found another owner (result 0, no change)

// Fast lock / trylock / unlock on `w` for thread `me`. `mirror(owner, recursion)` writes the guest mirror while
// M is held. slow = not handled (the caller takes the gate; nothing was changed).
template <class Mirror>
inline Fast fast_lock(std::atomic<uint64_t>& w, uint32_t me, bool try_only, Mirror&& mirror) {
    uint64_t v = w.load(std::memory_order_acquire);
    for (uint32_t spins = 0; spins < 256;) {
        if (v & kSlow) return Fast::slow;
        if (v & kMirror) {  // another thread is between its CAS and its mirror store
            relax(spins);
            v = w.load(std::memory_order_acquire);
            continue;
        }
        const uint32_t owner = owner_of(v), rec = rec_of(v);
        uint64_t next;
        if (owner == 0) next = pack(me, 1);
        else if (owner == me && rec < kRecMax) next = pack(me, rec + 1);
        else if (owner != me && try_only) return Fast::busy;
        else return Fast::slow;
        if (w.compare_exchange_weak(v, next | kMirror, std::memory_order_acquire, std::memory_order_acquire)) {
            mirror(me, rec_of(next));
            w.store(next, std::memory_order_release);
            return Fast::done;
        }
        cnt::add(cnt::k_cas_retry);  // nxcnt
        ++spins;
    }
    return Fast::slow;
}

template <class Mirror>
inline Fast fast_unlock(std::atomic<uint64_t>& w, uint32_t me, Mirror&& mirror) {
    uint64_t v = w.load(std::memory_order_acquire);
    for (uint32_t spins = 0; spins < 256;) {
        if (v & kSlow) return Fast::slow;
        if (v & kMirror) {
            relax(spins);
            v = w.load(std::memory_order_acquire);
            continue;
        }
        if (owner_of(v) != me) return Fast::slow;  // the gated handler faults (non-owner unlock)
        const uint32_t rec = rec_of(v);
        const uint64_t next = rec > 1 ? pack(me, rec - 1) : 0;
        if (w.compare_exchange_weak(v, v | kMirror, std::memory_order_acquire, std::memory_order_acquire)) {
            mirror(owner_of(next), rec_of(next));
            w.store(next, std::memory_order_release);
            return Fast::done;
        }
        cnt::add(cnt::k_cas_retry);  // nxcnt
        ++spins;
    }
    return Fast::slow;
}

// Gate held. Sets S once no mirror write is in flight; returns the word before (S clear = thin truth).
inline uint64_t claim(std::atomic<uint64_t>& w) {
    uint64_t v = w.load(std::memory_order_acquire);
    uint32_t spins = 0;
    for (;;) {
        if (v & kSlow) return v;
        if (v & kMirror) {
            relax(spins);
            v = w.load(std::memory_order_acquire);
            continue;
        }
        if (w.compare_exchange_weak(v, v | kSlow, std::memory_order_acq_rel, std::memory_order_acquire)) return v;
        cnt::add(cnt::k_cas_retry);  // nxcnt
    }
}

// Address -> word. Inserted under the gate, never removed (a destroyed mutex keeps S set); lookups lock-free.
class Table {
public:
    static constexpr uint32_t kBits = 13, kSlots = uint32_t{1} << kBits, kMaxProbe = 64;
    struct Slot {
        std::atomic<uint32_t> key{0};
        std::atomic<uint64_t> word{kSlow};
    };
    Table() : slots_(new Slot[kSlots]) {}

    // nullptr for address 0: empty slots hold key 0 and must not be handed out as a mutex's word.
    std::atomic<uint64_t>* find(uint32_t address) const {
        if (address == 0) return nullptr;
        uint32_t i = hash(address);
        for (uint32_t n = 0; n < kMaxProbe; ++n, i = (i + 1) & (kSlots - 1)) {
            const uint32_t k = slots_[i].key.load(std::memory_order_acquire);
            if (k == address) return &slots_[i].word;
            if (k == 0) return nullptr;
        }
        return nullptr;
    }
    // Gate held. The existing slot, or a new one whose word is S (gated) until the caller publishes it.
    // nullptr: address 0 or the probe run is full (that mutex simply stays gated).
    std::atomic<uint64_t>* insert(uint32_t address) {
        if (address == 0) return nullptr;
        uint32_t i = hash(address);
        for (uint32_t n = 0; n < kMaxProbe; ++n, i = (i + 1) & (kSlots - 1)) {
            const uint32_t k = slots_[i].key.load(std::memory_order_relaxed);
            if (k == address) return &slots_[i].word;
            if (k == 0) {
                slots_[i].word.store(kSlow, std::memory_order_relaxed);
                slots_[i].key.store(address, std::memory_order_release);
                ++size_;
                return &slots_[i].word;
            }
        }
        return nullptr;
    }
    // Gate held.
    template <class F>
    void for_each(F&& f) {
        for (uint32_t i = 0; i < kSlots; ++i) {
            const uint32_t k = slots_[i].key.load(std::memory_order_relaxed);
            if (k != 0) f(k, slots_[i].word);
        }
    }
    uint32_t size() const { return size_; }

private:
    static uint32_t hash(uint32_t a) { return ((a >> 2) * 0x9E3779B1u) >> (32 - kBits); }
    std::unique_ptr<Slot[]> slots_;
    uint32_t size_{0};
};

struct Registry {
    std::atomic<CafeCoreinit*> active{nullptr};
    std::atomic<int> live{0};
};
inline Registry& registry() {
    static Registry r;
    return r;
}

// The fast path of one import (defined in cafe_coreinit.cpp). True = handled: the caller returns through lr.
// False = nothing changed; call the gated handler.
bool try_fast(uint8_t kind, CPUContext& cpu);

// Counters (relaxed), kept only while `counting` is set (NWIIU_SCHED_PHASE census runs, tests): the nxprobes
// `mtx=` field. fast = imports handled without the gate, declined = thin imports that took the gate,
// claims = gated claims of a thin word, gated_publish = publishes that kept S (waiters / hand-off / pin).
struct Stats {
    std::atomic<bool> counting{false};
    std::atomic<uint64_t> fast{0}, declined{0}, claims{0}, gated_publish{0}, pins{0};
    void add(std::atomic<uint64_t>& c) {
        if (counting.load(std::memory_order_relaxed)) c.fetch_add(1, std::memory_order_relaxed);
    }
};
inline Stats& stats() {
    static Stats s;
    return s;
}

}  // namespace nwii::runtime::mutexthin
