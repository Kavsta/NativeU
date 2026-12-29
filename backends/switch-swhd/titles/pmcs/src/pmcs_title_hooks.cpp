// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (swhd-base shared1) Color Splash's title hooks (yexp/title_hooks.h). The code is Kavsta's (NativeU switch-backend
// backends/switch-pmcs runtime.patch, imported in 84e3ef4), moved here unchanged from its #if YEXP_TITLE_PMCS blocks
// in threads.cpp and yexp_stats.cpp: the movie producers' host priority (YEXP_MOVIE_QOS=1) and the stall records
// ([lat] lines, labframes::slow) while the opening film plays.
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>

#include "yexp/title_hooks.h"
#include "yexp/lab_frames.h"
#include "yexp/yexp_route.h"
#include "runtime.h"
#include "platform/host.h"
#ifdef __SWITCH__
#include <switch.h>
#endif

#ifdef __SWITCH__
// Promote only frame producers, only while a movie is active. Never change
// Espresso priority or outrank host rendering, alarms and audio. The loader
// and AVC may execute concurrently on the original, time-sliced host tier.
static thread_local bool movieProducer=false;
static void movie_priority() {
    if(!movieProducer) return;
    static thread_local s32 previous=-1;
    const bool movie=labframes::movies.load(std::memory_order_relaxed)!=0;
    if(movie && previous<0) {
        s32 p;
        if(R_SUCCEEDED(svcGetThreadPriority(&p,threadGetCurHandle())) && (p==0x3a||p==0x3b) &&
           R_SUCCEEDED(svcSetThreadPriority(threadGetCurHandle(),0x39))) previous=p;
    } else if(!movie && previous>=0) {
        if(R_SUCCEEDED(svcSetThreadPriority(threadGetCurHandle(),previous))) previous=-1;
    }
}

void yexp_title_thread_started(uint32_t guest, bool is_main, const char* name) {
    const char* qos=getenv("YEXP_MOVIE_QOS");
    movieProducer=qos && !strcmp(qos,"1") && host::core_layout_on() &&
        (is_main || std::string_view(name).rfind("gfx::dr::Manager(",0)==0);
    if(movieProducer) LOG("[movie-qos] registered %08X",guest);
}
void yexp_title_core_acquired() { movie_priority(); }
#endif

void yexp_title_slow(char kind, uint32_t guest, uint32_t key, uint32_t lr, uint64_t ns) {
    labframes::slow(kind, guest, key, lr, ns);
}
bool yexp_title_main_wait_measured() { return labframes::opening(); }

// PortArea assets are prefetched at the start of the movie. Scripted input may only start after the drain.
void yexp_title_movie_drained() { yexp::route_file_open("PMCS_MOVIE_DRAINED"); }

// Diagnostic only. Observes the real caller and ring state, never mutates guest state.
void pmcs_movie_poll(Cpu*);  // pmcs_heaps.cpp
void yexp_title_sleep_ticks(Cpu* c) {
    if (c->lr == 0x02434C78u) pmcs_movie_poll(c);
}
