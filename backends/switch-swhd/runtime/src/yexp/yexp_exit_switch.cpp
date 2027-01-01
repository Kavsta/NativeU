// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) The way back to the loader. The runtime was written to run until the process ends: its guest and
// worker threads never stop, and the kernel holds parts of the heap for them (thread stacks, the guest memory's
// mappings, the GPU driver's buffers). The loader unmaps this program and gives the same heap to the next one, so
// before returning every other thread is paused for good and everything the kernel holds is given back. If that does
// not work out the process ends instead: the console is then at its home menu, not in a crashed program.
#ifdef __SWITCH__
#include <switch.h>

#include <algorithm>
#include "yexp/lab_frames.h"
#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <malloc.h>
#include <reent.h>
#include <sys/stat.h>
#include <string>
#include <unistd.h>
#include <vector>

#include "../platform/core_switch.h"
#include "../platform/thread_sampler.h"
#include "../runtime.h"
#include "yexp_home.h"
#include "yexp_hudload.h"
#include "yexp_keys.h"
#include "yexp_code_blocks.h"
#include "../scbl/pgo_scbl.h"
#include "yexp_fresh.h"
#include "yexp_goal.h"
#include "yexp_route.h"
#include "yexp_stats.h"
namespace fresh = yexp::fresh;

extern "C" {
extern char __bss_start__, __bss_end__;
void __nx_win_exit(void);
void __appExit(void);
void NX_NORETURN __nx_exit(Result rc, LoaderReturnFn retaddr);
void __malloc_lock(struct _reent*);
void __malloc_unlock(struct _reent*);
Result __real_threadCreate(Thread*, ThreadFunc, void*, void*, size_t, int, int);
Result __real_threadClose(Thread*);
}
extern "C" void yexp_unimpl_dump(void);  // core.cpp
namespace render { uint64_t frame_count(); }
namespace gfxsw { uint64_t request_pictures(); }
namespace yexp { std::string goal_problems(); }
namespace yexp { std::atomic<int> g_shot_second{-1}; }  // gfx/deko/capture.cpp names the next picture after it (kUserShot: shot-<frame>.png)
// (base/p8) reports at the exit, each line once (weak: a part not linked is skipped)
void yexp_so_cpu_report() __attribute__((weak));        // yexp_so_glue.cpp: the stream-out kernel table
void yexp_invalidate_report() __attribute__((weak));    // gx2/gx2_core.cpp: whole-range attribute invalidates by caller
void yexp_nativelib_report() __attribute__((weak));     // (native1) yexp_nativelib.cpp: native rows on / off, calls
void yexp_gx2_stub_report() __attribute__((weak));      // gx2/yexp_gx2_counts.cpp: "[gx2-stub-table]"
namespace yexp { void flush_final() __attribute__((weak)); }  // yexp_stats.cpp: the gap counts after the last window
static void yexp_exit_reports() {
    if (yexp::flush_final) yexp::flush_final();
    thread_sampler::exit_report();
    if (yexp_so_cpu_report) yexp_so_cpu_report();
    if (yexp_invalidate_report) yexp_invalidate_report();
    if (yexp_nativelib_report) yexp_nativelib_report();
    if (yexp_gx2_stub_report) yexp_gx2_stub_report();
}

namespace {
// ---- every thread of the process but the main one (-Wl,--wrap=threadCreate,--wrap=threadClose)
struct Known {
    Thread* t;
    Handle handle;
    void *mirror, *mem;
};
constexpr int kMaxThreads = 256;
Known g_known[kMaxThreads];
Mutex g_known_mutex;

std::atomic<const char*> g_reason{nullptr};
char g_reason_text[160];
std::string g_next;
std::vector<std::string> g_args;  // the launch arguments (argv, or the rig's argv.txt): --remote-id, --overlay, the kit's mark
std::atomic<bool> g_leaving{false}, g_left{false};

void say(const char* fmt, ...) {  // straight to the log file: the log's own thread may be paused
    char line[400];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > int(sizeof line) - 2) n = sizeof line - 2;
    line[n++] = '\n';
    if (const int fd = fileno(stderr); fd >= 0) {
        (void)!write(fd, line, n);
        fsync(fd);
    }
}

bool on_main_thread() { return threadGetCurHandle() == envGetMainThreadHandle(); }

// threads of the process that the system counts, and how many it allows: the paused ones stay until the loader's process ends
void say_threads(const char* when) {
    u64 h = 0;
    s64 now = 0, most = 0;
    if (R_FAILED(svcGetInfo(&h, InfoType_ResourceLimit, INVALID_HANDLE, 0))) return;
    if (R_SUCCEEDED(svcGetResourceLimitCurrentValue(&now, Handle(h), LimitableResource_Threads)) &&
        R_SUCCEEDED(svcGetResourceLimitLimitValue(&most, Handle(h), LimitableResource_Threads)))
        say("[exit] threads %s: %lld of %lld", when, (long long)now, (long long)most);
    svcCloseHandle(Handle(h));
}

alignas(0x1000) u8 guard_stack[0x20000];  // (not from the heap: that must be free of mappings at the end)
// a teardown that hangs (a driver that never answers) ends the process after 10 s
void guard_main(void*) {
    for (int i = 0; i < 200 && !g_left.load(); i++) svcSleepThread(50'000'000ll);
    if (!g_left.load()) {
        say("[exit] the teardown hangs: ending the process");
        svcExitProcess();
    }
}

// what the kernel still holds of the heap (the next program's image goes into its first part)
int check_heap(bool report) {
    int bad = 0;
    u64 at = u64(envGetHeapOverrideAddr());
    const u64 end = at + envGetHeapOverrideSize(), low_end = at + (128ull << 20);
    while (at < end) {
        MemoryInfo mi{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&mi, &page, at)) || !mi.size) break;
        const u64 stop = std::min(end, mi.addr + mi.size);
        if ((mi.attr & MemAttr_IsUncached) && !(mi.attr & (MemAttr_IsDeviceMapped | MemAttr_IsIpcMapped | MemAttr_IsBorrowed)))
            svcSetMemoryAttribute(reinterpret_cast<void*>(at), stop - at, 8, 0);
        const bool held = (mi.perm & Perm_Rw) != Perm_Rw || (mi.attr & MemAttr_IsBorrowed);
        const bool mapped = (mi.attr & (MemAttr_IsDeviceMapped | MemAttr_IsIpcMapped)) != 0;
        if (held || (mapped && at < low_end)) {
            bad++;
            if (report && bad <= 12)
                say("[exit] heap +0x%llx size 0x%llx still held: type 0x%x perm %u attr 0x%x",
                    (unsigned long long)(at - u64(envGetHeapOverrideAddr())), (unsigned long long)(stop - at), mi.type & 0xFF,
                    mi.perm, mi.attr);
        }
        at = mi.addr + mi.size;
    }
    // this program's own data pages: the loader must be able to unmap them
    for (at = u64(&__bss_start__) & ~0xFFFull; at < u64(&__bss_end__);) {
        MemoryInfo mi{};
        u32 page = 0;
        if (R_FAILED(svcQueryMemory(&mi, &page, at)) || !mi.size) break;
        if (mi.attr & (MemAttr_IsBorrowed | MemAttr_IsIpcMapped | MemAttr_IsDeviceMapped)) {
            // (the guard thread's stack is one of them until the very end)
            if (at + mi.size <= u64(guard_stack) || at >= u64(guard_stack) + sizeof guard_stack) {
                bad++;
                if (report) say("[exit] program data +0x%llx still held: attr 0x%x", (unsigned long long)(at - u64(&__bss_start__)), mi.attr);
            }
        }
        at = mi.addr + mi.size;
    }
    return bad;
}

[[noreturn]] void leave_on_main(const char* reason) {
    if (g_leaving.exchange(true)) {  // a fault inside the teardown itself
        say("[exit] stopped again during the teardown (%s): ending the process", reason);
        svcExitProcess();
        for (;;) {}
    }
    yexp::hud::stop();  // (swhd-base) the load overlay's sampler threads end
    yexp::load_boost_stop();  // (swhd-base port) the CPU boost mode back to Normal first, so that
    yexp::gpu_clock_restore();  // the GPU clock put back is the last clock write
    log_flush();
    say("[exit] leaving: %s (frame %llu)", reason, (unsigned long long)render::frame_count());
    if (pgo::training()) pgo::dump_now("the way out");  // (swhd-base port) a SCBL_PGO=GEN build's counters, before the pause
    // (yexp30fix) the end record for nxremote, while every service still runs (the teardown below closes files)
    const std::string id = YEXP_DEV_TOOLS ? fresh::arg_value(g_args, "--remote-id") : std::string();  // agent: dev builds
    const std::string unchecked = yexp::goal_problems();  // (goal stops) a goal word or clause that was never checked
    if (!unchecked.empty()) say("[yexp] goal: BAD %s", unchecked.c_str());
    const char* const status = fresh::status_of(reason, !unchecked.empty());
    if (!id.empty()) {
        mkdir("sdmc:/switch/nxremote", 0777);
        const std::string rec = fresh::format_record(uint64_t(time(nullptr)), id, fresh::arm_of(g_args), fresh::build_of(g_args),
                                                     status, 0, yexp::run_dir());
        // append; a file system that refuses the append mode (the rig's emulator: errno 13) gets the old lines rewritten
        FILE* f = fopen(fresh::kLastTxt, "a");
        const int append_errno = f ? 0 : errno;
        if (!f) {
            std::string old;
            if (FILE* r = fopen(fresh::kLastTxt, "rb")) {
                char buf[4096];
                for (size_t n; (n = fread(buf, 1, sizeof buf, r)) > 0 && old.size() < (1u << 20);) old.append(buf, n);
                fclose(r);
            }
            if ((f = fopen(fresh::kLastTxt, "wb"))) {
                fwrite(old.data(), 1, old.size(), f);
                say("[exit] last.txt: append refused (errno %d), %zu old bytes rewritten", append_errno, old.size());
            }
        }
        if (f) {
            fwrite(rec.data(), 1, rec.size(), f);
            fclose(f);
            say("[exit] last.txt: %.*s", int(rec.size() - 1), rec.c_str());
        } else {
            say("[exit] last.txt: could not open %s (errno %d)", fresh::kLastTxt, errno);
        }
        fsdevCommitDevice("sdmc");
    }
    // (base/p8; review: after the end record, so a hang or fault here still leaves it) the hitch sampler's writer
    // finishes (3 s at most); the stream-out kernel table; the invalidate callers
    if (!strstr(reason, "fault") && !strstr(reason, "crash")) {
        yexp_exit_reports();
        log_flush();
    }
    // (yexp30fix) the way home: a fresh process (yexp_fresh.h) or the old next load. appletRestartProgram is asked HERE,
    // while every service still runs, as NativeU does: on the console (run b9de753e) the call made after the teardown
    // below (window, GPU driver, heap closed; threads paused) never came back. After a good call the teardown goes on
    // and the process leaves with the kit's exit sentinel as its next load (am may end it sooner: also fine).
    const bool dry = fresh::word_on(getenv("YEXP_FRESH_DRYRUN"));
    fresh::ExitIn in;
    in.remote = !g_next.empty();
    in.has_next_load = envHasNextLoad() || dry;
    in.word = fresh::words_on(getenv(fresh::kWord), getenv(fresh::kNativeUWord));
    in.kit = fresh::has_arg(g_args, fresh::kKitArg) && (dry || fresh::loader_is_kit(envGetLoaderInfo(), envGetLoaderInfoSize()));
    in.applet_type = int(appletGetAppletType());
    const fresh::ExitPlan plan = fresh::decide(in);
    say("[exit] way home: %s (agent %s, next-load %d, word %d, kit %d, applet type %d%s)", plan.why,
        g_next.empty() ? "-" : g_next.c_str(), int(in.has_next_load), int(in.word), int(in.kit), in.applet_type,
        dry ? ", DRY RUN" : "");
    Result next_rc = 0;
    const char* next = "(the loader's own)";
    bool restarted = false;
    if (plan.how == fresh::Exit::restart) {
        const std::string param = fresh::restart_param(id, status);
        if (dry) {
            say("[exit] fresh restart asked (dry run): appletRestartProgram(%zu B \"%s\"), next load %s", param.size(),
                param.c_str(), fresh::kExitNro);
        } else {
            next = fresh::kExitNro;
            next_rc = envSetNextLoad(next, next);
            say("[exit] fresh restart asked: appletRestartProgram(%zu B), next load %s (0x%x)", param.size(), next, next_rc);
            log_flush();
            fsdevCommitDevice("sdmc");
            const Result rc = appletRestartProgram(param.data(), param.size());
            restarted = R_SUCCEEDED(rc);
            if (restarted)
                say("[exit] fresh restart rc 0x0: the teardown goes on, then the kit ends this process and am starts the agent fresh");
            else
                say("[exit] fresh restart FAILED rc 0x%x: the old next load at the end", rc);
        }
    }

    static Thread guard;
    static bool guarded = false;
    if (R_SUCCEEDED(__real_threadCreate(&guard, guard_main, nullptr, guard_stack, sizeof guard_stack, 0x2B, -2)))
        guarded = R_SUCCEEDED(threadStart(&guard));

    // Nobody may be paused inside malloc: it is needed below. The lock is taken here and never given back: a thread that
    // waits for it while it is paused would be handed it by the unlock, and the next free (nvExit's, of its transfer memory)
    // would then wait for ever (runs a-noenv, a-exit2). It is recursive, so this thread goes on using malloc.
    // (Bounded: a crashed thread may hold it for ever; the guard above ends the process then.)
    __malloc_lock(_REENT);
    int paused = 0, gone = 0;
    for (const Known& k : g_known)  // (read without its lock, for the same reason; nobody else runs in a moment)
        if (k.t) R_SUCCEEDED(svcSetThreadActivity(k.handle, ThreadActivity_Paused)) ? paused++ : gone++;
    for (const Known& k : g_known)  // (one that was made while the first round ran)
        if (k.t) svcSetThreadActivity(k.handle, ThreadActivity_Paused);
    say("[exit] %d threads paused, %d had ended", paused, gone);
    say_threads("now");

    // the services that hold memory of ours (their paused users never run again: their locks do not matter any more)
    audoutStopAudioOut();
    for (int i = 0; i < 8; i++) audoutExit();
    say("[exit] audio closed");
    mutexInit(&nwindowGetDefault()->mutex);
    __nx_win_exit();
    say("[exit] window closed");
    for (int i = 0; i < 32; i++) {
        nvFenceExit();
        nvMapExit();
        nvGpuExit();
    }
    say("[exit] GPU objects closed");
    for (int i = 0; i < 32; i++) nvExit();
    say("[exit] GPU driver closed");

    const Result mem_rc = core_switch::release_memory();
    // (swhd-base port) YEXP_CODE_BLOCKS: the loader's copy of the text aliased back (hbloader unmaps it from there)
    // (review 1) the guard thread runs from the text too: paused while the text is swapped back
    if (yexp::code_blocks_moved()) {
        if (guarded && R_FAILED(svcSetThreadActivity(guard.handle, ThreadActivity_Paused))) {
            say("[exit] code blocks: the guard thread could not be paused: ending the process");
            svcExitProcess();
        }
        const unsigned cb_rc = yexp::code_blocks_release();
        if (guarded) svcSetThreadActivity(guard.handle, ThreadActivity_Runnable);
        if (cb_rc) {
            say("[exit] code blocks: the text could not go back to the loader's copy (0x%x): ending the process", cb_rc);
            svcExitProcess();
            for (;;) {}
        }
        say("[exit] code blocks: the text is back on the loader's copy");
    }
    int stacks = 0, stacks_bad = 0;
    for (Known& k : g_known) {
        if (!k.t) continue;
        MemoryInfo mi{};
        u32 page = 0;
        if (R_SUCCEEDED(svcQueryMemory(&mi, &page, u64(k.mirror))) && mi.addr == u64(k.mirror) &&
            (mi.type & 0xFF) == MemType_MappedMemory && R_SUCCEEDED(svcUnmapMemory(k.mirror, k.mem, mi.size)))
            stacks++;
        else
            stacks_bad++;
        svcCloseHandle(k.handle);
        k.t = nullptr;
    }
    int held = check_heap(false);
    for (int i = 0; i < 60 && held; i++) {  // (the GPU driver lets go of its mappings a little later)
        svcSleepThread(50'000'000ll);
        held = check_heap(false);
    }
    if (held) check_heap(true);
    say("[exit] guest memory given back (0x%x), %d thread stacks unmapped, %d not; heap ranges still held: %d", mem_rc, stacks,
        stacks_bad, held);

    // the files: also those of paused threads, which would keep them open (and locked) in the next program's time
    const int log_fd = fileno(stderr);
    int files = 0;
    for (int fd = 3; fd < 1024; fd++)
        if (fd != log_fd && close(fd) == 0) files++;
    if (held || R_FAILED(mem_rc)) {
        say("[exit] %d files closed; the next program could not use this heap: ending the process (home menu)", files);
        close(log_fd);
        svcExitProcess();
        for (;;) {}
    }
    if (!restarted && plan.how != fresh::Exit::none) {  // the old next load; after a restart the kit's sentinel is set
        next = g_next.c_str();
        next_rc = envSetNextLoad(next, next);
    }
    say("[exit] %d files closed; next program: %s (0x%x). Returning to the loader.", files, next, next_rc);
    close(log_fd);
    g_left.store(true);
    if (guarded) {
        threadWaitForExit(&guard);
        __real_threadClose(&guard);
    }
    __appExit();
    __nx_exit(0, envGetExitFuncPtr());
}
}  // namespace

extern "C" Result __wrap_threadCreate(Thread* t, ThreadFunc entry, void* arg, void* stack, size_t size, int prio, int cpu) {
    const Result rc = __real_threadCreate(t, entry, arg, stack, size, prio, cpu);
    if (R_SUCCEEDED(rc)) {
        mutexLock(&g_known_mutex);
        for (Known& k : g_known)
            if (!k.t) {
                k = {t, t->handle, t->stack_mirror, t->stack_mem};
                break;
            }
        mutexUnlock(&g_known_mutex);
    }
    return rc;
}
extern "C" Result __wrap_threadClose(Thread* t) {
    const Handle h = t->handle;
    // (out of the list first: a new thread may get the same Thread or handle at once)
    mutexLock(&g_known_mutex);
    for (Known& k : g_known)
        if (k.t == t && k.handle == h) k.t = nullptr;
    mutexUnlock(&g_known_mutex);
    return __real_threadClose(t);
}
// libnx waits here for ever for a service to let go of the memory lent to it (nvExit): 1 s, then the heap check decides
extern "C" Result __wrap_tmemWaitForPermission(TransferMemory* t, Permission perm) {
    MemoryInfo m{};
    u32 page = 0;
    if ((t->perm & perm) == perm) return 0;
    for (int i = 0; i < 100; i++) {
        const Result rc = svcQueryMemory(&m, &page, u64(t->src_addr));
        if (R_FAILED(rc) || (m.perm & perm) == perm) return rc;
        svcSleepThread(10'000'000ll);
    }
    say("[exit] a service keeps its transfer memory: %p, size 0x%zx, perm %u attr 0x%x", t->src_addr, t->size, m.perm, m.attr);
    return 0;
}
// exit(), _Exit() and a return from main from anywhere
extern "C" void NX_NORETURN __libnx_exit(int rc) {
    char why[40];
    snprintf(why, sizeof why, "exit(%d)", rc);
    yexp::leave(why);
}

namespace yexp {
void set_next_load(const std::string& nro) {
    if (YEXP_DEV_TOOLS) g_next = nro;  // the remote-test agent to go back to: development builds only
}
void set_launch_args(const std::vector<std::string>& args) { g_args = args; }

void request_exit(const char* reason) {
    static std::atomic<bool> taken{false};
    if (taken.exchange(true)) return;
    snprintf(g_reason_text, sizeof g_reason_text, "%s", reason);
    g_reason.store(g_reason_text, std::memory_order_release);
}
bool exit_requested() { return g_reason.load(std::memory_order_acquire) != nullptr; }

[[noreturn]] void leave(const char* reason) {
    if (on_main_thread()) {
        const char* first = g_reason.load(std::memory_order_acquire);
        leave_on_main(first ? first : reason);
    }
    request_exit(reason);
    // the main thread takes it from its loop; one that never gets there leaves only the end of the process
    for (int i = 0; i < 300; i++) svcSleepThread(100'000'000ll);
    say("[exit] the main thread does not answer: ending the process");
    svcExitProcess();
    for (;;) {}
}

// the player's way out (platform/input_switch.cpp, on the main thread: it works while the game or the renderer hangs):
// L + R + Plus + Minus for 1 s, or Plus + Minus for 2 s. `held` is the controllers' raw button mask, before any mapping. A
// button that slips (or a late poll) for up to 0.4 s does not start the count again. (yexp30fix: run 3 on the console
// logged two Plus + Minus holds of 2.6 and 2.8 s against the 3 s it needed, with no word on the screen during play: the
// time is now 2 s, the overlay says how to leave all the time and counts down while the buttons are held.)
namespace {
keys::Chord g_exit_chords[] = {
    {"L + R + Plus + Minus", HidNpadButton_L | HidNpadButton_R | HidNpadButton_Plus | HidNpadButton_Minus, 1'000'000'000ull,
     400'000'000ull},
    {"Plus + Minus", HidNpadButton_Plus | HidNpadButton_Minus, 2'000'000'000ull, 400'000'000ull}};
std::atomic<uint32_t> g_exit_left_ms{0};  // the overlay's count down (0: no chord held)
// YEXP_SHOT_CHORD (developer builds: on unless "0"; player builds: none): ZL + ZR + Plus held 0.5 s -> the next presented frame as shot-<frame>.png
// in the run folder (gfx/deko/capture.cpp, the YEXP_SHOT_AT_S path; g_shot_second = kUserShot names it)
keys::Chord g_shot_chord{"ZL + ZR + Plus", HidNpadButton_ZL | HidNpadButton_ZR | HidNpadButton_Plus, 500'000'000ull,
                         200'000'000ull};
void shot_buttons(uint64_t held, uint64_t now) {
    // dev-only (12-29): a player build (YEXP_DEV_TOOLS=OFF) never reads the word and has no chord
    static const bool on = YEXP_DEV_TOOLS ? keys::shot_chord_on(getenv("YEXP_SHOT_CHORD")) : false;
    if (!on) return;
    if (g_shot_chord.step(keys::shot_chord_input(held, HidNpadButton_Minus), now) != keys::Chord::kFired) return;
    int idle = -1;
    if (!g_shot_second.compare_exchange_strong(idle, keys::kUserShot)) {
        LOG("[shot] user chord: a picture is still pending, this one skipped");
        return;
    }
    LOG("[shot] user chord held: the next presented frame (now frame %llu)", (unsigned long long)render::frame_count());
    gfxsw::request_pictures();
}
}  // namespace
void exit_buttons(uint64_t held) {
    const u64 now = armTicksToNs(armGetSystemTick());
    {  // a host loop that did not poll for a while (it polls every ~5 ms) would make a hold look let go: say so
        static u64 prev = 0;
        if (prev && now - prev > 150'000'000ull)
            LOG("[yexp] input: no poll for %llu ms", (unsigned long long)((now - prev) / 1000000));
        prev = now;
    }
    mode_toggle_buttons(held, now);  // yexp_level30_switch.cpp
    if (exit_requested()) return;
    shot_buttons(held, now);
    uint32_t left = 0;
    for (keys::Chord& h : g_exit_chords) {
        const uint64_t was_ns = h.held_ns();
        switch (h.step(held, now)) {
            case keys::Chord::kDown: say("[yexp] exit buttons down: %s", h.name); break;
            case keys::Chord::kLetGo:
                say("[yexp] exit buttons let go after %llu ms: %s", (unsigned long long)(was_ns / 1000000), h.name);
                break;
            case keys::Chord::kFired:
                say("[yexp] exit chord: %s held", h.name);
                g_exit_left_ms = 0;
                request_exit("exit chord");
                return;
            case keys::Chord::kNone: break;
        }
        if (h.held()) {
            const uint32_t ms = uint32_t(h.left_ns() / 1000000) + 1;
            left = left ? std::min(left, ms) : ms;
        }
    }
    g_exit_left_ms = left;
}
// the overlay's lines under the FPS line (gfx/deko/backend.cpp draw_fps, render thread)
void overlay_lines(std::vector<std::string>& lines) {
    if (!lines.empty()) mode_overlay(lines.front());
    char b[64];
    if (const uint32_t ms = g_exit_left_ms.load(std::memory_order_relaxed)) {
        snprintf(b, sizeof b, "EXIT IN %.1f S - KEEP HOLDING", ms / 1000.0);
        lines.push_back(b);
    } else if (!exit_requested()) {
        lines.push_back("EXIT: HOLD PLUS+MINUS 2 S");
    }
    mode_overlay_hint(lines);
}
bool exit_shown() { return exit_requested(); }  // the overlay's "EXITING..." (gfx/deko/backend.cpp)
// YEXP_TEST_KEYS=<second>:<hid button mask, hex>,...: each held 1.5 s, as if on the controller (rig tests only)
uint64_t test_buttons() {
    static const std::vector<std::pair<double, uint64_t>> keys = [] {
        std::vector<std::pair<double, uint64_t>> v;
        for (const char* e = getenv("YEXP_TEST_KEYS"); e && *e;) {
            char* end = nullptr;
            const double at = strtod(e, &end);
            if (end == e || *end != ':') break;
            const char* mask = end + 1;
            v.push_back({at, strtoull(mask, &end, 16)});
            e = *end == ',' ? end + 1 : end;
        }
        return v;
    }();
    if (keys.empty()) return 0;
    static const u64 start = armGetSystemTick();
    static uint64_t last = 0;
    const double t = double(armTicksToNs(armGetSystemTick() - start)) / 1e9;
    uint64_t held = 0;
    for (const auto& k : keys)
        if (t >= k.first && t < k.first + 1.5) held |= k.second;
    if (held != last) LOG("[yexp] test keys at %.1f s: 0x%llx", t, (unsigned long long)(last = held));
    return held;
}

// YEXP_EXIT_AFTER_FILE=<part of a path> (unattended tests, yexp30fix): YEXP_EXIT_AFTER_S counts from the first open of a
// file whose path holds it (a level: "stage/map008") instead of from the start, so the time is play time whatever the
// boot and the menus took. hle/fs.cpp calls this at every open.
namespace {
std::atomic<int64_t> g_exit_file_ns{0};  // steady clock ns of that open (0: not yet)
std::atomic<uint64_t> g_goal_pictures{0};  // (goal stops) route and timed pictures written
}
void goal_picture_written() { g_goal_pictures.fetch_add(1); }
bool goal_counting() {
    static const char* const part = getenv("YEXP_EXIT_AFTER_FILE");
    return goal::counting(part, g_exit_file_ns.load(std::memory_order_relaxed));
}

#if YEXP_DEV_TOOLS
}  // namespace yexp
namespace gfxdk {
bool shcap_goal_value(const std::string& name, uint64_t& v, bool& relative);  // (yshgather2) gfx/deko/shcap_dk.cpp
}
namespace yexp {
#endif
namespace {
// (goal stops) YEXP_EXIT_WHEN / YEXP_EXIT_FAIL_WHEN (yexp_goal.h). Developer builds only. -> true once: leave
// (a player build has neither the route nor the stats units: nothing here may name them)
#if YEXP_DEV_TOOLS
goal::Goal& the_goal() {
    static goal::Goal g = [] {
        goal::Goal q;
        const auto word = [&q](const char* name, std::vector<goal::Clause>& out) {
            const char* e = getenv(name);
            if (!q.load(name, e, out)) LOG("[yexp] goal: BAD word, nothing of it is checked: %s=%s", name, e);
            else if (!out.empty()) LOG("[yexp] goal: %s=%s", name, e);
        };
        word("YEXP_EXIT_WHEN", q.when);
        word("YEXP_EXIT_FAIL_WHEN", q.fail);
        // (a test queue looks for this line in the NRO: which pictures YEXP_EXIT_WHEN=shots>=N counts)
        if (!q.empty()) LOG("[yexp] goal: shots count pictures asked for from the counting point on");
        return q;
    }();
    return g;
}
#endif
bool goal_reached(double play) {
#if YEXP_DEV_TOOLS
    goal::Goal& g = the_goal();
    if (g.empty()) return false;
    std::string why;
    const goal::Result r = g.step(
        play,
        [](const std::string& name, uint64_t& v, bool& relative) {
            relative = name == "shots" || name == "level_swaps";
            if (name == "shots") return v = g_goal_pictures.load(), true;
            if (name == "level_swaps") return route_since_mark("level", v);
            if (name.compare(0, 6, "shcap_") == 0) return gfxdk::shcap_goal_value(name, v, relative);  // (yshgather2)
            return counter_value(name, v);
        },
        why);
    if (r == goal::Result::none) return false;
    LOG("[yexp] goal: %s after %.1f s: %s", r == goal::Result::met ? "met" : "FAIL", play, why.c_str());
    yexp_unimpl_dump();
    request_exit(r == goal::Result::met ? "YEXP_EXIT_WHEN" : "YEXP_EXIT_FAIL_WHEN");
    return true;
#else
    (void)play;
    return false;
#endif
}
}
std::string goal_problems() {  // for the end record (leave_on_main)
#if YEXP_DEV_TOOLS
    return the_goal().problems();
#else
    return {};
#endif
}
void exit_file_open(const std::string& path) {
    static const char* const part = getenv("YEXP_EXIT_AFTER_FILE");
    if (!part || !*part || g_exit_file_ns.load(std::memory_order_relaxed) || path.find(part) == std::string::npos) return;
    const int64_t ns = std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
    g_exit_file_ns = ns ? ns : 1;
    LOG("[yexp] run control: %s opened, the exit time counts from here", path.c_str());
}

bool main_loop_tick() {
    using Clock = std::chrono::steady_clock;
    struct State {
        Clock::time_point start = Clock::now(), change = start;
        uint64_t frame = 0;
        double exit_after = 0, watchdog = 0;
        std::vector<int> shots;
        State() {
            if (const char* e = getenv("YEXP_EXIT_AFTER_S")) exit_after = atof(e);
            if (const char* e = getenv("YEXP_WATCHDOG_S")) watchdog = atof(e);
            for (const char* e = getenv("YEXP_SHOT_AT_S"); e && *e;) {
                char* end = nullptr;
                const long s = strtol(e, &end, 10);
                if (end == e) break;
                if (s > 0 && s < 1000) shots.push_back(int(s));
                e = *end == ',' ? end + 1 : end;
            }
            const char* f = getenv("YEXP_EXIT_AFTER_FILE");
            LOG("[yexp] run control: exit after %.0f s%s%s, watchdog %.0f s, %zu pictures by time (0 = off)", exit_after,
                f && *f ? " from the first open of " : "", f && *f ? f : "", watchdog, shots.size());
        }
    };
    static State s;
    const auto now = Clock::now();
    static const auto stop=[] {const auto* e=getenv("PMCS_PORT_SWAPS");return e?strtoull(e,nullptr,10):0ull;}();
    labframes::health();
    if constexpr (labframes::kOn) {
        if(!exit_requested() && stop && labframes::port.load() && labframes::swap.load()>=labframes::port.load()+stop) {
            LOG("[lab] port window complete target=%llu",stop);
            yexp_unimpl_dump();
            request_exit("PMCS_PORT_COMPLETE");
        }
    }
    if (exit_requested()) {  // for the picture that says so, and the shader cache writer (it gathers for 1 s)
        static const auto since = now;
        static const bool flushed=(labframes::finish(),true); (void)flushed;
        const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - since).count();
        return export_finished(ms) && ms >= 1300;
    }
    const double t = std::chrono::duration<double>(now - s.start).count();
    if (!s.shots.empty() && t >= s.shots.front()) {
        g_shot_second.store(s.shots.front());
        LOG("[yexp] picture at %d s asked for", s.shots.front());
        gfxsw::request_pictures();
        s.shots.erase(s.shots.begin());
    }
    if (const uint64_t f = render::frame_count(); f != s.frame) {
        s.frame = f;
        s.change = now;
    }
    if (s.watchdog > 0 && std::chrono::duration<double>(now - s.change).count() >= s.watchdog) {
        LOG("[yexp] watchdog: no frame for %.0f s (frame %llu)", s.watchdog, (unsigned long long)s.frame);
        threads::dump_state();
        request_exit("watchdog: no frame");
        return true;
    }
    static const bool from_file = [] { const char* f = getenv("YEXP_EXIT_AFTER_FILE"); return f && *f; }();
    double play = t;
    if (from_file) {
        const int64_t at = g_exit_file_ns.load(std::memory_order_relaxed);
        play = at ? double(std::chrono::duration_cast<std::chrono::nanoseconds>(now.time_since_epoch()).count() - at) / 1e9 : -1;
    }
    if (goal_reached(play)) return false;  // the next tick leaves, as for the timed exit below
    if (s.exit_after > 0 && play >= s.exit_after) {
        LOG("[yexp] run control: %.1f s %s: leaving the way the exit chord does", play, from_file ? "of play" : "since the start");
        // (swhd-base shared1) with PMCS_PORT_SWAPS the time is the hard cap: say that the swap window did not complete
        if constexpr (labframes::kOn) {
            if (stop) LOG("[lab] hard cap before the port window: port mark %s, swap %llu (PMCS_PORT_SWAPS=%llu)",
                          labframes::port.load() ? "seen" : "NOT seen", (unsigned long long)labframes::swap.load(), stop);
        }
        yexp_unimpl_dump();
        request_exit("YEXP_EXIT_AFTER_S");
        return false;  // the next tick takes the exit_requested() branch above, as the chord does: the exit export
                       // (shader sources, yexp-manifest.txt) and the cache writer's last second are waited for
    }
    return false;
}
}  // namespace yexp
#endif
