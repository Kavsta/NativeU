// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp, swaptest) YEXP_PROF_AT_SWAP=<game swap> [YEXP_PROF_S=<seconds, 30>]: the thread sampler
// (platform/thread_sampler_switch.cpp, otherwise started by the debug server's "profile") starts by itself at that
// game swap, so a scripted run on the console gives a profile of a known place without a debug connection.
// YEXP_PROF_AT_FILE=<part of a guest path> [YEXP_PROF_AFTER_SWAPS=<n, 600>]: instead of a fixed swap, n swaps after
// the game first opens a file whose path holds that text (a level's file, as the route's marks: stage/map008). When the
// sampler has finished, its file is copied into the run folder as prof.samples (report: tools/switch/main_profile.py)
// and one line gives the game thread's CPU time per swap over the same swaps:
//   [yexp-prof] done swaps=<n> wall_ms=<..> main_cpu_ms=<..> main_ms_f=<..> file=<..>
// (base/cpuprof) The run folder also gets prof-samples.txt, the same samples as text (yexp_prof_text.h): the remote
// agent serves .txt/.log/.png only, so prof.samples never left the card. YEXP_PROF_EVENTS=<seconds, 0 = off> (at most
// 10): the event trace (threads.cpp evtrace: core waits, rendezvous, job-worker continue / suspend, swaps) runs for
// that long from the sampler's start and is copied to the run folder as yexp-events.txt (tools/swhdbase/evtrace_batches.py).
// SCBL_PROFILE=1 in the same env registers every guest thread with the sampler (threads.cpp), not only the frame threads.
// (base/p7) The copies (prof.samples, prof-samples.txt, yexp-events.txt) run on a host thread of their own (core 3 when
// the process may use it, else core 0 at the lowest priority): on the game thread the text conversion took over 30 s in
// q-p6/01 (HW 12-29) and the run's no-frame watchdog ended it. The swap only marks the run done and starts that thread;
// its line "[yexp-prof] text ... seconds=<s>" says how long the copies took.
#ifdef YEXP_HOME
#include <switch.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <string>
#include <sys/stat.h>

#include "../platform/cores_switch.h"
#include "../platform/thread_sampler.h"
#include "../runtime.h"
#include "yexp_home.h"
#include "yexp_prof_text.h"
#include "yexp_stats.h"

namespace {
uint64_t cpu_ticks_self() {
    u64 v = 0;
    if (R_FAILED(svcGetInfo(&v, InfoType_ThreadTickCount, CUR_THREAD_HANDLE, UINT64_MAX))) return 0;
    return v;
}
bool copy_file(const std::string& from, const std::string& to) {
    FILE* in = fopen(from.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(to.c_str(), "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    setvbuf(in, nullptr, _IONBF, 0);  // (base/p8) whole 256 KiB reads and writes, no second copy through stdio
    setvbuf(out, nullptr, _IONBF, 0);
    static char buf[256 * 1024];
    bool ok = true;
    for (size_t n; (n = fread(buf, 1, sizeof buf, in)) > 0;)
        if (fwrite(buf, 1, n, out) != n) {
            ok = false;
            break;
        }
    fclose(in);
    return fclose(out) == 0 && ok;
}
// (base/cpuprof) prof.samples as text beside it; false when either file cannot be opened or the samples are damaged
bool text_copy(const std::string& from, const std::string& to, uint64_t* records) {
    FILE* in = fopen(from.c_str(), "rb");
    if (!in) return false;
    FILE* out = fopen(to.c_str(), "w");
    if (!out) {
        fclose(in);
        return false;
    }
    // (base/p8) 256 KiB stdio buffers: through the default ones each record was its own small card access (q-p7/02: the
    // copies of a 20 s run took 18.2 s)
    static char inBuf[256 * 1024], outBuf[256 * 1024];
    setvbuf(in, inBuf, _IOFBF, sizeof inBuf);
    setvbuf(out, outBuf, _IOFBF, sizeof outBuf);
    const bool ok = yexp_prof_text::to_text(in, out, records);
    fclose(in);
    return fclose(out) == 0 && ok;
}
// (base/cpuprof) the newest logs/events_<n>.txt (the event trace names its file by the clock), "" when none
std::string newest_events_file() {
    DIR* d = opendir("logs");
    if (!d) return std::string();
    unsigned long long best = 0;
    bool any = false;
    while (const dirent* e = readdir(d)) {
        unsigned long long n = 0;
        int end = 0;
        if (sscanf(e->d_name, "events_%llu.txt%n", &n, &end) == 1 && end > 0 && e->d_name[end] == 0 && (!any || n > best)) {
            best = n;
            any = true;
        }
    }
    closedir(d);
    return any ? "logs/events_" + std::to_string(best) + ".txt" : std::string();
}
double events_seconds() {
    static const double s = [] {
        const char* e = getenv("YEXP_PROF_EVENTS");
        const double v = e ? atof(e) : 0;
        return v > 0 ? (v > 10 ? 10.0 : v) : 0.0;
    }();
    return s;
}
// (base/p7) the copies after a sampler run, off the game thread
struct CopyJob {
    std::string file;
    bool inlineRun = false;  // (review p8) on the game thread: no wait for the event trace's writer
};
void run_copies(CopyJob* job) {
    const uint64_t t0 = armGetSystemTick();
    bool copied = false, text = false, eventsCopied = false;
    uint64_t records = 0;
    // (review) each file written as <name>.tmp and renamed when complete: a run that ends while this thread works
    // leaves no truncated file under the pulled name
    auto done = [](bool ok, const std::string& name) {
        const std::string to = yexp::run_file(name), tmp = to + ".tmp";
        if (ok) {
            remove(to.c_str());
            ok = rename(tmp.c_str(), to.c_str()) == 0;
        } else {
            remove(tmp.c_str());
        }
        return ok;
    };
    if (!job->file.empty()) {
        copied = done(copy_file(job->file, yexp::run_file("prof.samples") + ".tmp"), "prof.samples");
        // (base/cpuprof) the pullable copies: the samples as text, and the event trace when it was asked for
        text = done(text_copy(job->file, yexp::run_file("prof-samples.txt") + ".tmp", &records), "prof-samples.txt");
    }
    std::string events;
    if (events_seconds() > 0) {
        // (base/p8) only once the trace's writer has finished (q-p7/02: copied while it still wrote, copied=0); its own
        // file name, the newest events file as before when it names none
        bool finished = false;
        const int waits = job->inlineRun ? 0 : 1800;
        finished = threads::evtrace_finished(&events);
        for (int i = 0; i < waits && !finished; i++) {
            svcSleepThread(100'000'000);
            finished = threads::evtrace_finished(&events);
        }
        if (finished && events.empty()) events = newest_events_file();
        if (!finished) LOG("[yexp-prof] the event trace's writer has not finished%s: not copied", waits ? " after 180 s" : " (copies on the game thread: no wait)");
        else if (!events.empty())
            eventsCopied = done(copy_file(events, yexp::run_file("yexp-events.txt") + ".tmp"), "yexp-events.txt");
    }
    const double secs = double(armTicksToNs(armGetSystemTick() - t0)) / 1e9;
    LOG("[yexp-prof] copied=%d; text prof-samples.txt ok=%d records=%llu; events %s copied=%d; seconds=%.1f", copied ? 1 : 0,
        text ? 1 : 0, (unsigned long long)records, events.empty() ? "-" : events.c_str(), eventsCopied ? 1 : 0, secs);
    delete job;
}
void copy_thread_main(void* arg) {
    YEXP_MARK_THREAD(yexp::kRoleNone, "prof copy");  // (base/p8) the stats' host line
    run_copies(static_cast<CopyJob*>(arg));
    YEXP_MARK_THREAD_END();
}
// core 3 when the process may use it (no game thread there), else core 0 at the app's lowest priority (0x3F is
// refused for applications: 0x3B as the background shader list); on a refusal the copies run here, as before.
// (base/p8) cores::allowed(), the launch's mask + YEXP_CORE3: cores::core3() is also off with WWHD_CORE3=0, which every
// queue env sets (q-p7/02: "copy thread on core 0")
void start_copies(CopyJob* job) {
    static Thread t;  // (one run per session: never joined, it ends by itself)
    const int core = cores::allowed() ? 3 : 0;
    if (R_SUCCEEDED(threadCreate(&t, copy_thread_main, job, nullptr, 128 * 1024, 0x3B, core)) && R_SUCCEEDED(threadStart(&t))) {
        LOG("[yexp-prof] copy thread on core %d", core);
        return;
    }
    LOG("[yexp-prof] cannot start the copy thread: copies on the game thread");
    job->inlineRun = true;
    run_copies(job);
}
std::atomic<uint64_t> g_swap{0};      // game swaps so far
std::atomic<uint64_t> g_file_at{0};   // != 0: start at this swap (set once by the file trigger)
}  // namespace

namespace yexp {
// every file the game opens (guest path), any game thread
void prof_file_open(const std::string& path) {
    thread_sampler::hitch_file_opened(path.c_str());  // (base/p8) YEXP_HITCH_AT_FILE
    static const char* const part = getenv("YEXP_PROF_AT_FILE");
    if (!part || !*part || g_file_at.load(std::memory_order_relaxed) || path.find(part) == std::string::npos) return;
    static const long after = [] { const char* e = getenv("YEXP_PROF_AFTER_SWAPS"); const long n = e ? atol(e) : 600; return n > 0 ? n : 600L; }();
    uint64_t none = 0;
    const uint64_t at = g_swap.load(std::memory_order_relaxed) + uint64_t(after);
    if (g_file_at.compare_exchange_strong(none, at))
        LOG("[yexp-prof] %s opened at swap %llu: sampling starts at swap %llu", path.c_str(),
            (unsigned long long)g_swap.load(std::memory_order_relaxed), (unsigned long long)at);
}
// GX2SwapScanBuffers, the game's main thread
void prof_on_swap() {
    static const long fixed = [] { const char* e = getenv("YEXP_PROF_AT_SWAP"); return e ? atol(e) : 0L; }();
    const uint64_t now = g_swap.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t at = fixed > 0 ? uint64_t(fixed) : g_file_at.load(std::memory_order_relaxed);
    if (at == 0) return;
    static const double seconds = [] { const char* e = getenv("YEXP_PROF_S"); const double s = e ? atof(e) : 0; return s > 0 ? s : 30.0; }();
    static uint64_t swap0 = 0, tick0 = 0, cpu0 = 0;
    static int state = 0;  // 0 waiting, 1 sampling, 2 done
    const uint64_t swap = now;
    if (state == 0 && swap >= at) {
        mkdir("logs", 0777);  // the sampler writes logs/prof_<n>.samples under the home folder
        const std::string why = thread_sampler::start(seconds);
        if (!why.empty()) {
            LOG("[yexp-prof] not started at swap %llu: %s", (unsigned long long)swap, why.c_str());
            state = 2;
            return;
        }
        if (events_seconds() > 0) threads::evtrace_start(events_seconds());  // (base/cpuprof)
        swap0 = swap;
        tick0 = armGetSystemTick();
        cpu0 = cpu_ticks_self();
        state = 1;
        LOG("[yexp-prof] started at swap %llu for %.0f s", (unsigned long long)swap, seconds);
    } else if (state == 1) {
        const std::string st = thread_sampler::status();
        if (st == "running") return;
        const uint64_t n = swap - swap0;
        const double wall = double(armTicksToNs(armGetSystemTick() - tick0)) / 1e6;
        const double cpu = double(armTicksToNs(cpu_ticks_self() - cpu0)) / 1e6;
        state = 2;
        const size_t colon = st.find(".samples");
        CopyJob* job = new CopyJob;  // (owned by the copy thread)
        job->file = colon == std::string::npos ? std::string() : st.substr(0, colon + 8);
        LOG("[yexp-prof] done swaps=%llu wall_ms=%.1f main_cpu_ms=%.1f main_ms_f=%.3f file=%s (%s); copies on their own thread",
            (unsigned long long)n, wall, cpu, n ? cpu / double(n) : 0.0, job->file.c_str(), st.c_str());
        start_copies(job);
    }
}
}  // namespace yexp
#endif
