// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (pmcs-exp) Paper Mario: Color Splash (CNFP01 main.rpx, sha256 6c6369ea...): its heap rules, through the weak
// yexp_title_* hooks of hle/coreinit_mem.cpp. Both rules and their addresses are Project Lumen Etherion's
// (runtime/src/hle/coreinit_mem.cpp, MPL-2.0), which runs the same executable:
// - one 5 MiB sub-heap (allocated at 0x024145FC, made at 0x02414608) runs out under recompiled code: 16 MiB instead.
//   YEXP_PMCS_HEAP16=0 keeps 5 MiB.
// - YEXP_PMCS_SKIP_MOVIE=1 (diagnostic only; 0 plays it by default): the intro movie's allocator (made at 0x0243348C) gets no heap, so
//   the game skips the movie (the local build supplies the H.264 decoder).
#include <atomic>
#include <cstdlib>

#include "../../runtime.h"

namespace {
bool word_on(const char* name, bool dflt) {
    const char* e = getenv(name);
    return e && *e ? *e != '0' : dflt;
}
std::atomic<bool> g_enlarged{false};
}  // namespace

uint32_t yexp_title_exp_alloc_size(uint32_t lr, uint32_t size, int32_t align) {
    static const bool on = word_on("YEXP_PMCS_HEAP16", true);
    if (on && lr == 0x024145FCu && size == 0x500000u && align == 4) {
        g_enlarged = true;
        return 0x1000000u;
    }
    return size;
}
uint32_t yexp_title_exp_heap_size(uint32_t lr, uint32_t start, uint32_t size) {
    if (lr == 0x02414608u && size == 0x500000u && g_enlarged.exchange(false)) {
        LOG("[pmcs] expanded heap %08X: 5 -> 16 MiB", start);
        return 0x1000000u;
    }
    return size;
}
uint32_t yexp_title_allocator_heap(uint32_t lr, uint32_t heap) {
    static const bool skip = word_on("YEXP_PMCS_SKIP_MOVIE", false);
    if (skip && lr == 0x0243348Cu) {
        LOG("[pmcs] intro movie skipped (its allocator gets no heap; YEXP_PMCS_SKIP_MOVIE=0 keeps it)");
        return 0;
    }
    return heap;
}

#include <memory>
#include <chrono>
#include "pmcs_lz.h"
#include "../yexp_guest_guard.h"
#include "lab_frames.h"
namespace {
using Tick = std::chrono::steady_clock;
struct UnpackSample {
    uint32_t swap, bytes, length, work, wait, total, single;
};
UnpackSample jobs[4096];
std::atomic<bool> published[4096]{};
std::atomic<unsigned> jobCount{0}, declined{0}, small{0};
unsigned elapsed(Tick::time_point a, Tick::time_point b) {
    return unsigned(std::chrono::duration_cast<std::chrono::microseconds>(b-a).count());
}
}
extern "C" int pmcs_unpack(uint32_t src, uint32_t bytes, uint32_t dst, uint32_t len, unsigned single) {
    static const bool on = word_on("YEXP_PMCS_LZ", false);
    if (!on) return 0;
    if (len < 4096) { ++small; return 0; }
    if (bytes <= 8 || bytes > (24u<<20) || len > (48u<<20) || !src || !dst ||
        uint64_t(src)+bytes > 0x100000000ull || uint64_t(dst)+len > 0x100000000ull ||
        !yexp::guest_guard::check(src,bytes,"archive input") ||
        !yexp::guest_guard::check(dst,len,"archive output") ||
        !pmcs_lz::matches(mem::ptr(src), bytes, len)) { ++declined; return 0; }
    const auto t0 = Tick::now();
    const uint32_t swap = uint32_t(labframes::swap.load());
    // Compressed bytes can overlap their destination. Only private storage
    // is touched while the guest CPU is free for the movie and audio threads.
    const bool release = len >= 65536;
    std::unique_ptr<uint8_t[]> scratch(new (std::nothrow) uint8_t[len + (release ? bytes : 0)]);
    if (!scratch) { ++declined; return 0; }
    bool ok;
    auto t1 = t0, t2 = t0;
    if (release) {
        std::memcpy(scratch.get()+len, mem::ptr(src), bytes);
        BlockingScope unlock;
        t1 = Tick::now();
        ok = pmcs_lz::decode(scratch.get()+len, bytes, scratch.get(), len);
        t2 = Tick::now();
    } else {
        ok = pmcs_lz::decode(mem::ptr(src), bytes, scratch.get(), len);
        t2 = Tick::now();
    }
    const auto t3 = Tick::now();
    if (!ok) { ++declined; return 0; }
    std::memcpy(mem::ptr(dst),scratch.get(),len);
    auto i = jobCount.fetch_add(1);
    if (i < 4096) {
        jobs[i] = {swap,bytes,len,elapsed(t1,t2),elapsed(t2,t3),elapsed(t0,Tick::now()),single};
        published[i].store(true,std::memory_order_release);
    }
    return 1;
}
void pmcs_lz_report() {
    const unsigned n = jobCount.load();
    LOG("[archive] native=%u small=%u fallback=%u", n, small.load(), declined.load());
    for (unsigned i=0; i<std::min(n,4096u); ++i) {
        if (!published[i].load(std::memory_order_acquire)) continue;
        auto& j=jobs[i];
        if (j.length >= 131072 || j.total >= 2000)
            LOG("[archive] swap=%u bytes=%u len=%u decode=%u wait=%u total=%u single=%u",
                j.swap,j.bytes,j.length,j.work,j.wait,j.total,j.single);
    }
}

#include "../../audio_out.h"
void pmcs_movie_poll(Cpu* c) {
    static const bool observe = word_on("YEXP_AUDIO_POLL", false);
    if (!observe) return;
    const unsigned frame = labframes::videos.load();
    if (frame < 2410) return;
    const unsigned swap = labframes::swap.load();
    static std::atomic<unsigned> last{0};
    unsigned prev = last.load();
    if (swap-prev < 24 || !last.compare_exchange_strong(prev,swap)) return;
    auto valid=[](uint32_t a) {return a >= 0x10000000 && a < 0x4ffff000;};
    const auto sp = c->r[1], player = c->r[31];
    if (!valid(sp) || !valid(player)) return;
    const auto ring = ld32(player+0xb0);
    if (!valid(ring)) return;
    const auto w = ld16(ring+0x54), r = ld16(ring+0x56);
    if (w>=64 || r>=64) return;
    LOG("[audio-poll] f=%u swap=%u caller=%08X queue=%d state=%08X cmd=%02x status=%02x tail=%02x pos=%u end=%u w=%u r=%u slot=%u stamp=%u",
        frame,swap,ld32s(sp+20),audio::buffered_frames(),ld32(player+0xb4),ld8(ring+0x40),ld8(ring+0x41),
        ld8(ring+0x42),ld32(ring+0x3c),ld32(ring+0x4c),w,r,ld8(ring+0x5c+8*w),ld32(ring+0x58+8*r));
}

#include "movie_assets.h"
namespace {
// Live guest flags at manager +0x130 (stop), +0x131 (busy), +0x132
// (asynchronous). See 0211AA64/0211AAA0 for the paired idle-only transitions.
// Ownership is single-core. The final report reads only atomic counters.
pmcs_assets::Lease assetLease;
uint32_t workerManager;
std::atomic<unsigned> assetCounts[12]{};
}
extern "C" void pmcs_asset_step(Cpu* c, unsigned kind, uint32_t m) {
    static const bool on=word_on("YEXP_MOVIE_ASSETS",false);
    if (!on || c->core!=1 || !m) return;
    const bool movie=labframes::movies.load(std::memory_order_relaxed)!=0;
    if (kind==0) {
        if (c->main_thread) return;
        if (!workerManager) workerManager=m;
    }
    if (m!=workerManager) return;
    if (kind==1) { workerManager=0; assetLease={}; return; }
    if (movie && kind>0 && kind<=8) ++assetCounts[kind];
    if (kind==5) { assetLease.guest_request(movie); return; }
    if (kind==0 ? !assetLease.owned || movie : (!c->main_thread || (kind!=2 && kind!=3))) return;
    if (!movie && !assetLease.owned && !assetLease.declined) return;
    // Standard, non-forced work only. The existing readiness and per-object
    // tests, locks and completion methods are shared with synchronous loading.
    const auto change=assetLease.poll(movie,!ld8(m+0x130),ld8(m+0x131),ld8(m+0x132),c->main_thread);
    if (change!=pmcs_assets::keep) {
        const bool enable=change==pmcs_assets::enable;
        st8(m+0x132,enable?1:0);
        ++assetCounts[enable?9:10];
    }
}
void pmcs_asset_report() {
    LOG("[assets] start=%u restore=%u boundary=%u normal=%u forced=%u requests=%u worker=%u limited=%u sync=%u",
        assetCounts[9].load(),assetCounts[10].load(),assetCounts[2].load(),assetCounts[3].load(),
        assetCounts[4].load(),assetCounts[5].load(),assetCounts[6].load(),assetCounts[7].load(),assetCounts[8].load());
}
