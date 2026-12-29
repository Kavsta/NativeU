// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) What the runtime still names from Blacklist's hook files, which the Yoshi build leaves out
// (CMakeLists.txt, YEXP_TITLE=yoshi): each answers as "off". Trivial stubs that let the boot go further go here too,
// each logging and counting its calls (yexp_stub_hit), so later work can replace them with real ones.
#include <atomic>
#include <cstdint>
#include <cstdlib>

#include "runtime.h"
#include "scbl/locked_cache.h"

// a stub's call: logged on its first 4 calls and at every power of two
#define YEXP_STUB_HIT(name)                                                                     \
    do {                                                                                        \
        static std::atomic<uint64_t> n_{0};                                                     \
        const uint64_t k_ = ++n_;                                                               \
        if (k_ <= 4 || !(k_ & (k_ - 1))) log_msg("[yexp-stub] %s n=%llu", name, (unsigned long long)k_); \
    } while (0)

// scbl/locked_cache.cpp: Blacklist's locked-cache check (SCBL_LC_CHECK), with hooks on its FastAnimModelMemCpy
namespace lcache {
const bool g_check = false;
void note_load(uint32_t, uint32_t) {}
void note_store(uint32_t, uint32_t) {}
}  // namespace lcache

// scbl/heap_check.cpp: Blacklist's heap check (SCBL_HEAP_CHECK) noted every host-side write into guest memory
void scbl_note_host_write(const char*, uint32_t, uint32_t, uint32_t) {}

#ifdef YEXP_NULL_RENDERER
// the headless null-renderer build (SCBL_RENDERER=null): what the Metal / Vulkan / deko3d renderers define
namespace render {
uint64_t frame_count() { return 0; }
}  // namespace render
#if defined(__APPLE__) && !defined(WWHD_SDL_HOST)
#include "platform/present_observer.h"
namespace present_observer {
bool enabled() { return false; }
void fail(const char*) {}
void render_swap(uint64_t, uint64_t) {}
void scheduler_due(uint64_t, int64_t, uint64_t, int64_t, int64_t, uint32_t, bool, bool) {}
}  // namespace present_observer
#endif
#endif
