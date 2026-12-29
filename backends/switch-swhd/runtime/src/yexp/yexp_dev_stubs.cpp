// SPDX-License-Identifier: LicenseRef-TBD-by-USER
// (swhd-base dev-tools gate) YEXP_DEV_TOOLS=OFF (the default, player builds): the profiler, hitch sampler, route player,
// shader export, stream-out diagnosis, Yoshi probes and the Color Splash frame recorder are not compiled (CMakeLists.txt
// lists them). Their callers link these no-ops instead; their words then do nothing. ON compiles the real units and
// leaves this file out. tools/swhdbase/test_release_defaults.py checks a default build.
#if !YEXP_DEV_TOOLS && defined(__SWITCH__)
#include <cstdint>
#include <cstddef>
#include <string>
#include "yexp_route.h"
#include "yexp_so_diag.h"

namespace yexp {
void prof_file_open(const std::string&) {}
void prof_on_swap() {}
void export_start() {}
void export_append(const void*, size_t) {}
bool export_finished(int64_t) { return true; }
void route_on_swap() {}
long route_pace_us() { return 0; }
void route_pace() {}
void route_file_open(const std::string&) {}
bool route_pad(pad::State&) { return false; }
#ifdef YEXP_TITLE_YOSHI
void jprobe_on_swap() {}
void tprobe_on_swap() {}
void tprobe_file_open(const std::string&) {}
#endif
}  // namespace yexp

namespace thread_sampler {
void add_current_thread(const char*) {}
std::string start(double) { return "not in this build (YEXP_DEV_TOOLS=OFF)"; }
std::string status() { return "not in this build (YEXP_DEV_TOOLS=OFF)"; }
void set_guest_stack(const uint32_t*) {}
void add_guest_thread(const char*, const uint32_t*) {}
void remove_current_thread() {}
void start_flagged() {}
void mark_frame(uint64_t, uint64_t, uint64_t, uint32_t) {}
void hitch_file_opened(const char*) {}
void exit_report() {}
}  // namespace thread_sampler

int g_yexp_so_diag = 0;
bool yexp_so_diag_init() { return false; }
void yexp_so_diag_note(const uint32_t*, uint32_t, uint32_t, uint32_t, uint32_t) {}
bool yexp_so_diag_draw(const uint32_t*, uint64_t, int, const uint32_t*, const uint32_t*, const uint32_t*, const uint32_t*,
                       uint32_t, uint32_t, uint32_t) {
    return false;
}
#endif
