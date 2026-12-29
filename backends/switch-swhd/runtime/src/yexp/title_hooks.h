// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base shared1) Title hooks: the places where shared runtime code asks the title being built. Same pattern as
// hle/coreinit_mem.cpp's yexp_title_exp_* hooks: weak empty defaults (yexp/title_hooks_none.cpp), a title overrides
// what it needs in titles/<title>/src/ (Color Splash: titles/pmcs/src/pmcs_title_hooks.cpp, the probes that
// came with Kavsta's NativeU switch-pmcs backend).
//
// Hot paths (the core hand-off in threads.cpp) call the thread hooks only when the title's build asks for them at
// compile time: titles/<t>/title.toml features.thread_probes makes the build define YEXP_TITLE_THREAD_PROBES=1. Without it kThreadProbes is false,
// every call site is an `if constexpr` that compiles to nothing, and the hook functions are never referenced (the Yoshi
// build's threads.o is the same code as before the hooks).
#pragma once
#include <cstdint>

struct Cpu;

namespace yexp::title {
#if defined(YEXP_TITLE_THREAD_PROBES) && YEXP_TITLE_THREAD_PROBES
inline constexpr bool kSleepHook = true;  // OSSleepTicks entry (any platform)
#ifdef __SWITCH__
inline constexpr bool kThreadProbes = true;  // core waits / holds, thread start, main-thread event waits (console)
#else
inline constexpr bool kThreadProbes = false;
#endif
#else
inline constexpr bool kSleepHook = false;
inline constexpr bool kThreadProbes = false;
#endif
}  // namespace yexp::title

// a game thread's host thread starts (threads.cpp thread_main, after the host priority is set)
void yexp_title_thread_started(uint32_t guest, bool is_main, const char* name);
// the calling game thread owns its emulated core again (threads.cpp core_acquire)
void yexp_title_core_acquired();
// a long wait or hold: kind 'Q' core queue, 'H' core held, 'E' main-thread OSWaitEvent, 'W' a host wait (yexp_stats)
void yexp_title_slow(char kind, uint32_t guest, uint32_t key, uint32_t lr, uint64_t ns);
// true: the main thread's OSWaitEvent calls are timed now (then reported as 'E')
bool yexp_title_main_wait_measured();
// H264DECEnd drained a film that had pictures (hle/h264dec.cpp; codec titles only)
void yexp_title_movie_drained();
// OSSleepTicks entry, before the sleep (a title may observe its caller; never changes guest state)
void yexp_title_sleep_ticks(Cpu* c);
