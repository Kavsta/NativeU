// thread_sampler.h on the Switch (docs/cpu-threading-plan.md, step 0.2): the frame threads ("game", the main thread,
// and "render") register at their start; the debug server's "profile <seconds>" samples them about 1000 times a
// second: each thread is paused (svcSetThreadActivity), its registers read (svcGetThreadContext3), and resumed. A
// sample keeps the pc, the lr and the frame-pointer chain inside the thread's stack. No allocation or lock while a
// thread is paused. Files: logs/prof_<n>.samples (the Windows backend's format, WWHDSAMP1, plus the executable's
// base on a "base" line) for tools/switch/main_profile.py. A counting build (WWHD_RECOMP_COUNT_CALLS, #65) also gets
// logs/prof_<n>.counts: the listed functions' calls during the run, for the cost per call.
// (base/p8) A timed run (start) and the hitch mode take a thread filter (YEXP_PROF_THREADS / YEXP_HITCH_THREADS: a comma
// list of tag prefixes, sampler_targets.h); the files are written by a writer thread of their own (the sampler never
// waits for the SD card: q-p7/02 got 21.6 rounds a second of 200 because every sample went through stdio's small
// buffer to the card), the sampler and its writer run on core 3 when the process may use it (cores::allowed()), and
// a timed run logs its rounds per second. Hitch mode: YEXP_HITCH_AT_FILE=<part of a guest path> starts it at the first
// open of such a file (the level) instead of frame 120; a frame is slow above max(threshold, 1.5 x the game's pace);
// exit_report() (the yexp exit) lets the writer finish (3 s at most) and logs what was written.
#include "thread_sampler.h"

#include <switch.h>

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <sys/stat.h>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "../runtime.h"
#include "cores_switch.h"
#include "host.h"
#include "sampler_targets.h"
#ifdef YEXP_HOME
#include "../yexp/yexp_home.h"
#include "../yexp/yexp_prof_text.h"
#include "../yexp/yexp_stats.h"  // (base/p8) the sampler and its writers on the stats' host line
#define TS_MARK(name) YEXP_MARK_THREAD(yexp::kRoleNone, name)
#define TS_MARK_END() YEXP_MARK_THREAD_END()
#else
#define TS_MARK(name)
#define TS_MARK_END()
#endif

// the recompiler's call counters (table.c; none unless the game code was made with WWHD_RECOMP_COUNT_CALLS)
extern "C" {
extern const unsigned g_recomp_count_n;
extern const uint32_t g_recomp_count_addrs[];
extern const uint8_t g_recomp_count_inline[];
extern unsigned long long g_recomp_counts[];
}
namespace render { uint64_t frame_count(); }

namespace thread_sampler {
namespace {
constexpr int kMaxThreads = 80;  // (scbl-nx: every guest thread with SCBL_PROFILE)
constexpr int kMaxFrames = 64;    // host frames (up to kMaxHost), then guest return addresses
constexpr int kMaxHost = 32;
constexpr uint64_t kGuestTag = 1ull << 63;  // a guest return address in a sample: kGuestTag | address
struct Sample {
    uint32_t thread;
    uint32_t count;
    uint64_t frames[kMaxFrames];
};
struct Target {
    Handle handle;
    char tag[16];
    const uint32_t* guestR1;  // the thread's Cpu r1, or null
    uint8_t gone;             // (yoshi-exp) exited (remove_current_thread; __atomic access: a run reads it unlocked)
};
bool target_gone(const Target& t) { return __atomic_load_n(&t.gone, __ATOMIC_ACQUIRE) != 0; }
std::mutex g_mu;  // registration
Target g_targets[kMaxThreads];
std::atomic<int> g_count{0};
std::atomic<bool> g_running{false};
// (g_mu held, no run going) the exited threads out of the list
void compact_locked() { g_count.store(compact_targets(g_targets, g_count.load(), target_gone)); }
std::string g_status = "not run";
std::mutex g_statusMu;
Thread g_thread;
bool g_threadMade = false;  // (joined and closed before the next run)
double g_seconds = 0;

uint64_t ticks_ns(uint64_t t) { return armTicksToNs(t); }

// pc, lr, then the frame-pointer chain (x29 -> {x29, x30}) while it stays inside the stack's mapping
uint32_t capture(const ThreadContext& c, uint64_t* out) {
    uint32_t n = 0;
    out[n++] = c.pc.x;
    if (c.lr) out[n++] = c.lr;
    MemoryInfo mi{};
    u32 page = 0;
    if (R_FAILED(svcQueryMemory(&mi, &page, c.sp))) return n;
    const uint64_t lo = mi.addr, hi = mi.addr + mi.size;
    uint64_t fp = c.fp;
    while (n < kMaxHost && fp >= lo && fp + 16 <= hi && (fp & 7) == 0) {
        const uint64_t* rec = reinterpret_cast<const uint64_t*>(fp);
        const uint64_t next = rec[0], ret = rec[1];
        if (!ret) break;
        out[n++] = ret;
        if (next <= fp) break;
        fp = next;
    }
    return n;
}

inline uint32_t guest_word(uint32_t a) {
    uint32_t v;
    memcpy(&v, ppc_mem_base_var + a, 4);
    return __builtin_bswap32(v);
}

// a word of the guest's stacks (MEM2 or the runtime's region, where the threads' stacks are)
inline bool stack_word(uint32_t a) {
    return (a & 3) == 0 && ((a >= mem::kMem2Start && a + 8 <= mem::kMem2End) ||
                            (a >= mem::kRuntimeStart && a + 8 <= mem::kRuntimeEnd));
}

// the guest stack from r1: frame -> back chain; the word after the back chain's frame is the return address the frame's
// function saved there (the PowerPC EABI's LR save word). Stops at a null or decreasing chain or outside guest RAM.
uint32_t capture_guest(uint32_t sp, uint64_t* out, uint32_t n) {
    for (int depth = 0; n < kMaxFrames && depth < 48; depth++) {
        if (!stack_word(sp)) break;
        const uint32_t next = guest_word(sp);
        if (next <= sp || !stack_word(next)) break;
        const uint32_t ret = guest_word(next + 4);
        if (ret >= 0x02000000u && ret < 0x10000000u) out[n++] = kGuestTag | ret;
        sp = next;
    }
    return n;
}

void set_status(const std::string& s) {
    std::lock_guard<std::mutex> lk(g_statusMu);
    g_status = s;
}

// one sample of thread i: paused, its context and stacks read, resumed (nothing allocated or locked meanwhile)
bool sample_thread(int i, Sample& s, uint64_t& pausedNs, uint64_t& worstNs, uint64_t& failed, Result& lastError) {
    s.thread = uint32_t(i);
    s.count = 0;
    const Handle h = g_targets[i].handle;
    const uint64_t t0 = armGetSystemTick();
    if (const Result ar = svcSetThreadActivity(h, ThreadActivity_Paused); R_FAILED(ar)) {
        failed++;
        lastError = ar;
        return false;
    }
    ThreadContext c;
    Result rc = svcGetThreadContext3(&c, h);
    for (int tries = 0; R_FAILED(rc) && tries < 50; tries++) {  // (the pause takes effect at the next switch)
        svcSleepThread(0);
        rc = svcGetThreadContext3(&c, h);
    }
    if (R_SUCCEEDED(rc)) {
        s.count = capture(c, s.frames);
        if (const uint32_t* r1 = g_targets[i].guestR1) s.count = capture_guest(*r1, s.frames, s.count);
    }
    svcSetThreadActivity(h, ThreadActivity_Runnable);
    const uint64_t ns = ticks_ns(armGetSystemTick() - t0);
    pausedNs += ns;
    if (ns > worstNs) worstNs = ns;
    if (R_FAILED(rc)) {
        failed++;
        lastError = rc;
        return false;
    }
    return true;
}

void write_sample(FILE* out, const Sample& s) {
    fwrite(&s.thread, 4, 1, out);
    fwrite(&s.count, 4, 1, out);
    fwrite(s.frames, 8, s.count, out);
}

// (base/p8) the header names the selected threads only: a sample's thread number is its index in `sel`
FILE* open_samples(const char* kind, const std::vector<int>& sel, char* path, size_t pathSize) {
    snprintf(path, pathSize, "logs/%s_%llu.samples", kind, (unsigned long long)(armGetSystemTick() / 19200000));
    FILE* out = fopen(path, "wb");
    if (!out) return nullptr;
    fprintf(out, "WWHDSAMP1 %d\n", int(sel.size()));
    for (int i : sel) fprintf(out, "%s\n", g_targets[i].tag);
    fprintf(out, "base %llx\n", (unsigned long long)host::executable_base());
    return out;
}

// (base/p8) the registered threads a run samples: every one, or those whose tag starts with an entry of the word's list
std::vector<int> selected(const char* word) {
    const char* list = getenv(word);
    std::vector<int> sel;
    const int n = g_count.load();
    for (int i = 0; i < n; i++)
        if (tag_selected(g_targets[i].tag, list)) sel.push_back(i);
    if (list && *list) LOG("[profile] %s=%s: %zu of %d threads", word, list, sel.size(), n);
    return sel;
}

// (base/p8) the sampler's threads: core 3 when the process may use it (no game thread there), else core 0 as before
int sampler_core() { return cores::allowed() ? 3 : 0; }

// (base/p8) a file written by a thread of its own: the sampler appends whole records to `pending` and wakes it; the
// file is opened for each write and closed after it (the console's file system refuses to read a file open for
// writing: the debug server's "get" during the session; a HOME close keeps what was written). Text (hitch mode in
// YEXP_HOME builds): the records also go to a text file (yexp_prof_text.h) through a 256 KiB stdio buffer.
struct BgWriter {
    static constexpr size_t kMaxPending = 16u << 20;  // bytes waiting; more are dropped (counted)
    std::mutex mu;
    std::vector<uint8_t> pending;
    uint64_t droppedBytes = 0;     // (mu)
    std::atomic<uint64_t> written{0}, textBytes{0}, textRecords{0};  // (writer thread; read at exit: review p8)
    std::atomic<bool> busy{false}, quit{false}, done{false};
    CondVar cv;
    Mutex cvMu;
    Thread thread;
    char path[96] = {};
    std::string textPath;           // "" = no text copy
    uint64_t textBase = 0;
    std::atomic<bool> textFailed{false};
    const char* name = "writer";

    void put(const std::vector<uint8_t>& chunk) {
        {
            std::lock_guard<std::mutex> lk(mu);
            if (pending.size() + chunk.size() <= kMaxPending) pending.insert(pending.end(), chunk.begin(), chunk.end());
            else droppedBytes += chunk.size();
        }
        condvarWakeOne(&cv);
    }
    size_t pending_bytes() {
        std::lock_guard<std::mutex> lk(mu);
        return pending.size();
    }
    void write_some(std::vector<uint8_t>& take) {
        {
            std::lock_guard<std::mutex> lk(mu);
            take.swap(pending);
            busy.store(!take.empty());
        }
        if (take.empty()) return;
        if (FILE* out = fopen(path, "ab")) {
            written += fwrite(take.data(), 1, take.size(), out);
            fclose(out);
        }
#ifdef YEXP_HOME
        if (!textPath.empty() && !textFailed) {
            static char buf[256 * 1024];  // (one text writer per session: the hitch mode's)
            FILE* t = fopen(textPath.c_str(), "a");
            if (t) setvbuf(t, buf, _IOFBF, sizeof buf);
            const long at = t ? ftell(t) : 0;
            uint64_t records = 0;
            const bool ok = t && yexp_prof_text::chunk_to_text(take.data(), take.size(), t, textBase, &records);
            textRecords += records;
            if (!ok) {
                textFailed = true;
                LOG("[profile] %s: %s not written (%s)", name, textPath.c_str(), t ? "damaged chunk" : "cannot open");
            }
            if (t) {
                fflush(t);
                const long end = ftell(t);
                if (end > at) textBytes += uint64_t(end - at);
                fclose(t);
            }
        }
#endif
        take.clear();
        busy.store(false);
    }
    static void run(void* arg) {
        BgWriter& w = *static_cast<BgWriter*>(arg);
        TS_MARK("sampler writer");
        std::vector<uint8_t> take;
        for (;;) {
            mutexLock(&w.cvMu);
            condvarWaitTimeout(&w.cv, &w.cvMu, 200'000'000ull);
            mutexUnlock(&w.cvMu);
            w.write_some(take);
            if (w.quit.load() && w.pending_bytes() == 0) break;
        }
        TS_MARK_END();
        w.done.store(true);
    }
    bool start(const char* who) {
        name = who;
        mutexInit(&cvMu);
        condvarInit(&cv);
        // below the game's threads (it only waits for the SD card)
        return R_SUCCEEDED(threadCreate(&thread, run, this, nullptr, 64 * 1024, 0x3B, sampler_core())) &&
               R_SUCCEEDED(threadStart(&thread));
    }
    // waits up to `ms` for what is pending to be written; true when nothing is left
    bool drain(uint64_t ms) {
        for (uint64_t t = 0; t < ms; t += 10) {
            if (pending_bytes() == 0 && !busy.load()) return true;
            condvarWakeOne(&cv);
            svcSleepThread(10'000'000);
        }
        return pending_bytes() == 0 && !busy.load();
    }
};

// logs/prof_<n>.counts beside the samples (WWHDCALLS1): the run's seconds and frames, then per counted function its
// canonical address, its calls during the run (every thread's) and 1 when its callers use an inline copy
void write_counts(const char* samplesPath, const std::vector<unsigned long long>& before, double seconds,
                  uint64_t frames) {
    std::string path(samplesPath);
    path.replace(path.size() - strlen(".samples"), std::string::npos, ".counts");
    FILE* f = fopen(path.c_str(), "w");
    if (!f) return;
    fprintf(f, "WWHDCALLS1\nseconds %.3f\nframes %llu\n", seconds, (unsigned long long)frames);
    for (unsigned i = 0; i < g_recomp_count_n; i++)
        fprintf(f, "%08X %llu %d\n", unsigned(g_recomp_count_addrs[i]), g_recomp_counts[i] - before[i],
                int(g_recomp_count_inline[i]));
    fclose(f);
    LOG("[profile] %s: calls of %u functions", path.c_str(), g_recomp_count_n);
}

void append(std::vector<uint8_t>& b, const Sample& s);
BgWriter g_timedWriter;  // (one timed run at a time: start() refuses while one runs)

void sampler_main(void*) {
    TS_MARK("sampler");
    const std::vector<int> sel = selected("YEXP_PROF_THREADS");
    const int n = int(sel.size());
    char path[96];
    FILE* out = n ? open_samples("prof", sel, path, sizeof path) : nullptr;
    if (!out) {
        set_status(n ? "cannot write logs/" : "no thread selected (YEXP_PROF_THREADS)");
        TS_MARK_END();
        g_running = false;
        return;
    }
    fclose(out);  // (the samples go through the writer thread from here)
    BgWriter& w = g_timedWriter;
    snprintf(w.path, sizeof w.path, "%s", path);
    w.written = 0;
    w.droppedBytes = 0;
    w.quit = false;
    w.done = false;
    const bool ownWriter = w.start("prof writer");
    // (plain counters, read while the game runs: a count can be off by the calls in flight)
    std::vector<unsigned long long> counts(g_recomp_counts, g_recomp_counts + g_recomp_count_n);
    const uint64_t firstFrame = render::frame_count();
    std::vector<uint8_t> chunk;
    chunk.reserve(256 * 1024);
    uint64_t samples = 0, failed = 0, pausedNs = 0, worstNs = 0, rounds = 0;
    const uint64_t start = armGetSystemTick();
    uint64_t lastHand = start;
    Result lastError = 0;
    // (scbl-nx) every guest thread (SCBL_PROFILE): a round every 5 ms keeps the file and the pauses small; (base/p8) a
    // filtered run of up to 8 threads: every ms
    const uint64_t intervalNs = round_interval_ns(n);
    std::vector<uint64_t> failedBy(n, 0);
    std::vector<FailStreak> streak(n);
    std::vector<uint8_t> dropped(n, 0);  // (yoshi-exp) exited during the run, or failing kDropAfter times in a row
    auto hand = [&](bool all) {  // the chunk to the writer (or, without one, straight to the file)
        if (chunk.empty()) return;
        if (ownWriter) w.put(chunk);
        else if (FILE* f = fopen(path, "ab")) {
            w.written += fwrite(chunk.data(), 1, chunk.size(), f);
            fclose(f);
        }
        chunk.clear();
        (void)all;
    };
    for (;;) {
        svcSleepThread(intervalNs);
        for (int j = 0; j < n; j++) {
            if (dropped[j]) continue;
            const int i = sel[j];
            if (target_gone(g_targets[i])) {
                dropped[j] = 1;
                continue;
            }
            Sample s{};
            const uint64_t f0 = failed;
            if (!sample_thread(i, s, pausedNs, worstNs, failed, lastError)) {
                failedBy[j] += failed - f0;
                if (streak[j].fail()) dropped[j] = 1;
                continue;
            }
            s.thread = uint32_t(j);  // (the header lists the selected threads)
            streak[j].ok();
            samples++;
            append(chunk, s);
        }
        rounds++;
        const uint64_t now = armGetSystemTick();
        const double elapsed = double(ticks_ns(now - start)) / 1e9;
        if (ticks_ns(now - lastHand) >= 100'000'000 || chunk.size() >= 192 * 1024) {
            hand(false);
            lastHand = now;
        }
        if (elapsed >= g_seconds) break;
    }
    hand(true);
    const double secs = double(ticks_ns(armGetSystemTick() - start)) / 1e9;
    if (ownWriter) {
        w.quit = true;
        condvarWakeOne(&w.cv);
        threadWaitForExit(&w.thread);
        threadClose(&w.thread);
    }
    if (g_recomp_count_n)
        write_counts(path, counts, secs, render::frame_count() - firstFrame);
    char b[320];
    snprintf(b, sizeof b, "%s: %llu samples, %llu failed (last 0x%x), paused %.1f us a sample (worst %.0f us); %llu rounds "
             "of %d threads in %.1f s = %.0f rounds/s (interval %llu us, core %d%s); %llu KiB written, %llu KiB dropped",
             path, (unsigned long long)samples, (unsigned long long)failed, unsigned(lastError),
             samples ? double(pausedNs) / 1e3 / double(samples + failed) : 0.0, double(worstNs) / 1e3,
             (unsigned long long)rounds, n, secs, secs > 0 ? double(rounds) / secs : 0.0,
             (unsigned long long)(intervalNs / 1000), sampler_core(), ownWriter ? "" : ", no writer thread",
             (unsigned long long)(w.written >> 10), (unsigned long long)(w.droppedBytes >> 10));
    LOG("[profile] %s", b);
    for (int j = 0; j < n; j++)
        if (failedBy[j] || dropped[j])
            LOG("[profile]   %s: %llu failed%s", g_targets[sel[j]].tag, (unsigned long long)failedBy[j],
                dropped[j] ? ", dropped (exited)" : "");
    set_status(b);
    TS_MARK_END();
    g_running = false;
}

// ---- hitch mode (docs/hitch-profiler-plan.md): logs/hitch_profile.flag on the SD card at the start. The frame threads
// are sampled every millisecond for the whole session into a ring of the last kRing rounds; a frame longer than the
// threshold (mark_frame, from the render thread's present) has its rounds written to logs/hitch_<n>.samples after a
// marker record, so the file holds only the slow frames, each with what every frame thread was doing in it.
constexpr const char* kFlag = "logs/hitch_profile.flag";
constexpr int kRing = 512;            // rounds kept (~0.5 s at one a millisecond: the longest frame written whole)
constexpr int kMaxMarks = 16;         // frames waiting to be written
constexpr uint32_t kMarker = 0xFFFFFFFEu;  // a marker record's "thread": frames {start tick, end tick, frame, rounds}
constexpr int kMaxWritten = 2000;     // slow frames written in a session (the file's bound, ~1 MB each at most)
struct Mark {
    uint64_t start, end, frame;
};
std::mutex g_markMu;
Mark g_marks[kMaxMarks];
int g_markCount = 0;
std::atomic<bool> g_hitchMode{false};
std::atomic<uint32_t> g_thresholdMs{40};
uint64_t g_droppedMarks = 0;  // (under g_markMu) frames not queued: the queue was full

// the file is written by its own thread (BgWriter): the sampler must not wait for the SD card (a warp's slow frames
// come in a row while the game loads from it, and a sampler blocked in fwrite took no samples in them: 34 of 136
// frames, console)
BgWriter g_hitchWriter;
// (base/p7, YEXP_HOME builds) YEXP_HITCH_MS=<ms>: hitch mode by env word (no card flag), and its records also go to the
// run folder as text (hitch-samples.txt, yexp_prof_text.h format: the remote agent serves .txt only). Written by the
// writer thread after each binary write. (base/p8) Through a 256 KiB stdio buffer: in q-p7/01 the text writer fell
// behind (fprintf per record through the default buffer) and the run ended with 143 of 347 slow frames still pending
// and the text file cut in a record (the binary side had dropped nothing).
bool g_hitchText = false;
std::atomic<uint64_t> g_hitchWritten{0}, g_hitchTruncated{0};  // (base/p8) frames written / longer than the ring (exit_report)
std::atomic<uint64_t> g_hitchSamples{0};

void append(std::vector<uint8_t>& b, const Sample& s) {
    const size_t at = b.size();
    b.resize(at + 8 + 8 * size_t(s.count));
    memcpy(b.data() + at, &s.thread, 4);
    memcpy(b.data() + at + 4, &s.count, 4);
    memcpy(b.data() + at + 8, s.frames, 8 * size_t(s.count));
}

void hitch_main(void*) {
    TS_MARK("sampler");
    const std::vector<int> sel = selected("YEXP_HITCH_THREADS");
    const int n = int(sel.size());
    char path[96];
    FILE* out = n ? open_samples("hitch", sel, path, sizeof path) : nullptr;
    if (!out) {
        LOG("[profile] hitch mode: %s", n ? "cannot write logs/" : "no thread selected (YEXP_HITCH_THREADS)");
        TS_MARK_END();
        g_hitchMode = false;
        g_running = false;
        return;
    }
    fclose(out);
    BgWriter& w = g_hitchWriter;
    snprintf(w.path, sizeof w.path, "%s", path);
#ifdef YEXP_HOME
    if (g_hitchText) {  // the text header now, from the binary one just written
        FILE* in = fopen(path, "rb");
        const std::string tp = yexp::run_file("hitch-samples.txt");
        FILE* t = fopen(tp.c_str(), "w");
        const bool ok = in && t && yexp_prof_text::header_to_text(in, t, &w.textBase);
        if (in) fclose(in);
        if (t) fclose(t);
        if (ok) w.textPath = tp;
        LOG("[profile] hitch mode: text copy %s", ok ? "hitch-samples.txt in the run folder" : "NOT made (header)");
    }
#endif
    if (!w.start("hitch mode")) {
        LOG("[profile] hitch mode: cannot start the writer thread");
        TS_MARK_END();
        g_hitchMode = false;
        g_running = false;
        return;
    }
    std::vector<uint8_t> chunk;
    LOG("[profile] hitch mode: %d threads sampled every ms on core %d, frames over max(%u ms, 1.5 x the game's pace) "
        "written to %s", n, sampler_core(), g_thresholdMs.load(), path);
    std::vector<Sample> ring(size_t(kRing) * n);
    std::vector<uint64_t> ringTick(kRing, 0);
    std::vector<uint8_t> ringOk(size_t(kRing) * n, 0);
    uint64_t round = 0, samples = 0, failed = 0, pausedNs = 0, worstNs = 0, written = 0, truncated = 0;
    uint64_t lastReport = armGetSystemTick();
    Result lastError = 0;
    std::vector<uint8_t> dropped(n, 0);  // (yoshi-exp) exited (no failure-streak drop here: the session-long mode
                                         // would lose a live thread for good after a short run of failures)
    for (;;) {
        svcSleepThread(1'000'000);
        const int slot = int(round % kRing);
        ringTick[slot] = armGetSystemTick();
        for (int j = 0; j < n; j++) {
            const int i = sel[j];
            Sample& s = ring[size_t(slot) * n + j];
            if (!dropped[j] && target_gone(g_targets[i])) {
                dropped[j] = 1;
                LOG("[profile] hitch mode: %s exited, no longer sampled", g_targets[i].tag);
            }
            const bool ok = !dropped[j] && sample_thread(i, s, pausedNs, worstNs, failed, lastError);
            if (ok) s.thread = uint32_t(j);  // (the header lists the selected threads)
            ringOk[size_t(slot) * n + j] = ok;
            samples += ok;
        }
        round++;
        // frames that ended before this round: their rounds to the file
        Mark marks[kMaxMarks];
        int count = 0;
        {
            std::lock_guard<std::mutex> lk(g_markMu);
            const uint64_t now = ringTick[slot];
            int keep = 0;
            for (int k = 0; k < g_markCount; k++) {
                if (g_marks[k].end <= now) marks[count++] = g_marks[k];
                else g_marks[keep++] = g_marks[k];
            }
            g_markCount = keep;
        }
        chunk.clear();
        for (int k = 0; k < count && written < uint64_t(kMaxWritten); k++) {
            const Mark& m = marks[k];
            const uint64_t first = round > uint64_t(kRing) ? round - kRing : 0;
            uint64_t inside = 0;
            for (uint64_t r = first; r < round; r++)
                if (const uint64_t t = ringTick[r % kRing]; t >= m.start && t <= m.end) inside++;
            if (ringTick[first % kRing] > m.start) truncated++;
            Sample marker{};
            marker.thread = kMarker;
            marker.count = 4;
            marker.frames[0] = m.start;
            marker.frames[1] = m.end;
            marker.frames[2] = m.frame;
            marker.frames[3] = inside;
            append(chunk, marker);
            for (uint64_t r = first; r < round; r++) {
                const int sl = int(r % kRing);
                if (ringTick[sl] < m.start || ringTick[sl] > m.end) continue;
                for (int j = 0; j < n; j++)
                    if (ringOk[size_t(sl) * n + j]) append(chunk, ring[size_t(sl) * n + j]);
            }
            written++;
            if (written == uint64_t(kMaxWritten)) LOG("[profile] hitch mode: %d slow frames written, no more", kMaxWritten);
        }
        g_hitchWritten.store(written, std::memory_order_relaxed);
        g_hitchTruncated.store(truncated, std::memory_order_relaxed);
        g_hitchSamples.store(samples, std::memory_order_relaxed);
        if (!chunk.empty()) w.put(chunk);
        // a line a minute: what it costs and what it wrote
        if (ticks_ns(armGetSystemTick() - lastReport) >= 60'000'000'000ull) {
            lastReport = armGetSystemTick();
            uint64_t notQueued, droppedBytes;
            {
                std::lock_guard<std::mutex> lk(g_markMu);
                notQueued = g_droppedMarks;
            }
            {
                std::lock_guard<std::mutex> lk(w.mu);
                droppedBytes = w.droppedBytes;
            }
            LOG("[profile] hitch mode: %llu slow frames written (%llu longer than the ring, %llu not queued, %llu KiB "
                "not written: the SD card behind, %llu KiB pending); %llu samples, %llu failed (last 0x%x), paused %.1f us "
                "a sample (worst %.0f us)",
                (unsigned long long)written, (unsigned long long)truncated, (unsigned long long)notQueued,
                (unsigned long long)(droppedBytes >> 10), (unsigned long long)(w.pending_bytes() >> 10),
                (unsigned long long)samples, (unsigned long long)failed, unsigned(lastError),
                samples ? double(pausedNs) / 1e3 / double(samples + failed) : 0.0, double(worstNs) / 1e3);
        }
    }
}

// (base/p8) YEXP_HITCH_AT_FILE: hitch mode waits for that file (start_flagged arms it, hitch_file_opened starts it)
std::atomic<bool> g_hitchArmed{false}, g_hitchFileSeen{false};
void start_hitch() {
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_count.load() == 0) {
            LOG("[profile] hitch mode: no frame thread registered yet");
            return;
        }
        if (g_running.exchange(true)) {
            // (review p8) a timed run is going: armed again, the next open of the file retries
            LOG("[profile] hitch mode: a timed run is going; hitch mode not started (retried at the next matching file)");
            g_hitchFileSeen = false;
            g_hitchArmed = true;
            return;
        }
        compact_locked();
    }
    if (g_threadMade) {  // (review p8: a finished timed run's thread, joined and closed as start() does)
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_threadMade = false;
    }
    // above the game's threads, as "profile"; it runs until the game ends ("profile" refuses meanwhile)
    Result rc = threadCreate(&g_thread, hitch_main, nullptr, nullptr, 64 * 1024, 0x28, sampler_core());
    if (R_SUCCEEDED(rc)) {
        g_threadMade = true;
        g_hitchMode = true;
        rc = threadStart(&g_thread);
    }
    if (R_FAILED(rc)) {
        g_hitchMode = false;
        g_running = false;
        LOG("[profile] hitch mode: cannot start its thread (0x%x)", unsigned(rc));
    }
}
}  // namespace

void add_current_thread(const char* tag) {
    std::lock_guard<std::mutex> lk(g_mu);
    const int i = g_count.load();
    if (i >= kMaxThreads) return;
    g_targets[i].handle = threadGetCurHandle();
    g_targets[i].guestR1 = nullptr;
    g_targets[i].gone = 0;
    snprintf(g_targets[i].tag, sizeof g_targets[i].tag, "%s", tag);
    g_count.store(i + 1);
}

void add_guest_thread(const char* tag, const uint32_t* r1) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_running.load()) return;  // (the sampler reads the list it saw at its start)
    const int i = g_count.load();
    if (i >= kMaxThreads) return;
    g_targets[i].handle = threadGetCurHandle();
    g_targets[i].guestR1 = r1;
    g_targets[i].gone = 0;
    snprintf(g_targets[i].tag, sizeof g_targets[i].tag, "%s", tag);
    g_count.store(i + 1);
}

void remove_current_thread() {
    std::lock_guard<std::mutex> lk(g_mu);
    const Handle h = threadGetCurHandle();
    const int n = g_count.load();
    bool found = false;
    for (int i = 0; i < n; i++)
        if (g_targets[i].handle == h && !target_gone(g_targets[i])) {
            __atomic_store_n(&g_targets[i].gone, 1, __ATOMIC_RELEASE);
            found = true;
        }
    if (found && !g_running.load()) compact_locked();  // (a run going: it skips the entry; out at the next start)
}

void set_guest_stack(const uint32_t* r1) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (const int i = g_count.load(); i > 0) g_targets[i - 1].guestR1 = r1;
}

std::string start(double seconds) {
    {
        std::lock_guard<std::mutex> lk(g_mu);  // (the list is compacted only under g_mu and with no run going)
        if (g_count.load() == 0) return "no thread registered yet";
        if (g_running.exchange(true)) return "already running";
        compact_locked();
        if (g_count.load() == 0) {
            g_running = false;
            return "no thread registered yet";
        }
    }
    if (g_threadMade) {
        threadWaitForExit(&g_thread);
        threadClose(&g_thread);
        g_threadMade = false;
    }
    g_seconds = seconds > 0 ? seconds : 10;
    set_status("running");
    // core 3 when allowed, else core 0 (the main thread has core 1, the render thread core 2), above the game's threads
    Result rc = threadCreate(&g_thread, sampler_main, nullptr, nullptr, 64 * 1024, 0x28, sampler_core());
    if (R_SUCCEEDED(rc)) {
        g_threadMade = true;
        rc = threadStart(&g_thread);
    }
    if (R_FAILED(rc)) {
        g_running = false;
        return "cannot start its thread";
    }
    LOG("[profile] sampling %d threads for %.0f s", g_count.load(), g_seconds);
    return "";
}

void start_flagged() {
    bool byWord = false;
#ifdef YEXP_HOME
    // (base/p7) YEXP_HITCH_MS=<20..1000>: the same mode without the card flag, text copy in the run folder
    if (const char* e = getenv("YEXP_HITCH_MS"); e && *e) {
        const unsigned long v = strtoul(e, nullptr, 10);
        if (v >= 20 && v <= 1000) {
            g_thresholdMs = unsigned(v);
            g_hitchText = true;
            byWord = true;
            mkdir("logs", 0777);  // (rig review: without the card flag file the home may have no logs/ folder yet)
        } else
            LOG("[profile] hitch mode: YEXP_HITCH_MS=%s refused (20..1000)", e);
    }
#endif
    if (!byWord) {
        FILE* f = fopen(kFlag, "r");
        if (!f) return;
        unsigned ms = 0;
        if (fscanf(f, "%u", &ms) == 1 && ms >= 20 && ms <= 1000) g_thresholdMs = ms;  // (an empty file: 40 ms)
        fclose(f);
    }
    // (base/p8) YEXP_HITCH_AT_FILE=<part of a guest path>: from the first open of such a file (the level), not from here
    if (const char* at = getenv("YEXP_HITCH_AT_FILE"); at && *at) {
        g_hitchArmed = true;
        if (!g_hitchFileSeen.load()) {
            LOG("[profile] hitch mode: waits for a file with \"%s\" (YEXP_HITCH_AT_FILE)", at);
            return;
        }
        if (!g_hitchArmed.exchange(false)) return;  // (the file came meanwhile: started there)
    }
    start_hitch();
}

void hitch_file_opened(const char* path) {
    static const char* const part = getenv("YEXP_HITCH_AT_FILE");
    if (!part || !*part || !path || !strstr(path, part) || g_hitchFileSeen.exchange(true)) return;
    if (!g_hitchArmed.exchange(false)) return;  // (before frame 120: start_flagged starts it at once)
    LOG("[profile] hitch mode: %s opened, sampling starts", path);
    start_hitch();
}

void exit_report() {
    if (!g_hitchMode.exchange(false)) return;  // (review p8: no new slow frames queued while the writer drains)
    BgWriter& w = g_hitchWriter;
    const bool drained = w.drain(3000);
    uint64_t droppedBytes, notQueued;
    {
        std::lock_guard<std::mutex> lk(w.mu);
        droppedBytes = w.droppedBytes;
    }
    {
        std::lock_guard<std::mutex> lk(g_markMu);
        notQueued = g_droppedMarks;
    }
    LOG("[profile] hitch mode at exit: %llu slow frames written (%llu longer than the ring, %llu not queued), %llu samples; "
        "%s %llu KiB, text %llu KiB (%llu records%s); %llu KiB dropped, %llu KiB still pending%s",
        (unsigned long long)g_hitchWritten.load(), (unsigned long long)g_hitchTruncated.load(),
        (unsigned long long)notQueued, (unsigned long long)g_hitchSamples.load(), w.path,
        (unsigned long long)(w.written.load() >> 10), (unsigned long long)(w.textBytes.load() >> 10),
        (unsigned long long)w.textRecords.load(), w.textFailed.load() ? ", FAILED" : "", (unsigned long long)(droppedBytes >> 10),
        (unsigned long long)(w.pending_bytes() >> 10), drained ? "" : " (the writer did not finish in 3 s)");
}

void mark_frame(uint64_t startTick, uint64_t endTick, uint64_t frame, uint32_t interval) {
    if (!g_hitchMode.load(std::memory_order_relaxed)) return;
    if (armTicksToNs(endTick - startTick) < hitch_threshold_ns(g_thresholdMs.load(std::memory_order_relaxed), interval)) return;
    std::lock_guard<std::mutex> lk(g_markMu);
    if (g_markCount < kMaxMarks) g_marks[g_markCount++] = {startTick, endTick, frame};
    else g_droppedMarks++;
}

std::string status() {
    if (g_hitchMode) return "hitch mode (logs/hitch_profile.flag or YEXP_HITCH_MS) until the game ends";
    std::lock_guard<std::mutex> lk(g_statusMu);
    return g_running ? "running" : g_status;
}

}  // namespace thread_sampler
