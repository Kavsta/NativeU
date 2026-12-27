// nxpadref (2026-12-23): stall watchdog, on-screen state and log sync for the Switch NRO (see nx/watchdog.h).
#include "nx/watchdog.h"
#include "nx/nx_platform.h"
#include "nx/overlay_text.h"
#include "nx/sdl_nx.h"
#include "nx/thread_plan.h"
#include "runtime/load_block.h"
#include "runtime/machine.h"
#include "runtime/pad_read_stats.h"
#include "runtime/thread_dump_request.h"

#include <switch.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include "nx/cpu_test_clock.h"
#include "nx/gpu_test_clock.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>

namespace nwii::nx {
namespace {

std::atomic<const char*> g_stage{"start"};
std::atomic<uint64_t> g_stage_tick{0};
std::atomic<uint64_t> g_executed{0};
const runtime::Machine* g_machine = nullptr;
Thread g_wd_thread, g_sync_thread;
bool g_started = false;
std::atomic<bool> g_stop{false};
bool g_wd_running = false, g_sync_running = false, g_hooked = false;

// Sleep up to `ns` in 25 ms slices; false = shutdown was requested (the thread must return).
bool sleep_unless_stopped(int64_t ns) {
    return watchdog::sleep_unless_stopped(g_stop, ns, 25'000'000ll, [](int64_t n) { svcSleepThread(n); });
}

uint64_t now_ms() { return armTicksToNs(armGetSystemTick()) / 1'000'000ull; }

uint64_t thread_ms(Handle h) {
    u64 v = 0;
    if (h == INVALID_HANDLE || R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCount, h, ~0ull))) return 0;
    return v * 1000 / armGetSystemTickFreq();
}

uint64_t module_base() {
    MemoryInfo mi{};
    u32 pi = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, reinterpret_cast<u64>(&module_base)))) return mi.addr;
    return 0;
}

// Host PC + LR of a thread (paused for the read); "pc-base" is the .elf address for nm / addr2line.
void host_pc(Handle h, uint64_t base, char* out, size_t n) {
    if (h == INVALID_HANDLE || h == 0) { std::snprintf(out, n, "n/a"); return; }
    if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) { std::snprintf(out, n, "pause-failed"); return; }
    ThreadContext ctx;
    const Result rc = svcGetThreadContext3(&ctx, h);
    svcSetThreadActivity(h, ThreadActivity_Runnable);
    if (R_FAILED(rc)) { std::snprintf(out, n, "ctx-failed rc=0x%x", rc); return; }
    std::snprintf(out, n, "elf_pc=0x%llx elf_lr=0x%llx", static_cast<unsigned long long>(ctx.pc.x - base),
                  static_cast<unsigned long long>(ctx.lr - base));
}

void write_dump(const watchdog::Detector& d, uint64_t t, uint64_t presents) {
    static const uint64_t base = module_base();
    const Handle gh = guest_thread_handle(), rh = render_thread_handle();
    char gpc[96], rpc[96];
    host_pc(gh, base, gpc, sizeof gpc);
    host_pc(rh, base, rpc, sizeof rpc);
    const uint64_t stage_age = t - armTicksToNs(g_stage_tick.load()) / 1'000'000ull;
    std::ostringstream os;
    os << "=== WATCHDOG stall episode=" << d.episodes << " dump=" << d.dumps << " no_present_ms=" << d.since_progress_ms(t)
       << " presents=" << presents << " loop_stage=" << g_stage.load() << " stage_age_ms=" << stage_age
       << " executed=" << g_executed.load() << "\n";
    os << "HOST guest " << gpc << " cpu_ms=" << thread_ms(gh) << "\n";
    os << "HOST render " << rpc << " cpu_ms=" << thread_ms(rh) << "\n";
    if (g_machine != nullptr) {
        os << "STARVE-GUARD grants=" << g_machine->starve_guard_grants() << " coop_guest_ms="
           << g_machine->coop_guest_ns() / 1'000'000ull << "\n";
        // Guest scheduler state: never walked from this thread (the scheduler mutates threads_ / the callback deque
        // meanwhile). The scheduler writes it at its next loop turn; append_guest_dump() adds it to watchdog.txt.
        runtime::thread_dump_mailbox().request();
        os << "GUEST threads: requested (appended below as 'WATCHDOG guest threads' once the scheduler runs)\n";
    }
    const std::string text = os.str();
    mkdir("sdmc:/nxport", 0777);
    if (FILE* f = std::fopen("sdmc:/nxport/watchdog.txt", "a")) {
        std::fwrite(text.data(), 1, text.size(), f);
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
    boot_markf("WATCHDOG stall %llu ms presents=%llu stage=%s (sdmc:/nxport/watchdog.txt)",
               static_cast<unsigned long long>(d.since_progress_ms(t)), static_cast<unsigned long long>(presents),
               g_stage.load());
}

// nxreview: the guest thread dump the scheduler produced for a request above (watchdog thread, every tick).
void append_guest_dump(uint64_t episode) {
    static uint64_t seen = 0;
    std::string text;
    if (!runtime::thread_dump_mailbox().take(seen, text)) return;
    if (FILE* f = std::fopen("sdmc:/nxport/watchdog.txt", "a")) {
        std::fprintf(f, "=== WATCHDOG guest threads (episode %llu)\n", static_cast<unsigned long long>(episode));
        std::fwrite(text.data(), 1, text.size(), f);
        std::fflush(f);
        fsync(fileno(f));
        std::fclose(f);
    }
}

void update_overlay(const watchdog::Detector& d, uint64_t t, uint64_t presents) {
    static uint64_t last_t = 0, last_p = 0, last_x = 0;
    static double fps = 0, mips = 0;
    if (last_t != 0 && t > last_t + 900) {
        fps = double(presents - last_p) * 1000.0 / double(t - last_t);
        mips = double(g_executed.load() - last_x) / 1000.0 / double(t - last_t);
        last_t = t; last_p = presents; last_x = g_executed.load();
    } else if (last_t == 0) {
        last_t = t; last_p = presents; last_x = g_executed.load();
    }
    const NxPadActivity pa = nx_sdl_pad_activity();
    auto& gc = runtime::pad_stats::counters();
    char line[overlay::kCols + 8];
    std::snprintf(line, sizeof line, "PAD hid=%04llX chg=%llu | GAME vpad=%08X reads=%llu press=%llu kpad=%llu",
                  static_cast<unsigned long long>(pa.buttons & 0xFFFF), static_cast<unsigned long long>(pa.changes),
                  gc.vpad_last_held.load(std::memory_order_relaxed),
                  static_cast<unsigned long long>(gc.vpad_reads.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(gc.vpad_trigger.load(std::memory_order_relaxed)),
                  static_cast<unsigned long long>(gc.kpad_reads.load(std::memory_order_relaxed)));
    {
#ifndef NWIIU_NX_BUILD_TAG
#define NWIIU_NX_BUILD_TAG ""
#endif
        // best7x: "<build tag> <entry>" (NWIIU_NX_ENTRY from the hbmenu entry's env overlay, e.g. "sync")
        static char tag[64] = {};
        if (tag[0] == '\0') {
            const char* e = std::getenv("NWIIU_NX_ENTRY");
            int k = std::snprintf(tag, sizeof tag, "%s%s%s", NWIIU_NX_BUILD_TAG, (e && *e) ? " " : "", (e && *e) ? e : "");
            // best7x: a GPU clock test run says so on screen
            if (const uint32_t mhz = gputest::parse_mhz(std::getenv("NWIIU_NX_GPU_TEST_MHZ")); mhz != 0 && k > 0 &&
                static_cast<size_t>(k) < sizeof tag)
                std::snprintf(tag + k, sizeof tag - k, " GPU TEST %u MHz", static_cast<unsigned>(mhz));
            k = static_cast<int>(std::strlen(tag));  // nxcpuclk
            if (const uint32_t mhz = cputest::parse_mhz(std::getenv("NWIIU_NX_CPU_TEST_MHZ")); mhz != 0 && k > 0 &&
                static_cast<size_t>(k) < sizeof tag)
                std::snprintf(tag + k, sizeof tag - k, " CPU TEST %u MHz", static_cast<unsigned>(mhz));
            if (tag[0] == '\0') std::snprintf(tag, sizeof tag, "?");
        }
        char tl[overlay::kCols + 8];
        overlay::tagged(tl, sizeof tl, tag, line);
        overlay::store().set(0, tl);
    }
    std::snprintf(line, sizeof line, "present=%llu fps=%.1f last=%.1fs ago | loop=%s %.1fs | guest %.1f Minstr/s",
                  static_cast<unsigned long long>(presents), fps, double(d.since_progress_ms(t)) / 1000.0, g_stage.load(),
                  double(t - armTicksToNs(g_stage_tick.load()) / 1'000'000ull) / 1000.0, mips);
    overlay::store().set(1, line);
    std::snprintf(line, sizeof line, "files opened=%llu | starve-guard grants=%llu | t=%llus",
                  static_cast<unsigned long long>(runtime::loadblock::open_feed().distinct()),
                  static_cast<unsigned long long>(g_machine ? g_machine->starve_guard_grants() : 0),
                  static_cast<unsigned long long>(t / 1000));
    overlay::store().set(2, line);
    if (d.stalled)
        std::snprintf(line, sizeof line, "! STALL %.1fs (episode %llu): watchdog.txt has thread dumps",
                      double(d.since_progress_ms(t)) / 1000.0, static_cast<unsigned long long>(d.episodes));
    else if (d.episodes != 0)
        std::snprintf(line, sizeof line, "stalls so far: %llu (recovered) - see watchdog.txt",
                      static_cast<unsigned long long>(d.episodes));
    else
        std::snprintf(line, sizeof line, "no stall (watchdog %llu ms)", static_cast<unsigned long long>(d.stall_ms));
    overlay::store().set(3, line);
}

void wd_main(void* arg) {
    auto* d = static_cast<watchdog::Detector*>(arg);
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 0x4);
    while (sleep_unless_stopped(250'000'000ll)) {
        const uint64_t t = now_ms();
        const uint64_t presents = nx_sdl_presents();
        const auto ev = d->step(t, presents);
        if (ev == watchdog::Detector::Event::dump) write_dump(*d, t, presents);
        append_guest_dump(d->episodes);
        if (ev == watchdog::Detector::Event::recovered)
            boot_markf("WATCHDOG recovered presents=%llu episode=%llu", static_cast<unsigned long long>(presents),
                       static_cast<unsigned long long>(d->episodes));
        if (overlay::enabled()) update_overlay(*d, t, presents);
    }
}

void sync_main(void*) {
    svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 0x4);
    while (sleep_unless_stopped(1'000'000'000ll)) {
        log_sync();
    }
}

AppletHookCookie g_hook_cookie;
void applet_hook(AppletHookType type, void*) {
    // HOME pressed / focus lost / exit asked: commit the logs now (the USER often closes the app right after).
    if (type == AppletHookType_OnFocusState || type == AppletHookType_OnExitRequest ||
        type == AppletHookType_OnOperationMode)
        log_sync();
}

}  // namespace

void watchdog_beat(const char* stage, uint64_t executed) {
    g_stage.store(stage, std::memory_order_relaxed);
    g_stage_tick.store(armGetSystemTick(), std::memory_order_relaxed);
    if (executed != 0) g_executed.store(executed, std::memory_order_relaxed);
}

void watchdog_start(const void* machine) {
    if (g_started) return;
    g_started = true;
    g_machine = static_cast<const runtime::Machine*>(machine);
    g_stage_tick.store(armGetSystemTick());
    g_stop.store(false);
    appletHook(&g_hook_cookie, applet_hook, nullptr);
    g_hooked = true;
    // Sync thread: below the audio pump, above workers/loaders; sleeps 1 s between syncs.
    if (R_SUCCEEDED(threadCreate(&g_sync_thread, sync_main, nullptr, nullptr, 0x8000, 0x2D, 2)))
        g_sync_running = R_SUCCEEDED(threadStart(&g_sync_thread));
    if (g_sync_running) log_sync_thread_started();
    auto* d = new watchdog::Detector;
    d->stall_ms = watchdog::stall_ms_from(std::getenv("NWIIU_NX_WATCHDOG_MS"));
    if (d->stall_ms == 0 && !overlay::enabled()) {
        log("nxpadref: watchdog off, overlay off, log sync 1 s");
        return;
    }
    const Result rc = threadCreate(&g_wd_thread, wd_main, d, nullptr, 0x10000, 0x2A, 2);
    if (R_SUCCEEDED(rc)) g_wd_running = R_SUCCEEDED(threadStart(&g_wd_thread));
    log("nxpadref: watchdog stall_ms=%llu overlay=%d log sync 1 s rc=0x%x", static_cast<unsigned long long>(d->stall_ms),
        overlay::enabled() ? 1 : 0, rc);
}

// nxfix2: ordered shutdown. The watchdog thread dereferences the Machine (a stack object of run_title); after
// run_title returned it faulted ("nx: FATAL exception desc=0x101", exit 134 in Ryujinx). Stop + join both threads
// before the Machine dies, then commit the logs once more. Idempotent.
void watchdog_stop() {
    g_stop.store(true, std::memory_order_release);
    if (g_wd_running) { threadWaitForExit(&g_wd_thread); threadClose(&g_wd_thread); g_wd_running = false; }
    if (g_sync_running) { threadWaitForExit(&g_sync_thread); threadClose(&g_sync_thread); g_sync_running = false; }
    log_sync_thread_stopped();  // nxboot3: log()/boot_mark go back to committing themselves
    g_machine = nullptr;
    if (g_hooked) { appletUnhook(&g_hook_cookie); g_hooked = false; }
    g_started = false;
    log_sync();
}

}  // namespace nwii::nx
