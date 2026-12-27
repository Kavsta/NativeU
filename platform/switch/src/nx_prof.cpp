// nxbest3 (2026-12-22): on-console sampling profiler (NWIIU_NX_PROF=1), the way the Xenon "-nx" ports find their hot
// code: a high-priority thread on the worker core pauses the guest, render and c0 worker threads ~1000 times a second,
// reads their PC (svcGetThreadContext3 needs the thread paused) and resumes them. Every NWIIU_NX_PROF_EVERY swaps the top
// PCs and each thread's CPU time (InfoType_ThreadTickCount) go to sdmc:/nxport/prof.tsv (format: nx/prof_hist.h).
// Symbolise on the host: tools/nx_prof_sym.py prof.tsv yoshi_nx.elf.
#include "nx/nx_platform.h"
#include "nx/prof_hist.h"
#include "nx/thread_plan.h"

#include <switch.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>

namespace nwii::nx {
namespace {
struct Profiler {
    Thread thread{};
    std::atomic<bool> stop{false};
    std::atomic<uint64_t> dump_swap{0};  // != 0: write a window for this swap
    prof::PcHist guest{16384}, render{16384}, guest_lr{16384}, render_lr{16384};
    prof::PcHist c0{16384}, c0_lr{16384};  // nxc0prof
    size_t rows{1000};
    bool lr{false};
    bool lr_render{false};  // nxrcpu NWIIU_NX_PROF_LR=2
    uint64_t guest_ticks{}, render_ticks{}, c0_ticks{};
    uint64_t last_swap{};
    uint64_t last_dump_tick{};
    uint64_t pause_failures{};
    uint32_t period_ns{1'000'000};
    uint32_t every{300};
    bool started{false};
};
Profiler* g_prof = nullptr;

// The NRO's load address: the start of the code region holding this function (the .elf is linked at 0, so
// pc - base = .elf address). `__start__` read 0 in the first build (b3R4), hence the memory query.
uint64_t module_base() {
    MemoryInfo mi{};
    u32 pi = 0;
    if (R_SUCCEEDED(svcQueryMemory(&mi, &pi, reinterpret_cast<u64>(&module_base)))) return mi.addr;
    return 0;
}
uint64_t g_base = 0;

bool read_regs(Handle h, uint64_t& pc, uint64_t& lr) {
    if (R_FAILED(svcSetThreadActivity(h, ThreadActivity_Paused))) return false;
    ThreadContext ctx;
    const Result rc = svcGetThreadContext3(&ctx, h);
    svcSetThreadActivity(h, ThreadActivity_Runnable);
    if (R_FAILED(rc)) return false;
    pc = ctx.pc.x;
    lr = ctx.lr;
    return true;
}

uint64_t thread_ticks(Handle h) {
    u64 v = 0;
    if (h == INVALID_HANDLE || R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCount, h, ~0ull))) return 0;
    return v;
}

void write_window(Profiler& p, uint64_t swap) {
    const uint64_t now = armGetSystemTick();
    const uint64_t freq = armGetSystemTickFreq();
    const uint64_t gt = thread_ticks(guest_thread_handle()), rt = thread_ticks(render_thread_handle());
    const uint64_t ct = thread_ticks(c0_thread_handle());
    const uint64_t frames = swap > p.last_swap && p.last_dump_tick ? swap - p.last_swap : 0;
    char cpu[64];
    prof::cpu_extra(cpu, sizeof cpu, prof::cpu_ms_per_frame(p.guest_ticks, gt, freq, frames),
                    prof::cpu_ms_per_frame(p.render_ticks, rt, freq, frames),
                    prof::cpu_ms_per_frame(p.c0_ticks, ct, freq, frames));
    std::FILE* f = std::fopen("sdmc:/nxport/prof.tsv", "a");
    if (f != nullptr) {
        const auto ms = [&](uint64_t t) { return static_cast<unsigned long long>(t * 1000 / freq); };
        char extra[128];
        prof::window_extra(extra, sizeof extra, p.guest, p.render);
        std::fprintf(f, "#window %llu %llu %llu %llu base=0x%llx failures=%llu%s%s\n", static_cast<unsigned long long>(swap),
                     static_cast<unsigned long long>(p.guest.samples()), static_cast<unsigned long long>(p.render.samples()),
                     p.last_dump_tick ? ms(now - p.last_dump_tick) : 0ull,
                     static_cast<unsigned long long>(g_base),
                     static_cast<unsigned long long>(p.pause_failures), extra, cpu);
        std::fprintf(f, "#ticks guest %llu\n#ticks render %llu\n", p.guest_ticks ? ms(gt - p.guest_ticks) : 0ull,
                     p.render_ticks ? ms(rt - p.render_ticks) : 0ull);
        if (c0_thread_handle() != INVALID_HANDLE)
            std::fprintf(f, "#ticks %s %llu\n", prof::kC0Rows, p.c0_ticks ? ms(ct - p.c0_ticks) : 0ull);
        const uint64_t base = g_base;
        prof::write_rows(f, "guest", p.guest, base, p.rows);
        prof::write_rows(f, "render", p.render, base, p.rows / 4);
        if (p.lr) prof::write_rows(f, "guest_lr", p.guest_lr, base, p.rows / 2);
        if (p.lr_render) prof::write_rows(f, "render_lr", p.render_lr, base, p.rows / 4);
        prof::write_rows(f, prof::kC0Rows, p.c0, base, p.rows);
        if (p.lr) prof::write_rows(f, prof::kC0LrRows, p.c0_lr, base, p.rows / 2);
        std::fclose(f);
    }
    log("nxbest3: prof window swap=%llu guest_samples=%llu render_samples=%llu cafe0_samples=%llu failures=%llu%s (guest/render/cafe0; "
        "sdmc:/nxport/prof.tsv)",
        static_cast<unsigned long long>(swap), static_cast<unsigned long long>(p.guest.samples()),
        static_cast<unsigned long long>(p.render.samples()), static_cast<unsigned long long>(p.c0.samples()),
        static_cast<unsigned long long>(p.pause_failures), cpu);
    p.guest.clear();
    p.render.clear();
    p.guest_lr.clear();
    p.render_lr.clear();
    p.c0.clear();
    p.c0_lr.clear();
    p.guest_ticks = gt;
    p.render_ticks = rt;
    p.c0_ticks = ct;
    p.last_swap = swap;
    p.last_dump_tick = now;
}

void prof_main(void* arg) {
    auto& p = *static_cast<Profiler*>(arg);
    // never on the guest's core: the guest must not be preempted by its own profiler except for the pause itself
    if (nwii::nx::plan_c3bg_active()) svcSetThreadCoreMask(CUR_THREAD_HANDLE, 3, 0x8);  // nxcore3
    else svcSetThreadCoreMask(CUR_THREAD_HANDLE, 2, 0x4);
    uint64_t next = armGetSystemTick();
    const uint64_t step = armGetSystemTickFreq() * p.period_ns / 1'000'000'000ull;
    while (!p.stop.load(std::memory_order_relaxed)) {
        prof::sample_thread(guest_thread_handle(), p.guest, p.lr ? &p.guest_lr : nullptr, p.pause_failures, read_regs);
        prof::sample_thread(render_thread_handle(), p.render, p.lr_render ? &p.render_lr : nullptr, p.pause_failures,
                            read_regs);
        prof::sample_thread(c0_thread_handle(), p.c0, p.lr ? &p.c0_lr : nullptr, p.pause_failures, read_regs);
        if (const uint64_t s = p.dump_swap.exchange(0)) write_window(p, s);
        next += step;  // absolute deadlines: a late sample does not shift the grid
        const uint64_t now = armGetSystemTick();
        if (next > now) svcSleepThread(static_cast<s64>((next - now) * 1'000'000'000ull / armGetSystemTickFreq()));
        else next = now;
    }
}
}  // namespace

void prof_start() {
    if (!prof::enabled(std::getenv("NWIIU_NX_PROF")) || g_prof != nullptr) return;
    g_base = module_base();
    auto* p = new Profiler;
    p->period_ns = 1'000'000'000u / prof::sample_hz(std::getenv("NWIIU_NX_PROF_HZ"));
    p->every = prof::every_swaps(std::getenv("NWIIU_NX_PROF_EVERY"));
    p->rows = prof::guest_rows(std::getenv("NWIIU_NX_PROF_ROWS"));
    p->lr = prof::lr_enabled(std::getenv("NWIIU_NX_PROF_LR"));
    p->lr_render = prof::render_lr_enabled(std::getenv("NWIIU_NX_PROF_LR"));
    std::remove("sdmc:/nxport/prof.tsv");
    const Result rc = threadCreate(&p->thread, prof_main, p, nullptr, 0x10000, threadplan::kProfiler, 2);
    if (R_SUCCEEDED(rc) && R_SUCCEEDED(threadStart(&p->thread))) {
        p->started = true;
        g_prof = p;
        log("nxbest3: profiler on: %u Hz, window every %u swaps, prio 0x%X core 2, base=%p rows=%u lr=%d render_lr=%d",
            1'000'000'000u / p->period_ns, p->every, threadplan::kProfiler, reinterpret_cast<void*>(g_base),
            static_cast<unsigned>(p->rows), p->lr ? 1 : 0, p->lr_render ? 1 : 0);
    } else {
        log("nxbest3: profiler thread failed rc=0x%x", rc);
        delete p;
    }
}

void prof_stop() {
    if (g_prof == nullptr || !g_prof->started) return;
    g_prof->stop.store(true);
    threadWaitForExit(&g_prof->thread);
    threadClose(&g_prof->thread);
    g_prof->started = false;  // the Profiler object is leaked on purpose (g_prof stays valid for prof_swap)
    g_prof->every = 0xFFFFFFFFu;
}

void prof_swap(uint64_t swap) {
    if (g_prof != nullptr && !g_prof->started) return;
    static uint64_t last_window = 0;  // the caller may skip present counts: a window per crossed multiple
    if (g_prof == nullptr || swap / g_prof->every <= last_window) return;
    last_window = swap / g_prof->every;
    g_prof->dump_swap.store(swap);
}
}  // namespace nwii::nx
