// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (pmcs-exp) Cafe OS imports a second title (Paper Mario: Color Splash) needs that Yoshi did not: small, title-generic
// answers. Where an answer follows Project Lumen Etherion (hle/color_splash.cpp, hle/pmcs_movie.cpp, MPL-2.0) it says so.
// Anything with a real effect the offline port does not have (BOSS tasks, the browser, Bluetooth) answers "not done".
#include <atomic>
#include <cstring>

#include <zlib.h>

#include "../runtime.h"
#include "../gx2/gx2_cmd.h"

namespace {
void once(const char* what) {
    LOG("[cafe2] %s", what);
}
#define YEXP_ONCE(what) do { static std::atomic<bool> d_{false}; if (!d_.exchange(true)) once(what); } while (0)
}  // namespace

// ---- coreinit
HLE(coreinit, OSGetMainCoreId) { ret(c, 1); }  // the main thread's core (Lumen)
extern "C" void imp_coreinit_OSInitMutex(Cpu*);
extern "C" void imp_coreinit_OSLockMutex(Cpu*);
extern "C" void imp_coreinit_OSUnlockMutex(Cpu*);
// OSFastMutex as an OSMutex (the same 0x2C bytes; the name argument is not kept) (Lumen's FORWARD_FAST)
HLE(coreinit, OSFastMutex_Init) { imp_coreinit_OSInitMutex(c); }
HLE(coreinit, OSFastMutex_Lock) { imp_coreinit_OSLockMutex(c); }
HLE(coreinit, OSFastMutex_Unlock) { imp_coreinit_OSUnlockMutex(c); }
// auto power-down: off, with an hour if asked
HLE(coreinit, IMGetAPDPeriod) { if (arg(c, 0)) st32(arg(c, 0), 3600); ret(c, 0); }
HLE(coreinit, IMGetTimeBeforeAPD) { if (arg(c, 0)) st32(arg(c, 0), 3600); ret(c, 0); }
HLE(coreinit, IMIsAPDEnabledBySysSettings) { if (arg(c, 0)) st32(arg(c, 0), 0); ret(c, 0); }
HLE(coreinit, FSUnmount) { ret(c, 0); }
// OSDynLoad bookkeeping: no notifications (nothing is loaded later), no separate loader heap
HLE(coreinit, OSDynLoad_AddNotifyCallback) { ret(c, 0); }
HLE(coreinit, OSDynLoad_GetNumberOfRPLs) { ret(c, 0); }
HLE(coreinit, OSDynLoad_GetLoaderHeapStatistics) {
    if (arg(c, 0)) st32(arg(c, 0), 0);
    if (arg(c, 1)) st32(arg(c, 1), 0);
    ret(c, 0);
}

// ---- dmae (Lumen pmcs_movie.cpp): the copy at once, the returned timestamp is "done"
HLE(dmae, DMAECopyMem) {
    const uint32_t dst = arg(c, 0), src = arg(c, 1);
    const uint64_t bytes = (uint64_t)arg(c, 2) * 4;
    if (arg(c, 3)) YEXP_ONCE("DMAECopyMem with an endian swap: copied without the swap");
    if (!dst || !src || dst + bytes > 0x100000000ull || src + bytes > 0x100000000ull) return ret64(c, 0);
    memmove(mem::ptr(dst), mem::ptr(src), (size_t)bytes);
    ret64(c, 1);
}
HLE(dmae, DMAEWaitDone) { ret(c, arg(c, 1) != 0 || arg(c, 0) != 0); }

// ---- gx2
HLE(gx2, GX2GetDisplayListWriteStatus) { ret(c, gx2::recording_display_list() ? 1 : 0); }  // (Lumen)
HLE(gx2, GX2InitHiStencilInfoRegs) {}  // a hardware hint (Lumen)
HLE(gx2, GX2SetDefaultAllocator) {}    // GX2R's allocator: GX2R allocations take the runtime's path here
HLE(gx2, GX2SetDRCGamma) {}
HLE(gx2, GX2GetLastFrame) { ret(c, 0); }  // (scan target, GX2Texture*): no copy of the last frame
HLE(gx2, GX2SetStencilMaskReg) {           // GX2StencilMaskReg: the two DB_STENCILREFMASK words (Lumen)
    const uint32_t p = arg(c, 0);
    const uint32_t masks[] = {ld32(p), ld32(p + 4)};
    gx2::set_regs(0xa10c, masks, 2);
}

// ---- zlib125
HLE(zlib125, crc32) {
    const uint32_t data = arg(c, 1);
    ret(c, (uint32_t)::crc32(arg(c, 0), data ? (const Bytef*)mem::ptr(data) : nullptr, arg(c, 2)));
}

// ---- offline: no Bluetooth control, no browser, no BOSS tasks
HLE(padscore, WPADDisableBluetooth) {}
HLE(sysapp, SYSSwitchToBrowserForViewer) { YEXP_ONCE("SYSSwitchToBrowserForViewer: no browser"); ret(c, 0); }
#define YEXP_BOSS_GET(name)                                                                     \
    HLE(nn_boss, name##__Q3_2nn4boss4TaskCFPUi) {                                                \
        if (arg(c, 1)) st32(arg(c, 1), 0);                                                       \
        ret(c, 0);                                                                               \
    }
YEXP_BOSS_GET(GetContentLength)
YEXP_BOSS_GET(GetHttpStatusCode)
YEXP_BOSS_GET(GetProcessedLength)
YEXP_BOSS_GET(GetResult)
YEXP_BOSS_GET(GetTurnState)
#undef YEXP_BOSS_GET
