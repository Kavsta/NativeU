#pragma once

// nxmainrt (2026-12-26, swhd row 10): a per-thread pointer the hot paths read WITHOUT a call on Horizon.
//
// devkitA64 builds with -mtp=soft: every C++ `thread_local` access is `bl __aarch64_read_tp`, which in libnx is
// `mrs x0, tpidrro_el0; ldr x0, [x0, #0x1f8]; ret`. On the B37/c2f38 HW profile (fb-1226 runs_18, LR attribution
// of prof.tsv) ALL of main's read_tp calls came from the malloc layer: fastmalloc Front::malloc / free / memalign,
// the nxcnt wraps (__wrap_malloc / __wrap_free / __wrap_mutexLock: cnt::add's t_block) and lockcensus_note_new
// (t_role): ~1 % of main's LR samples, ~6 calls per new + delete.
//
// libnx's user TLS slots (threadTlsAlloc / threadTlsSet / threadTlsGet) live in the thread's kernel TLS region:
// threadTlsGet(slot) is `mrs x1, tpidrro_el0; add x0, x1, w0, sxtw #3; ldr x0, [x0, #0x180]` (libnx.a, checked
// 12-26). get() below is that body inline: one mrs + one load, no call, no x30 clobber. The kernel clears a new
// thread's TLS region, so a slot reads nullptr on a thread that never set it. alloc() proves the layout once
// (self_check: a value stored through threadTlsSet reads back through get()); a failed check returns -1 and the
// caller keeps its thread_local path, so a libnx with another layout only loses the speed-up.
//
// Hosts (tests, macOS): the same API over a C++ thread_local array (thread_local is cheap there), so the slot
// paths of the callers run in the host tests with per-thread semantics identical to the console's.

#include <atomic>
#include <cstddef>
#include <cstdint>

#if defined(__SWITCH__)
#include <switch.h>
#endif

namespace nwii::runtime::fasttls {

#if defined(__SWITCH__)
inline constexpr uintptr_t kSlotsOffset = 0x180;  // libnx threadTlsGet: tpidrro_el0 + 0x180 + 8 * slot
[[gnu::always_inline]] inline void** slot_base() {
    return reinterpret_cast<void**>(static_cast<uint8_t*>(armGetTls()) + kSlotsOffset);
}
// The calling thread's identity without TLS: its kernel TLS region (unique among live threads).
[[gnu::always_inline]] inline uintptr_t thread_key() { return reinterpret_cast<uintptr_t>(armGetTls()); }
inline void set(int slot, void* value) { threadTlsSet(slot, value); }
inline int raw_alloc(void (*dtor)(void*)) { return threadTlsAlloc(dtor); }
inline void raw_free(int slot) { threadTlsFree(slot); }
#else
inline constexpr int kEmulSlots = 16;
inline thread_local void* t_emul[kEmulSlots] = {};
inline void** slot_base() { return t_emul; }
inline uintptr_t thread_key() { return reinterpret_cast<uintptr_t>(&t_emul[0]); }
inline void set(int slot, void* value) { t_emul[slot] = value; }
inline std::atomic<int> g_emul_next{0};
inline std::atomic<int> g_emul_fail{0};  // tests: the next N allocations fail (slots exhausted)
inline int raw_alloc(void (*)(void*)) {
    if (g_emul_fail.load(std::memory_order_relaxed) > 0) {
        g_emul_fail.fetch_sub(1, std::memory_order_relaxed);
        return -1;
    }
    const int s = g_emul_next.fetch_add(1, std::memory_order_relaxed);
    return s < kEmulSlots ? s : -1;
}
inline void raw_free(int) {}
#endif

[[gnu::always_inline]] inline void* get(int slot) { return slot_base()[slot]; }

// A value written through set() must read back through get() on this thread, and the slot must start empty.
inline bool self_check(int slot) {
    if (slot < 0) return false;
    if (get(slot) != nullptr) return false;
    static int sentinel;
    set(slot, &sentinel);
    const bool ok = get(slot) == &sentinel;
    set(slot, nullptr);
    return ok && get(slot) == nullptr;
}

// A checked slot, or -1 (no slot left / layout check failed: the slot is given back).
inline int alloc(void (*dtor)(void*) = nullptr) {
    const int s = raw_alloc(dtor);
    if (s < 0) return -1;
    if (!self_check(s)) {
        raw_free(s);
        return -1;
    }
    return s;
}

}  // namespace nwii::runtime::fasttls
