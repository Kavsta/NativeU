#pragma once
// nxresolve1 (fablesplit step 1) NWIIU_NX_RESOLVE_AHEAD=1|verify (default off; "profile" = the nxresolve0 counters,
// runtime/render_resolve_profile.h). Needs NWIIU_RENDER_THREAD=1.
//
// Two-stage render: a helper thread (Switch role `resolve`, core 2, below the Cafe worker) runs stage 1 of each queued
// draw ahead of the render thread: shader lookup, geometry lookup, vertex decode, index expansion (S1). The render
// thread runs stage 2 (targets, textures, uniforms, raster, GPU calls; S2) from the stored result.
//
// Ownership, not locks on caches: one mutex (the baton) owns every S1 member of the renderer. S1 runs only under it,
// in ring order, one command at a time, on whichever thread holds it:
//   - the helper resolves ticket resolved()+1 when it is queued, within `lead` tickets of the oldest unfinished one,
//     and of kind `ahead` (a plain draw whose S1 reads nothing S2 writes).
//   - the render thread, reaching a draw the helper has not resolved yet, takes the baton and resolves it itself
//     (helper starved = today's behaviour, one thread).
//   - a `barrier` command (anything else: swap, clear, surface op, stream-out draw, ...) runs whole on the render
//     thread under the baton, and the helper does not pass it before it is done. So S2 work that touches S1 state
//     (invalidates, swaps, frame-end housekeeping) happens at the command's own position in the ring.
// Guest memory: a command's inputs are behind the ring head, and every fence waits on *completed*, so reading them
// earlier than today is covered by the same rule that protects the render thread.
//
// Pure (no renderer types): the ticket protocol, the helper loop and the counters. Unit tested with a model in
// tests/render_resolve_test.cpp (also under TSan); the renderer side is in wiiu_renderer.h (search nxresolve1).

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "runtime/wait_sites.h"  // yoshiwaits: baton tag

namespace nwii::runtime::resolve {

enum class Mode : uint8_t { off, on, verify };

// "1" = on, "verify" = on + the render thread recomputes every helper result and compares (bad=). Anything else
// (including "profile", which nxresolve0 owns) = off.
inline Mode parse_mode(const char* value) {
    if (value == nullptr) return Mode::off;
    if (std::strcmp(value, "1") == 0) return Mode::on;
    if (std::strcmp(value, "verify") == 0) return Mode::verify;
    return Mode::off;
}
inline const char* mode_name(Mode m) { return m == Mode::on ? "1" : m == Mode::verify ? "verify" : "off"; }

// NWIIU_NX_RESOLVE_LEAD: how many tickets the helper may run ahead of the oldest unfinished command. Each one holds a
// result slot (its decoded streams keep their capacity), so it is bounded. Power of two in [2, 256]; default 32.
inline uint32_t parse_lead(const char* value) {
    if (value == nullptr || value[0] == '\0') return 32;
    char* end = nullptr;
    const long v = std::strtol(value, &end, 10);
    if (end == value || *end != '\0' || v < 2) return 32;
    uint32_t lead = 2;
    while (lead < static_cast<uint32_t>(std::min<long>(v, 256))) lead <<= 1;
    return lead;
}

enum class Kind : uint8_t { ahead, barrier };

// What one helper_step did (the loop parks on everything but `resolved`).
enum class Step : uint8_t { resolved, idle_empty, idle_lead, wait_barrier, stopped };

// Counters for one window (per 300 swaps). S2 fields are written by the render thread only, helper fields by
// whichever thread holds the baton; window() runs on the render thread under the baton.
struct Counters {
    uint64_t helper{}, self{}, pass{}, redo{}, bad{}, verified{};
    uint64_t lead_sum{}, lead_max{};
    uint64_t baton_wait_ns{}, s1_ns{}, s1_self_ns{}, idle_ns{};
};

class Coordinator {
public:
    explicit Coordinator(uint32_t lead) : lead_(lead < 1 ? 1 : lead) {}
    Coordinator(const Coordinator&) = delete;
    Coordinator& operator=(const Coordinator&) = delete;

    uint32_t lead() const { return lead_; }

    // ---- baton ----
    std::mutex& baton() { return baton_; }
    // Last ticket whose S1 is done (by either thread) or that ran whole on the render thread. Written under the baton,
    // read anywhere (the helper's park recheck).
    uint64_t resolved() const { return resolved_.load(std::memory_order_seq_cst); }
    void mark(uint64_t ticket) {
        resolved_.store(ticket, std::memory_order_seq_cst);
    }
    // After a reset of the ring (never in normal play): the next ticket the render thread executes is `ticket` + 1.
    void rebase(uint64_t ticket) { resolved_.store(ticket, std::memory_order_seq_cst); }

    // ---- helper parking ----
    // Any thread, after it changed something the helper may wait on (a commit, a completion, a barrier mark). One
    // seq_cst load when the helper is running.
    void kick() {
        if (!parked_.load(std::memory_order_seq_cst)) return;
        std::lock_guard lock(park_mutex_);
        wake_ = true;
        park_cv_.notify_one();
    }
    // Helper. `recheck` re-reads the condition it is waiting on after the parked flag is published (so a kick that
    // raced with parking is not lost); `max` bounds the sleep (a lost kick costs at most this).
    template <class Recheck>
    void park(Recheck&& recheck, std::chrono::microseconds max) {
        parked_.store(true, std::memory_order_seq_cst);
        if (recheck() || stop_.load(std::memory_order_seq_cst)) {
            parked_.store(false, std::memory_order_seq_cst);
            return;
        }
        std::unique_lock lock(park_mutex_);
        park_cv_.wait_for(lock, max, [&] { return wake_ || stop_.load(std::memory_order_seq_cst); });
        wake_ = false;
        parked_.store(false, std::memory_order_seq_cst);
    }
    void stop() {
        stop_.store(true, std::memory_order_seq_cst);
        std::lock_guard lock(park_mutex_);
        wake_ = true;
        park_cv_.notify_all();
    }
    bool stopping() const { return stop_.load(std::memory_order_seq_cst); }

    Counters& counters() { return counters_; }  // see Counters for who writes which field

private:
    const uint32_t lead_;
    std::mutex baton_;
    alignas(64) std::atomic<uint64_t> resolved_{0};
    alignas(64) std::atomic<bool> parked_{false};
    std::atomic<bool> stop_{false};
    std::mutex park_mutex_;
    std::condition_variable park_cv_;
    bool wake_{};
    Counters counters_;
};

inline uint64_t now_ns() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
            .count());
}

// The baton with the render thread's wait time counted (S2 side).
class S2Baton {
public:
    explicit S2Baton(Coordinator& c) : c_(c) {
        if (!c_.baton().try_lock()) {
            const waitsite::TagScope tag(waitsite::kBaton);  // yoshiwaits
            const uint64_t t0 = now_ns();
            c_.baton().lock();
            c_.counters().baton_wait_ns += now_ns() - t0;
        }
    }
    ~S2Baton() { c_.baton().unlock(); }
    S2Baton(const S2Baton&) = delete;
    S2Baton& operator=(const S2Baton&) = delete;

private:
    Coordinator& c_;
};

// One helper step: resolve at most one command. Source (all called by the helper):
//   uint64_t submitted()      newest published ticket
//   uint64_t completed()      tickets the render thread finished
//   bool failed()             the ring failed (stop for good)
//   Kind kind(uint64_t t)     reads only the queued command and fixed configuration
//   void resolve(uint64_t t)  S1 of ticket t into its result slot; called under the baton
template <class Source>
Step helper_step(Coordinator& c, Source& src) {
    std::unique_lock lock(c.baton());
    if (c.stopping() || src.failed()) return Step::stopped;
    const uint64_t t = c.resolved() + 1;
    if (t > src.submitted()) return Step::idle_empty;
    const uint64_t done = src.completed();
    if (t > done + c.lead()) return Step::idle_lead;
    if (src.kind(t) == Kind::barrier) return Step::wait_barrier;
    const uint64_t t0 = now_ns();
    src.resolve(t);
    c.mark(t);
    auto& k = c.counters();
    k.s1_ns += now_ns() - t0;
    ++k.helper;
    const uint64_t lead = t - done;
    k.lead_sum += lead;
    k.lead_max = std::max(k.lead_max, lead);
    return Step::resolved;
}

// The helper thread's body. Returns on stop() or a failed ring.
template <class Source>
void helper_loop(Coordinator& c, Source& src, std::chrono::microseconds max_park = std::chrono::microseconds(2000)) {
    for (;;) {
        const Step s = helper_step(c, src);
        if (s == Step::resolved) continue;
        if (s == Step::stopped) return;
        const uint64_t want = c.resolved() + 1;
        const uint64_t t0 = now_ns();
        c.park(
            [&] {
                if (src.failed()) return true;
                switch (s) {
                case Step::idle_empty: return src.submitted() >= want;
                case Step::idle_lead: return src.completed() + c.lead() >= want;
                case Step::wait_barrier: return c.resolved() >= want;
                default: return true;
                }
            },
            max_park);
        const uint64_t idle = now_ns() - t0;
        std::lock_guard lock(c.baton());
        c.counters().idle_ns += idle;
    }
}

// Every 300 swaps (render thread, under the baton): the resolve: line, then the window resets.
//   resolve: swap= mode= cmds/f= draws/f= helper/f= self/f= pass/f= redo/f= lead_avg= lead_max= baton_wait_us/f=
//            s1_ms/f= s1_self_ms/f= s2_ms/f= helper_idle_ms/f= bad= verified/f= render_ms/f= main_ms/f=
// helper/self = draws whose S1 ran on the helper / on the render thread; pass = barrier commands; redo = draws S2
// re-resolved (its state was not the queued one). s1 = helper S1 wall, s1_self = render-thread S1 wall, s2 = render
// wall minus s1_self. render/main = thread CPU (from nxresolve0's clock; -1 = no baseline).
inline std::string window_line(uint64_t swap, Mode mode, uint64_t commands, uint64_t draws, uint64_t busy_ns,
                               double render_ms, double main_ms, Counters& k, double frames = 300.0) {
    const auto f = [&](uint64_t v) { return static_cast<double>(v) / frames; };
    const auto ms = [&](uint64_t ns) { return static_cast<double>(ns) / frames / 1e6; };
    const double lead_avg = k.helper ? static_cast<double>(k.lead_sum) / static_cast<double>(k.helper) : 0.0;
    const uint64_t s2 = busy_ns > k.s1_self_ns ? busy_ns - k.s1_self_ns : 0;
    char line[520];
    std::snprintf(line, sizeof line,
                  "resolve: swap=%llu mode=%s cmds/f=%.1f draws/f=%.1f helper/f=%.1f self/f=%.1f pass/f=%.1f "
                  "redo/f=%.2f lead_avg=%.1f lead_max=%llu baton_wait_us/f=%.1f s1_ms/f=%.2f s1_self_ms/f=%.2f "
                  "s2_ms/f=%.2f helper_idle_ms/f=%.2f bad=%llu verified/f=%.1f render_ms/f=%.2f main_ms/f=%.2f",
                  static_cast<unsigned long long>(swap), mode_name(mode), f(commands), f(draws), f(k.helper),
                  f(k.self), f(k.pass), f(k.redo), lead_avg, static_cast<unsigned long long>(k.lead_max),
                  static_cast<double>(k.baton_wait_ns) / frames / 1e3, ms(k.s1_ns), ms(k.s1_self_ns), ms(s2),
                  ms(k.idle_ns), static_cast<unsigned long long>(k.bad), f(k.verified), render_ms, main_ms);
    const uint64_t bad = k.bad;
    k = Counters{};
    k.bad = bad;  // bad= is a running total (any non-zero is a stop)
    return line;
}

// ---- nxresolves2 (fabletitle brief 2): NWIIU_NX_RESOLVE_S2=<parts>|verify|profile (default off) ----------------
// Stage-2 work that is a pure function of the queued command and its captured bytes, moved to the helper. Needs
// NWIIU_NX_RESOLVE_AHEAD=1|verify (the helper). Tokens, separated by ',' or '|':
//   uni      the packed uniform images (UNIFORM_DIRECT=1 path), built only from captured bytes; stage 2 adopts them
//   desc     the captured spans of the draw's descriptors / samplers (texture units + colour / depth targets);
//            stage 2 reads the same pointers without the snapshot search
//   so       parsed, not built (the stream-out compute runs in so_flush / on the guest thread, not in stage 2)
//   all      uni,desc
//   verify   the built parts (all when none is named) + stage 2 recomputes them and compares (s2bad=), draws with
//            its own result
//   profile  counters only: s2_ms/f split into tex / uni / so / emit (clock marks in this mode only)
struct S2Config {
    bool uni{}, desc{}, so{}, verify{}, profile{};
    bool parts() const { return uni || desc; }
    bool on() const { return uni || desc || verify || profile; }
};
inline S2Config parse_s2(const char* value) {
    S2Config c;
    if (value == nullptr || value[0] == '\0' || std::strcmp(value, "0") == 0) return c;
    std::string v(value);
    size_t at = 0;
    bool named = false;
    while (at <= v.size()) {
        size_t end = v.find_first_of(",|", at);
        if (end == std::string::npos) end = v.size();
        const std::string t = v.substr(at, end - at);
        if (t == "uni") c.uni = named = true;
        else if (t == "desc") c.desc = named = true;
        else if (t == "so") c.so = named = true;
        else if (t == "all") c.uni = c.desc = named = true;
        else if (t == "verify") c.verify = true;
        else if (t == "profile" || t == "1") c.profile = true;
        at = end + 1;
    }
    if (c.verify && !named) c.uni = c.desc = true;
    return c;
}
inline std::string s2_name(const S2Config& c) {
    std::string s;
    const auto add = [&](bool on, const char* t) {
        if (!on) return;
        if (!s.empty()) s += ',';
        s += t;
    };
    add(c.uni, "uni");
    add(c.desc, "desc");
    add(c.so, "so");
    add(c.verify, "verify");
    add(c.profile, "profile");
    return s.empty() ? "off" : s;
}

// Stage-2 counters for one window. Render-thread fields (`r_`) are written only by the render thread (outside the
// baton is fine: the helper never touches them); helper fields (`h_`) under the baton. Reset by s2_line (render
// thread, under the baton).
struct S2Counters {
    uint64_t r_tex_ns{}, r_uni_ns{}, r_so_ns{}, r_emit_ns{};
    uint64_t r_uni_used{}, r_desc_used{}, r_span_hits{}, r_span_miss{}, r_verified{};
    uint64_t h_uni{}, h_uni_refused{}, h_desc{}, h_ns{};
    uint64_t bad{};  // running total
};
// Appended to the resolve: line when the word is on:
//   s2=<parts> s2_tex_ms/f= s2_uni_ms/f= s2_so_ms/f= s2_emit_ms/f= (profile only) s2h_uni/f= s2h_uni_no/f=
//   s2h_desc/f= s2h_ms/f= s2_uni_used/f= s2_desc_used/f= span_hit/f= span_miss/f= s2_verified/f= s2bad=
inline std::string s2_line(const S2Config& c, S2Counters& k, double frames = 300.0) {
    const auto f = [&](uint64_t v) { return static_cast<double>(v) / frames; };
    const auto ms = [&](uint64_t ns) { return static_cast<double>(ns) / frames / 1e6; };
    char line[520];
    int n = std::snprintf(line, sizeof line, " s2=%s", s2_name(c).c_str());
    if (c.profile && n > 0 && n < static_cast<int>(sizeof line))
        n += std::snprintf(line + n, sizeof line - n, " s2_tex_ms/f=%.2f s2_uni_ms/f=%.2f s2_so_ms/f=%.2f s2_emit_ms/f=%.2f",
                           ms(k.r_tex_ns), ms(k.r_uni_ns), ms(k.r_so_ns), ms(k.r_emit_ns));
    if (n > 0 && n < static_cast<int>(sizeof line))
        std::snprintf(line + n, sizeof line - n,
                      " s2h_uni/f=%.1f s2h_uni_no/f=%.1f s2h_desc/f=%.1f s2h_ms/f=%.2f s2_uni_used/f=%.1f "
                      "s2_desc_used/f=%.1f span_hit/f=%.1f span_miss/f=%.1f s2_verified/f=%.1f s2bad=%llu",
                      f(k.h_uni), f(k.h_uni_refused), f(k.h_desc), ms(k.h_ns), f(k.r_uni_used), f(k.r_desc_used),
                      f(k.r_span_hits), f(k.r_span_miss), f(k.r_verified), static_cast<unsigned long long>(k.bad));
    const uint64_t bad = k.bad;
    k = S2Counters{};
    k.bad = bad;
    return line;
}

// nxresolves2 desc: (address, size) -> the captured span the command's snapshot view returns for it (nullptr =
// not captured), filled by the helper from the same view stage 2 builds. Open addressing, fixed size, no heap.
class SpanMemo {
public:
    static constexpr uint32_t kSlots = 128;  // power of two; at most kMax entries (load <= 1/2)
    static constexpr uint32_t kMax = 64;
    void clear() {
        if (count_ == 0) return;
        for (uint32_t i = 0; i < count_; ++i) used_[slot_of_[i]] = false;
        count_ = 0;
    }
    uint32_t size() const { return count_; }
    // false: full, or the key is already in (the first value stays: both came from the same view)
    bool put(uint32_t address, uint32_t bytes, const uint8_t* p) {
        if (count_ >= kMax) return false;
        for (uint32_t i = hash(address, bytes);; i = (i + 1) & (kSlots - 1)) {
            if (!used_[i]) {
                used_[i] = true;
                key_[i] = {address, bytes};
                ptr_[i] = p;
                slot_of_[count_++] = static_cast<uint8_t>(i);
                return true;
            }
            if (key_[i].a == address && key_[i].n == bytes) return false;
        }
    }
    bool find(uint32_t address, uint32_t bytes, const uint8_t*& p) const {
        if (count_ == 0) return false;
        for (uint32_t i = hash(address, bytes);; i = (i + 1) & (kSlots - 1)) {
            if (!used_[i]) return false;
            if (key_[i].a == address && key_[i].n == bytes) {
                p = ptr_[i];
                return true;
            }
        }
    }
    template <class Fn>
    void each(Fn&& fn) const {
        for (uint32_t i = 0; i < count_; ++i) fn(key_[slot_of_[i]].a, key_[slot_of_[i]].n, ptr_[slot_of_[i]]);
    }
    // tests / negative control only
    void corrupt_first(intptr_t delta) {
        for (uint32_t i = 0; i < count_; ++i)
            if (ptr_[slot_of_[i]] != nullptr) {
                ptr_[slot_of_[i]] += delta;
                return;
            }
    }

private:
    static uint32_t hash(uint32_t a, uint32_t n) {
        return static_cast<uint32_t>(((uint64_t{a} ^ (uint64_t{n} << 32)) * 0x9E3779B97F4A7C15ull) >> 57) & (kSlots - 1);
    }
    struct Key {
        uint32_t a, n;
    };
    bool used_[kSlots]{};
    Key key_[kSlots]{};
    const uint8_t* ptr_[kSlots]{};
    uint8_t slot_of_[kMax]{};
    uint32_t count_{};
};

}  // namespace nwii::runtime::resolve
