#pragma once
// macyoshi2p (2026-12-30, USER: "lock Yoshi to performance cores") NWIIU_PCORE=1 (macOS only, default off; on in
// the yoshi-direct profile and so yoshi-4k; not in yoshi-fast, which the Switch yoshi-nx carries): every game-critical host thread asks for the performance cores.
// Apple Silicon has no hard core affinity; the scheduler keeps QOS_CLASS_USER_INTERACTIVE threads on the P-cores and
// lets UTILITY / BACKGROUND / default work drift to the E-cores. Through the thread-role hook (thread_role.h):
//   guest, render, audio, resolve  -> QOS_CLASS_USER_INTERACTIVE (set FIRST; NWIIU_MAC_THREAD_RT, installed after,
//                                     chains this hook and then puts its time-constraint policy on guest / render)
//   worker, loader, shader         -> unchanged (the shader pools lower themselves to UTILITY: shader_async.h)
// Before this word the guest core workers, the coop guest thread (render live) and the pad thread were already
// USER_INTERACTIVE and the yoshi profiles' NWIIU_MAC_THREAD_RT=rt gave guest + render a time-constraint policy; the AX
// offload (audio role), the resolve helper and an SDL main thread started from a shell (default QoS) were not.
// Logs "[pcore] <role> user-interactive ok=<0|1>" once per role.

#include "runtime/thread_role.h"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>

#if defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#endif

namespace nwii::runtime::macpcore {

// Pure: which roles go to the performance cores.
inline bool wants_pcore(threadrole::Role r) {
    switch (r) {
    case threadrole::Role::guest:
    case threadrole::Role::render:
    case threadrole::Role::audio:
    case threadrole::Role::resolve: return true;
    case threadrole::Role::worker:
    case threadrole::Role::loader:
    case threadrole::Role::shader: return false;
    }
    return false;
}

// NWIIU_PCORE: "1" = on; unset / "0" / anything else = off.
inline bool enabled_from(const char* word) { return word != nullptr && word[0] == '1' && word[1] == '\0'; }

inline threadrole::Hook& chained() {
    static threadrole::Hook h = nullptr;
    return h;
}
inline std::array<std::atomic<bool>, 8>& logged() {
    static std::array<std::atomic<bool>, 8> l{};
    return l;
}

inline bool apply_self(threadrole::Role r) {
    if (!wants_pcore(r)) return false;
#if defined(__APPLE__)
    const bool ok = pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0) == 0;
#else
    const bool ok = false;
#endif
    const size_t i = static_cast<size_t>(r);
    if (i < logged().size() && !logged()[i].exchange(true)) {
        std::fprintf(stderr, "[pcore] %s user-interactive ok=%d (NWIIU_PCORE)\n", threadrole::name(r), ok ? 1 : 0);
    }
    return ok;
}

inline void hook(threadrole::Role r) {
    apply_self(r);  // QoS first: a time-constraint policy chained after it wins on guest / render
    if (threadrole::Hook prev = chained()) prev(r);
}

// Reads NWIIU_PCORE once and installs the hook (chaining any hook already there). macOS only; true when on.
inline bool install_from_env() {
#if defined(__APPLE__)
    static const bool on = [] {
        if (!enabled_from(std::getenv("NWIIU_PCORE"))) return false;
        chained() = threadrole::g_hook.load(std::memory_order_acquire);
        threadrole::set_hook(&hook);
        std::fprintf(stderr, "[pcore] NWIIU_PCORE=1: guest / render / audio / resolve threads at QoS user-interactive (P-cores)\n");
        return true;
    }();
    return on;
#else
    return false;
#endif
}

}  // namespace nwii::runtime::macpcore
