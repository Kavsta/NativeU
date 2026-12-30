// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this
// file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// yexp stats: see yexp_stats.h. Output: groups of `[yexp] <group> key=value ...` lines, one group every
// YEXP_STATS game swaps. (summary scripts are not part of this repository.)
#include "yexp_stats.h"
#include "title_hooks.h"  // (swhd-base shared1) title probes
#include "yexp_hudload.h"
#include "../audio_health.h"  // (base/p9audio) the [yexp] audio line

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#ifdef __SWITCH__
#include <switch.h>
#else
#include <pthread.h>
#include <time.h>
#endif

#include <chrono>
#include <thread>

#include "../runtime.h"

#ifdef YEXP_HOME
namespace gx2 { uint32_t game_swap_interval(); }           // gx2/gx2_core.cpp
namespace frame_pacing { uint32_t swap_interval(); }  // gfx/deko/frame_pacing.cpp
#endif
namespace yexp {

bool g_on = false;
uint8_t g_imports = 0;
thread_local Role t_role = kRoleNone;

namespace {
using Cnt = std::atomic<uint64_t>;
constexpr int kMaxThreads = 128, kMaxExtern = 96, kPresentRing = 8192, kOps = 10;  // (base/p8: 96 counters)
const char* const kWaitName[kWaits] = {"drawdone", "flip", "copy", "gpu", "mutex", "event", "msgsend", "msgrecv",
                                       "sleepq", "join", "rdv", "sleep", "queuefull", "core", "other"};
const char* const kImpName[kImpCats] = {"gx2", "coreinit", "fs", "snd", "other"};

// ---- cumulative counters (single writer unless noted; relaxed)
Cnt g_imp_t[kImpCats], g_imp_c[kImpCats];  // main thread
Cnt g_wait_t[kWaits], g_wait_c[kWaits];    // main thread
Cnt g_dl_calls, g_dl_words;                 // any game thread
Cnt g_rop[kOps];                            // render thread, by rprof::Op
constexpr int kMaxImp = 1024;
struct ImpAcc { Cnt calls[2], ticks[2]; };  // [0] main thread (single writer), [1] other guest threads (fetch_add)
ImpAcc g_imp[kMaxImp];
const char* g_imp_name[kMaxImp];
const char* g_imp_lib[kMaxImp];
std::atomic<uint32_t> g_imp_n{1};
uint64_t g_imp_snap_calls[2][kMaxImp], g_imp_snap_ticks[2][kMaxImp];
double g_pair_ticks = 0;  // calibrated cost of one mark pair (ticks)
Cnt g_cnt[kCnts], g_rlist_ticks;
uint64_t g_cnt_snap[kCnts], g_rlist_snap;
inline void add(Cnt& c, uint64_t v) { c.store(c.load(std::memory_order_relaxed) + v, std::memory_order_relaxed); }

// ---- threads
struct Thr {
    bool used = false, alive = false;
    Role role = kRoleNone;
    char name[20] = {};
    uint64_t last = 0, final_cpu = 0;
#ifdef __SWITCH__
    Handle h = INVALID_HANDLE;
#else
    pthread_t pt{};
#endif
};
std::mutex g_mu;
Thr g_thr[kMaxThreads];
thread_local int t_slot = -1;
std::atomic<bool> g_cpu_ok{false};  // some thread CPU read returned a nonzero value
uint64_t g_ended_ns[kRoles] = {};     // (g_mu) CPU time of threads that ended
bool hud_on() {
    static const bool on = hud::parse_on(getenv("YEXP_HUD_LOAD"));
    return on;
}

uint64_t cpu_ns_of(const Thr& t) {
#ifdef __SWITCH__
    u64 v = 0;
    if (t.h == INVALID_HANDLE) return 0;
    if (R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCount, t.h, UINT64_MAX)) &&
        R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCountDeprecated, t.h, UINT64_MAX)))  // (before firmware 13)
        return 0;
    return armTicksToNs(v);
#else
#ifdef __linux__
    clockid_t id;
    timespec ts{};
    if (pthread_getcpuclockid(t.pt, &id) || clock_gettime(id, &ts)) return 0;
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
#else
    (void)t;
    return 0;  // (no per-thread CPU clock of another thread here: the Switch and Linux are the targets)
#endif
#endif
}
double tick_ms(uint64_t t) {
#ifdef YEXP_TICK_ARM
    return double(t) * 1000.0 / 19200000.0;
#else
    return double(t) / 1e6;
#endif
}

// ---- window state
uint32_t g_n = 0;  // swaps per group
std::once_flag g_once;
uint64_t g_swaps = 0, g_prev_swap_t = 0, g_win_t0 = 0;
std::vector<uint64_t> g_intervals;  // game swap intervals (ticks) of the window
uint64_t g_present_t[kPresentRing];
std::atomic<uint64_t> g_present_n{0};
uint64_t g_present_read = 0;
struct Snap {
    uint64_t imp_t[kImpCats], imp_c[kImpCats], wait_t[kWaits], wait_c[kWaits], dl_calls, dl_words, rop[kOps];
} g_snap;
struct Extern { const char* name; const uint64_t* p; uint64_t last; };
Extern g_ext[kMaxExtern];
std::atomic<int> g_ext_n{0};
RenderWin g_rw{};  // summed backend windows since the last group
std::mutex g_rw_mu;
std::mutex g_win_mu;     // (gx2vis) the window state: the game thread's swaps against the flush at the exit
bool g_flushed = false;  // the final window is out: later swaps print nothing
// (swhd-base gx2vis) the counters check_gaps.py fails a run on. Each window also prints their raw counts
// ("[yexp] gaps (window) k=N", only those > 0): one skipped draw in 300 frames reads 0.00 per frame
const char* const kGapCounters[] = {
    "gx2_skip_so",  "gx2_skip_gs",       "gx2_skip_shader", "gx2_skip_unsup", "gx2_skip_other",
    "gx2_fmt_unsup", "gx2_pm4_unhandled", "so_cpu_refused", "so_cpu_vdiff",   "gs_not_ready",
    "unimpl_imports", "rect_refused",     "so_cpu_reuse_vdiff"};
bool is_gap_counter(const char* name) {
    for (const char* g : kGapCounters)
        if (!strcmp(name, g)) return true;
    return false;
}

void init_once() {
    const char* e = getenv("YEXP_STATS");
    const long n = e ? atol(e) : 0;
    if (n > 0) {
        g_n = (uint32_t)std::min<long>(n, 100000);
        g_intervals.reserve(g_n + 8);
        const char* i = getenv("YEXP_STATS_IMPORTS");
        g_imports = (i && *i >= '1' && *i <= '2') ? uint8_t(*i - '0') : 0;
        g_on = true;
        log_msg("[yexp] on: every %u swaps, imports=%d, clock=%s, cpu=%s", g_n, (int)g_imports,
#ifdef YEXP_TICK_ARM
                "cntpct 19.2 MHz", "svcGetInfo ThreadTickCount (armTicksToNs)"
#else
                "steady_clock", "CLOCK_THREAD_CPUTIME_ID"
#endif
        );
    }
}
}  // namespace

void thread_begin(Role role, const char* name) {
    std::call_once(g_once, init_once);
    if (!g_on && !hud_on()) return;
    t_role = role;
    std::lock_guard<std::mutex> lk(g_mu);
    for (int i = 0; i < kMaxThreads; i++) {
        if (g_thr[i].used) continue;
        Thr& t = g_thr[i];
        t = Thr();
        t.used = t.alive = true;
        t.role = role;
        snprintf(t.name, sizeof t.name, "%s", name ? name : "");
#ifdef __SWITCH__
        t.h = threadGetCurHandle();
#else
        t.pt = pthread_self();
#endif
        t.last = cpu_ns_of(t);
        t_slot = i;
        return;
    }
}
void thread_end() {
    if (t_slot < 0) return;
    std::lock_guard<std::mutex> lk(g_mu);
    Thr& t = g_thr[t_slot];
    t.final_cpu = cpu_ns_of(t);  // (own handle: still valid here)
    t.alive = false;
#ifdef __SWITCH__
    t.h = INVALID_HANDLE;
#endif
    g_ended_ns[t.role] += t.final_cpu;
    if (!g_on) t.used = false;  // (no stats group to report it: the slot is free again)
    t_slot = -1;
    t_role = kRoleNone;
}

void role_cpu_ns(uint64_t out[kRoles]) {
    std::lock_guard<std::mutex> lk(g_mu);
    for (int i = 0; i < kRoles; i++) out[i] = g_ended_ns[i];
    for (const Thr& t : g_thr)
        if (t.used && t.alive) out[t.role] += cpu_ns_of(t);
}
uint64_t own_ticks_on_core(int core) {
    uint64_t sum = 0;
#ifdef __SWITCH__
    std::lock_guard<std::mutex> lk(g_mu);
    for (const Thr& t : g_thr) {
        u64 v = 0;
        if (t.used && t.alive && (R_SUCCEEDED(svcGetInfo(&v, InfoType_ThreadTickCount, t.h, u64(core))) ||
                                  R_SUCCEEDED(svcGetInfo(&v, InfoType_ThreadTickCountDeprecated, t.h, u64(core)))))
            sum += v;
    }
#else
    (void)core;
#endif
    return sum;
}

void import_done(uint8_t mode, uint8_t cat, ImpSlot* slot, uint64_t t0) {
    const uint64_t dt = tick() - t0;
    if (mode <= 2) {
        add(g_imp_t[cat], dt);
        add(g_imp_c[cat], 1);
    }
    if (mode >= 2 && slot->idx) {
        ImpAcc& a = g_imp[slot->idx];
        if (mode == 2) {
            add(a.ticks[0], dt);
            add(a.calls[0], 1);
        } else {
            a.ticks[1].fetch_add(dt, std::memory_order_relaxed);
            a.calls[1].fetch_add(1, std::memory_order_relaxed);
        }
    }
}
void imp_register(ImpSlot* s, const char* lib, const char* name) {
    uint32_t idx = g_imp_n.fetch_add(1);
    if (idx >= (uint32_t)kMaxImp) idx = kMaxImp - 1;  // overflow slot
    g_imp_name[idx] = name;
    g_imp_lib[idx] = lib;
    uint32_t zero = 0;
    __atomic_compare_exchange_n(&s->idx, &zero, idx, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED);
}
void count(CntId c, uint64_t v) { g_cnt[c].fetch_add(v, std::memory_order_relaxed); }
void rlist_end(uint64_t t0, uint32_t words) {
    add(g_rlist_ticks, tick() - t0);
    g_cnt[kCntRListCalls].fetch_add(1, std::memory_order_relaxed);
    g_cnt[kCntRListWords].fetch_add(words, std::memory_order_relaxed);
}
void wait_end(uint8_t why, uint64_t t0) {
    const auto elapsed=tick()-t0;
    if constexpr (yexp::title::kThreadProbes)
        if(elapsed>76000 && why!=kWCore && why!=kWEvent && why!=kWSleep && yexp_title_main_wait_measured())
            yexp_title_slow('W',0,why,0,uint64_t(tick_ms(elapsed)*1000000.0));
    add(g_wait_t[why], elapsed);
    add(g_wait_c[why], 1);
}
void dlist_call(uint32_t words) {
    g_dl_calls.fetch_add(1, std::memory_order_relaxed);
    g_dl_words.fetch_add(words, std::memory_order_relaxed);
}
void render_op(int kind) {
    if (kind < 0 || kind >= kOps) return;
    add(g_rop[kind], 1);
    if (kind == 8) {  // rprof::kOpSwap: a presented frame
        const uint64_t n = g_present_n.load(std::memory_order_relaxed);
        g_present_t[n % kPresentRing] = tick();
        g_present_n.store(n + 1, std::memory_order_release);
    }
}
void register_counter(const char* name, const void* counter) {
    const int i = g_ext_n.load();
    if (i >= kMaxExtern || !counter) return;
    g_ext[i] = {name, (const uint64_t*)counter, *(const volatile uint64_t*)counter};
    g_ext_n.store(i + 1);
}
bool counter_value(const std::string& name, uint64_t& value) {
    const int n = g_ext_n.load();
    for (int i = 0; i < n; i++)
        if (name == g_ext[i].name) return value = *(const volatile uint64_t*)g_ext[i].p, true;
    return false;
}
void render_window(const RenderWin& w) {
    std::lock_guard<std::mutex> lk(g_rw_mu);
    uint64_t* d = (uint64_t*)&g_rw;
    const uint64_t* s = (const uint64_t*)&w;
    for (size_t i = 0; i < sizeof(RenderWin) / 8; i++) d[i] += s[i];
}

namespace {
double pct(std::vector<double>& v, double p) {
    if (v.empty()) return 0;
    const size_t k = std::min(v.size() - 1, size_t(p * double(v.size())));
    std::nth_element(v.begin(), v.begin() + k, v.end());
    return v[k];
}

void print_imports(double frames) {
    struct Row { int idx; double calls, ms; };
    const uint32_t n = std::min<uint32_t>(g_imp_n.load(), kMaxImp);
    for (int who = 0; who < 2; who++) {
        std::vector<Row> rows;
        double tc = 0, tm = 0;
        for (uint32_t i = 1; i < n; i++) {
            if (!g_imp_name[i]) continue;
            const uint64_t c = g_imp[i].calls[who].load(), t = g_imp[i].ticks[who].load();
            const uint64_t dc = c - g_imp_snap_calls[who][i], dt = t - g_imp_snap_ticks[who][i];
            g_imp_snap_calls[who][i] = c;
            g_imp_snap_ticks[who][i] = t;
            if (!dc) continue;
            rows.push_back({int(i), double(dc), tick_ms(dt)});
            tc += double(dc);
            tm += tick_ms(dt);
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.ms > b.ms; });
        const double pair_ms = tick_ms(1) * g_pair_ticks;  // ms per mark pair
        const char* w = who ? "other" : "main";
        log_msg("[yexp-imp] %s total calls_f=%.1f ms_f_raw=%.3f ms_f_net=%.3f mark_pair_ns=%.1f", w, tc / frames, tm / frames,
                (tm - tc * pair_ms) / frames, pair_ms * 1e6);
        const size_t top = who ? 20 : 60;
        for (size_t k = 0; k < rows.size() && k < top; k++) {
            const Row& r = rows[k];
            const double net = r.ms - r.calls * pair_ms;
            log_msg("[yexp-imp] %s %s.%s calls_f=%.2f ms_f_raw=%.4f ms_f_net=%.4f ns_call_raw=%.0f ns_call_net=%.0f", w, g_imp_lib[r.idx],
                    g_imp_name[r.idx], r.calls / frames, r.ms / frames, net / frames, r.ms * 1e6 / r.calls, net * 1e6 / r.calls);
        }
    }
}

void print_group() {
    const uint64_t now = tick();
    const double frames = double(g_intervals.size() ? g_intervals.size() : 1);
    const double wall_ms = tick_ms(now - g_win_t0);
    const double ms_f = wall_ms / frames;
    // frame time
    std::vector<double> iv;
    iv.reserve(g_intervals.size());
    double mx = 0;
    uint64_t o20 = 0, o34 = 0;
    for (uint64_t t : g_intervals) {
        const double m = tick_ms(t);
        iv.push_back(m);
        mx = std::max(mx, m);
        o20 += m > 20.0;
        o34 += m > 34.0;
    }
    const double p50 = pct(iv, 0.5), p95 = pct(iv, 0.95);
    log_msg("[yexp] frame swaps=%llu..%llu n=%u wall_ms=%.1f ms_f=%.3f fps=%.2f p50=%.2f p95=%.2f max=%.2f gt20=%llu gt34=%llu",
            (unsigned long long)(g_swaps - g_n), (unsigned long long)g_swaps, (unsigned)g_intervals.size(), wall_ms, ms_f,
            wall_ms > 0 ? 1000.0 * frames / wall_ms : 0.0, p50, p95, mx, (unsigned long long)o20, (unsigned long long)o34);
    // present (render thread swap ops) intervals
    {
        const uint64_t head = g_present_n.load(std::memory_order_acquire);
        uint64_t from = g_present_read, cnt = 0, o20p = 0, o34p = 0;
        if (head - from > kPresentRing) from = head - kPresentRing;
        std::vector<double> pv;
        double pmx = 0;
        for (uint64_t k = from; k < head; k++) {
            if (!k) continue;
            const double m = tick_ms(g_present_t[k % kPresentRing] - g_present_t[(k - 1) % kPresentRing]);
            pv.push_back(m);
            pmx = std::max(pmx, m);
            o20p += m > 20.0;
            o34p += m > 34.0;
            cnt++;
        }
        g_present_read = head;
        log_msg("[yexp] present n=%llu p50=%.2f p95=%.2f max=%.2f gt20=%llu gt34=%llu", (unsigned long long)cnt, pct(pv, 0.5),
                pct(pv, 0.95), pmx, (unsigned long long)o20p, (unsigned long long)o34p);
    }
#ifdef YEXP_HOME  // (A) the interval the game asks for and the one the screen is given
    log_msg("[yexp] pace game_interval=%u present_interval=%u", gx2::game_swap_interval(), frame_pacing::swap_interval());
#endif
    // CPU per role
    double cpu[kRoles] = {};
    int nthr[kRoles] = {};
    struct Top { double ms; char name[20]; };
    std::vector<Top> top, host;  // (base/p8) host: the runtime's own threads (kRoleNone: copy, png, sampler, SO helper, ..)
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (Thr& t : g_thr) {
            if (!t.used) continue;
            const uint64_t c = t.alive ? cpu_ns_of(t) : t.final_cpu;
            const double d = c >= t.last ? double(c - t.last) / 1e6 : 0;
            t.last = c;
            if (d > 0) g_cpu_ok.store(true);
            cpu[t.role] += d;
            nthr[t.role]++;
            if (t.role == kRoleGuest && d > 0) { Top x; x.ms = d; snprintf(x.name, sizeof x.name, "%s", t.name); top.push_back(x); }
            if (t.role == kRoleNone) {  // (base/p8) by name: several threads of one name add up
                bool found = false;
                for (Top& h : host)
                    if (!strcmp(h.name, t.name)) { h.ms += d; found = true; }
                if (!found) { Top x; x.ms = d; snprintf(x.name, sizeof x.name, "%s", t.name); host.push_back(x); }
            }
            if (!t.alive) t.used = false;
        }
    }
    std::sort(top.begin(), top.end(), [](const Top& a, const Top& b) { return a.ms > b.ms; });
    const bool ok = g_cpu_ok.load();
    auto per = [&](double v) { return v / frames; };
    auto blk = [&](Role r) { return ok && nthr[r] ? ms_f - per(cpu[r]) : -1.0; };
    log_msg("[yexp] cpu ok=%d main_ms_f=%.3f main_blk=%.3f render_ms_f=%.3f render_blk=%.3f audio_ms_f=%.3f audio_blk=%.3f guest_ms_f=%.3f "
            "guest_threads=%d top=%s:%.3f,%s:%.3f,%s:%.3f",
            ok ? 1 : 0, per(cpu[kRoleMain]), blk(kRoleMain), per(cpu[kRoleRender]), blk(kRoleRender), per(cpu[kRoleAudio]),
            blk(kRoleAudio), per(cpu[kRoleGuest]), nthr[kRoleGuest], top.size() > 0 ? top[0].name : "-",
            top.size() > 0 ? per(top[0].ms) : 0.0, top.size() > 1 ? top[1].name : "-", top.size() > 1 ? per(top[1].ms) : 0.0,
            top.size() > 2 ? top[2].name : "-", top.size() > 2 ? per(top[2].ms) : 0.0);
    {  // (base/p9audio) the output path in this window (audio_health.h): ring fill in ms at 48 kHz, AX frame wake
       // latency + overruns, audout refill gaps (dry = a gap longer than audout's whole queue), buffers taken by the drain
        const audiohealth::Snapshot a = audiohealth::window().take();
        log_msg("[yexp] audio pulls=%llu underruns=%llu underrun_ms=%.1f ring_min_ms=%.1f ring_max_ms=%.1f ax_frames=%llu "
                "ax_wake_max_ms=%.2f ax_wake_gt3=%llu ax_overruns=%llu ax_overrun_max_ms=%.2f out_refills=%llu out_gap_max_ms=%.2f "
                "out_dry=%llu out_drained=%llu",
                (unsigned long long)a.pulls, (unsigned long long)a.underrun_events, a.underrun_frames / 48.0,
                a.ring_min == audiohealth::kNone ? -1.0 : a.ring_min / 48.0, a.ring_max / 48.0, (unsigned long long)a.ax_frames,
                a.ax_late_max_ns / 1e6, (unsigned long long)a.ax_late_over_3ms, (unsigned long long)a.ax_overruns,
                a.ax_overrun_max_ns / 1e6, (unsigned long long)a.out_refills,
                a.out_gap_max_ns / 1e6, (unsigned long long)a.out_dry, (unsigned long long)a.out_drained);
    }
    // (base/p8) the host threads' CPU (registered with kRoleNone; a thread that ended in the window still counts its part)
    if (!host.empty()) {
        std::string hs;
        char b[64];
        for (const Top& h : host) {
            snprintf(b, sizeof b, " %s=%.3f", h.name, per(h.ms));
            for (char* c = b + 1; *c && *c != '='; c++) if (*c == ' ') *c = '_';
            hs += b;
        }
        log_msg("[yexp] host cpu_ms_f%s", hs.c_str());
    }
    // main thread: imports vs guest code, display lists
    Snap cur;
    for (int i = 0; i < kImpCats; i++) { cur.imp_t[i] = g_imp_t[i].load(); cur.imp_c[i] = g_imp_c[i].load(); }
    for (int i = 0; i < kWaits; i++) { cur.wait_t[i] = g_wait_t[i].load(); cur.wait_c[i] = g_wait_c[i].load(); }
    cur.dl_calls = g_dl_calls.load();
    cur.dl_words = g_dl_words.load();
    for (int i = 0; i < kOps; i++) cur.rop[i] = g_rop[i].load();
    double imp_ms = 0, imp_calls = 0, wait_ms = 0, wakes = 0;
    for (int i = 0; i < kImpCats; i++) { imp_ms += tick_ms(cur.imp_t[i] - g_snap.imp_t[i]); imp_calls += double(cur.imp_c[i] - g_snap.imp_c[i]); }
    for (int i = 0; i < kWaits; i++) { wait_ms += tick_ms(cur.wait_t[i] - g_snap.wait_t[i]); wakes += double(cur.wait_c[i] - g_snap.wait_c[i]); }
    {
        std::string s;
        char b[96];
        for (int i = 0; i < kImpCats; i++) {
            snprintf(b, sizeof b, " imp_%s_ms_f=%.3f imp_%s_calls_f=%.1f", kImpName[i], per(tick_ms(cur.imp_t[i] - g_snap.imp_t[i])),
                     kImpName[i], per(double(cur.imp_c[i] - g_snap.imp_c[i])));
            s += b;
        }
        // imports are timed wall: a wait inside an import is blocked time, not CPU. guest = main CPU - (imports - waits inside them)
        const double imp_cpu_est = imp_ms - wait_ms;
        log_msg("[yexp] main imports=%d imp_ms_f=%.3f imp_calls_f=%.1f imp_cpu_est_ms_f=%.3f guest_ms_f=%.3f dlist_calls_f=%.2f dlist_words_f=%.0f%s",
                (int)g_imports, g_imports ? per(imp_ms) : -1.0, g_imports ? per(imp_calls) : -1.0, g_imports ? per(imp_cpu_est) : -1.0,
                (g_imports && ok) ? per(cpu[kRoleMain]) - per(imp_cpu_est) : -1.0, per(double(cur.dl_calls - g_snap.dl_calls)),
                per(double(cur.dl_words - g_snap.dl_words)), s.c_str());
    }
    {
        std::string s;
        char b[64];
        for (int i = 0; i < kWaits; i++) {
            if (cur.wait_c[i] == g_snap.wait_c[i]) continue;
            snprintf(b, sizeof b, " %s=%.3f/%.2f", kWaitName[i], per(tick_ms(cur.wait_t[i] - g_snap.wait_t[i])),
                     per(double(cur.wait_c[i] - g_snap.wait_c[i])));
            s += b;
        }
        log_msg("[yexp] sync main_blocked_ms_f=%.3f wakes_f=%.2f queuefull=0 (ms_f/wakes_f by reason:)%s", per(wait_ms), per(wakes), s.c_str());
    }
    // scheduler and render-thread list execution
    {
        uint64_t cn[kCnts];
        for (int i = 0; i < kCnts; i++) { cn[i] = g_cnt[i].load(); }
        const uint64_t rl = g_rlist_ticks.load();
        log_msg("[yexp] sched core_acquire_f=%.2f core_queued_f=%.2f rlist_calls_f=%.2f rlist_words_f=%.0f rlist_ms_f=%.3f (render thread, inclusive of the draws inside the lists)",
                per(double(cn[kCntCoreAcquire] - g_cnt_snap[kCntCoreAcquire])), per(double(cn[kCntCoreQueued] - g_cnt_snap[kCntCoreQueued])),
                per(double(cn[kCntRListCalls] - g_cnt_snap[kCntRListCalls])), per(double(cn[kCntRListWords] - g_cnt_snap[kCntRListWords])),
                per(tick_ms(rl - g_rlist_snap)));
        for (int i = 0; i < kCnts; i++) g_cnt_snap[i] = cn[i];
        g_rlist_snap = rl;
    }
    if (g_imports >= 2) print_imports(frames);
    // render thread
    {
        const double draws = double(cur.rop[1] - g_snap.rop[1]);
        const double rcpu = cpu[kRoleRender];
        log_msg("[yexp] render cpu_ms_f=%.3f draws_f=%.1f cpu_us_per_draw=%.2f clears_f=%.1f copies_f=%.1f scans_f=%.1f flushes_f=%.1f drawdone_f=%.2f swaps_f=%.2f",
                per(rcpu), per(draws), (ok && draws > 0) ? rcpu * 1000.0 / draws : -1.0, per(double(cur.rop[2] - g_snap.rop[2])),
                per(double(cur.rop[3] - g_snap.rop[3])), per(double(cur.rop[4] - g_snap.rop[4])), per(double(cur.rop[6] - g_snap.rop[6])),
                per(double(cur.rop[7] - g_snap.rop[7])), per(double(cur.rop[8] - g_snap.rop[8])));
    }
    {
        RenderWin w;
        {
            std::lock_guard<std::mutex> lk(g_rw_mu);
            w = g_rw;
            g_rw = RenderWin{};
        }
        if (w.frames && w.draws) {
            const double f = double(w.frames), d = double(w.draws);
            log_msg("[yexp] backend frames=%llu draws_f=%.1f wall_us_draw=%.2f wall_lookup_us_draw=%.2f vtx_kib_f=%.1f idx_kib_f=%.1f ubo_kib_f=%.1f stream_kib_f=%.1f "
                    "submits_f=%.2f lookups_f=%.1f skip_shader_f=%.2f skip_target_f=%.2f skip_other_f=%.2f skip_pad_f=%.2f shaders_translated=%llu shaders_compiled=%llu",
                    (unsigned long long)w.frames, d / f, double(w.draw_ns) / 1e3 / d, double(w.lookup_ns) / 1e3 / d, double(w.vertex_bytes) / 1024 / f,
                    double(w.index_bytes) / 1024 / f, double(w.ubo_bytes) / 1024 / f, double(w.stream_bytes) / 1024 / f, double(w.submits) / f,
                    double(w.lookups) / f, double(w.skip_shader) / f, double(w.skip_target) / f, double(w.skip_other) / f, double(w.skip_pad) / f,
                    (unsigned long long)w.shader_translations, (unsigned long long)w.shader_compiled);
        }
    }
    // extern work counters
    {
        const int n = g_ext_n.load();
        if (n) {
            std::string s, gaps;
            char b[96];
            for (int i = 0; i < n; i++) {
                const uint64_t v = *(const volatile uint64_t*)g_ext[i].p;
                snprintf(b, sizeof b, " %s=%.2f", g_ext[i].name, per(double(v - g_ext[i].last)));
                s += b;
                if (v != g_ext[i].last && is_gap_counter(g_ext[i].name)) {
                    snprintf(b, sizeof b, " %s=%llu", g_ext[i].name, (unsigned long long)(v - g_ext[i].last));
                    gaps += b;
                }
                g_ext[i].last = v;
            }
            // before the work line: check_gaps.py takes these counts for that window
            if (!gaps.empty()) log_msg("[yexp] gaps (window)%s", gaps.c_str());
            log_msg("[yexp] work (per frame)%s", s.c_str());
        }
    }
    g_snap = cur;
    g_intervals.clear();
    g_win_t0 = now;
}

// ---- (base/p7) the hitch line: for each frame longer than YEXP_HITCH_LINE_MS (default 34; 0 = off) one line with that
// frame's own counts (the per-window groups above only show a window's sums). Kept per frame, printed only on a hitch:
//   [yexp] hitch swap=N ms=.. main_cpu=.. main_blocked=.. wait{drawdone=..,rdv=..,..} render_cpu=.. rop{draw=..,..}
//          ext{<counter>=<delta>,..}   (only the waits / ops / counters that moved in that frame)
// Cost per frame with YEXP_STATS on: two thread CPU reads (svcGetInfo) and a copy of the counters. At most
// YEXP_HITCH_LINE_MAX lines per session (default 600: a loading screen is a run of long frames), then one line saying so.
uint64_t hitch_max() {
    static const uint64_t v = [] {
        const char* e = getenv("YEXP_HITCH_LINE_MAX");
        return e && *e ? strtoull(e, nullptr, 10) : 600ull;
    }();
    return v;
}
struct FrameSnap {
    uint64_t wait_t[kWaits], rop[kOps], ext[kMaxExtern], main_cpu, render_cpu;
    int ext_n;
};
FrameSnap g_fs;
bool g_fs_ok = false;
uint64_t g_hitch_lines = 0;
int g_render_slot = -1;  // (g_mu) the render thread's slot, found once
double hitch_ms() {
    static const double v = [] {
        const char* e = getenv("YEXP_HITCH_LINE_MS");
        if (!e || !*e) return 34.0;
        const double x = atof(e);
        return x > 0 ? x : 0.0;
    }();
    return v;
}
void frame_snap(FrameSnap& f) {
    for (int i = 0; i < kWaits; i++) f.wait_t[i] = g_wait_t[i].load(std::memory_order_relaxed);
    for (int i = 0; i < kOps; i++) f.rop[i] = g_rop[i].load(std::memory_order_relaxed);
    const int n = g_ext_n.load();
    f.ext_n = n;
    for (int i = 0; i < n; i++) f.ext[i] = *(const volatile uint64_t*)g_ext[i].p;
    std::lock_guard<std::mutex> lk(g_mu);
    f.main_cpu = t_slot >= 0 && g_thr[t_slot].alive ? cpu_ns_of(g_thr[t_slot]) : 0;
    if (g_render_slot < 0 || !g_thr[g_render_slot].used || g_thr[g_render_slot].role != kRoleRender) {
        g_render_slot = -1;
        for (int i = 0; i < kMaxThreads; i++)
            if (g_thr[i].used && g_thr[i].alive && g_thr[i].role == kRoleRender) { g_render_slot = i; break; }
    }
    f.render_cpu = g_render_slot >= 0 && g_thr[g_render_slot].alive ? cpu_ns_of(g_thr[g_render_slot]) : 0;
}
const char* const kOpName[kOps] = {"op0", "draw", "clear", "copy", "scan", "inval", "flush", "drawdone", "swap", "op9"};
// one frame ended (main thread, in on_swap): interval in ticks
void hitch_check(uint64_t interval) {
    const double lim = hitch_ms();
    if (lim <= 0) return;
    FrameSnap cur;
    frame_snap(cur);
    const double ms = tick_ms(interval);
    if (g_fs_ok && interval && ms > lim && g_hitch_lines <= hitch_max()) {
        if (g_hitch_lines++ == hitch_max()) {
            log_msg("[yexp] hitch: %llu lines written, no more this session", (unsigned long long)hitch_max());
        } else {
            std::string w, o, x;
            char b[96];
            double blocked = 0;
            for (int i = 0; i < kWaits; i++) {
                if (cur.wait_t[i] == g_fs.wait_t[i]) continue;
                const double d = tick_ms(cur.wait_t[i] - g_fs.wait_t[i]);
                blocked += d;
                snprintf(b, sizeof b, "%s%s=%.2f", w.empty() ? "" : ",", kWaitName[i], d);
                w += b;
            }
            for (int i = 0; i < kOps; i++) {
                if (cur.rop[i] == g_fs.rop[i]) continue;
                snprintf(b, sizeof b, "%s%s=%llu", o.empty() ? "" : ",", kOpName[i], (unsigned long long)(cur.rop[i] - g_fs.rop[i]));
                o += b;
            }
            const int n = std::min(cur.ext_n, g_fs.ext_n);  // (a counter registered in this frame: no delta yet)
            for (int i = 0; i < n; i++) {
                if (cur.ext[i] == g_fs.ext[i]) continue;
                snprintf(b, sizeof b, "%s%s=%llu", x.empty() ? "" : ",", g_ext[i].name, (unsigned long long)(cur.ext[i] - g_fs.ext[i]));
                x += b;
            }
            auto dms = [](uint64_t a, uint64_t b0) { return a >= b0 && b0 ? double(a - b0) / 1e6 : -1.0; };
            log_msg("[yexp] hitch swap=%llu ms=%.2f main_cpu=%.2f main_blocked=%.2f wait{%s} render_cpu=%.2f rop{%s} ext{%s}",
                    (unsigned long long)g_swaps, ms, dms(cur.main_cpu, g_fs.main_cpu), blocked, w.c_str(),
                    dms(cur.render_cpu, g_fs.render_cpu), o.c_str(), x.c_str());
        }
    }
    g_fs = cur;
    g_fs_ok = true;
}
}  // namespace

// (swhd-base gx2vis) at the exit: the gap counts since the last window, on one line of their own, also when none are
// left. No other stats line: a partial window's frame times (the exit's wait in them) would count in a run's score.
// Called from the exit path (not the game thread): waits up to 500 ms for a swap in progress, then gives up (a hung
// game thread)
void flush_final() {
    if (!g_on) return;
    for (int tries = 0; !g_win_mu.try_lock(); tries++) {
        if (tries >= 500) return;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    std::lock_guard<std::mutex> lk(g_win_mu, std::adopt_lock);
    if (g_flushed) return;
    g_flushed = true;
    std::string gaps;
    char b[96];
    const int n = g_ext_n.load();
    for (int i = 0; i < n; i++) {
        const uint64_t v = *(const volatile uint64_t*)g_ext[i].p;
        if (v == g_ext[i].last || !is_gap_counter(g_ext[i].name)) continue;
        snprintf(b, sizeof b, " %s=%llu", g_ext[i].name, (unsigned long long)(v - g_ext[i].last));
        gaps += b;
    }
    log_msg("[yexp] gaps (final) swaps=%llu%s", (unsigned long long)g_intervals.size(), gaps.c_str());
}

void on_swap() {
    std::lock_guard<std::mutex> win(g_win_mu);
    if (g_flushed) return;
    const uint64_t t = tick();
    g_swaps++;
    const uint64_t interval = g_prev_swap_t ? t - g_prev_swap_t : 0;
    if (g_prev_swap_t) g_intervals.push_back(interval);
    g_prev_swap_t = t;
    hitch_check(interval);  // (base/p7)
    if (g_swaps == 1 && g_imports >= 2) {  // calibrate the mark pair on this (main) thread with a scratch slot
        static ImpSlot cal;
        imp_register(&cal, "calib", "empty");
        const uint64_t a = tick();
        for (int i = 0; i < 200000; i++) { const uint64_t t0 = tick(); import_done(2, kIOther, &cal, t0); }
        g_pair_ticks = double(tick() - a) / 200000.0;
        g_imp[cal.idx].calls[0].store(0);
        g_imp[cal.idx].ticks[0].store(0);
        g_imp_name[cal.idx] = nullptr;
    }
    if (g_swaps == 1) {  // the first swap starts the first window
        g_win_t0 = t;
        for (int i = 0; i < kOps; i++) g_snap.rop[i] = g_rop[i].load();
        for (int i = 0; i < kImpCats; i++) { g_snap.imp_t[i] = g_imp_t[i].load(); g_snap.imp_c[i] = g_imp_c[i].load(); }
        for (int i = 0; i < kWaits; i++) { g_snap.wait_t[i] = g_wait_t[i].load(); g_snap.wait_c[i] = g_wait_c[i].load(); }
        {
            const uint32_t n = std::min<uint32_t>(g_imp_n.load(), kMaxImp);
            for (uint32_t i = 1; i < n; i++)
                for (int w = 0; w < 2; w++) { g_imp_snap_calls[w][i] = g_imp[i].calls[w].load(); g_imp_snap_ticks[w][i] = g_imp[i].ticks[w].load(); }
            for (int i = 0; i < kCnts; i++) g_cnt_snap[i] = g_cnt[i].load();
            g_rlist_snap = g_rlist_ticks.load();
        }
        g_snap.dl_calls = g_dl_calls.load();
        g_snap.dl_words = g_dl_words.load();
        g_present_read = g_present_n.load();
        const int n = g_ext_n.load();
        for (int i = 0; i < n; i++)  // (gx2vis) not the gap counters: the boot's skips belong to the first window
            if (!is_gap_counter(g_ext[i].name)) g_ext[i].last = *(const volatile uint64_t*)g_ext[i].p;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (Thr& th : g_thr) if (th.used) th.last = th.alive ? cpu_ns_of(th) : th.final_cpu;
        }
        return;
    }
    if (g_n && (g_swaps - 1) % g_n == 0) print_group();
}

}  // namespace yexp
