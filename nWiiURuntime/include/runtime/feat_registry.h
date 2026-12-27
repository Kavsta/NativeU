// featlog (2026-12-26): one record per NWIIU_* word, so a run log proves which features were really on.
//
// Every NWIIU_* read goes through one getter: the process getenv is hooked (NX: ld --wrap=getenv/setenv in
// platform/switch/src/nx_feat_wrap.cpp; macOS: getenv/setenv defined in src/feat_registry.cpp, forwarding to libc
// through dlsym(RTLD_NEXT)). The hook records, per word: name, value, where it came from (the loader that set it, see
// Source), how often the runtime read it, and an explicit IGNORED reason when code refuses it ("needs charger",
// "overridden by X", ...). Evidence counters (Ev) count real use: a word that is ON but whose counters stay 0 is
// flagged ON-UNUSED; a word that is set but never read is UNUSED (typo / dead word / not in this build).
//
// Log lines (formatted here, printed by the platform):
//   nxfeat: <WORD>=<value> src=<source> dec=<ON|OFF|IGNORED|UNUSED|ON-UNUSED|PENDING> reads=<n> [over=..] [why=..] [use=..]
//   nxfeat-default: <n> words read unset: A B C ...   (final passes only)
//   nxfeat-use: <WORD> <count> <unit> [ON-UNUSED] [detail]
//   nxfeat-summary: pass=<p> words=<n> on=<n> off=<n> ignored=<n> unused=<n> on_unused=<n> pending=<n> default_read=<n> | ...
// Cost: one hash probe under a spin lock per getenv of an NWIIU_ word, relaxed atomic adds for evidence.
#pragma once

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

namespace nwii::runtime::feat {

// Who set a word. Loaders open a SourceScope; a setenv outside one is `runtime` (code deriving a word).
enum class Source : uint8_t { none = 0, env, base, folder, profile, bench, defaults, game, runtime };
inline const char* source_name(Source s) {
    switch (s) {
    case Source::env: return "env";            // process environment (launcher / shell)
    case Source::base: return "base";          // NX: <title>/env.txt (card base)
    case Source::folder: return "folder";      // NX: <NRO folder>/env.txt overlay
    case Source::profile: return "profile";    // NX: picker profile <folder>/profiles/<name>.txt
    case Source::bench: return "bench";        // NX: bench chain arm env
    case Source::defaults: return "defaults";  // NX: env_defaults.h bring-up defaults (unset only)
    case Source::game: return "game";          // NWIIU_PROFILE rows (built-in or title toml, unset only)
    case Source::runtime: return "runtime";    // set by runtime code
    default: return "default";                 // never set: the code's default
    }
}

enum class Decision : uint8_t { on, off, ignored, unused, on_unused, pending };
inline const char* decision_name(Decision d) {
    switch (d) {
    case Decision::on: return "ON";
    case Decision::off: return "OFF";
    case Decision::ignored: return "IGNORED";
    case Decision::unused: return "UNUSED";
    case Decision::on_unused: return "ON-UNUSED";
    default: return "PENDING";
    }
}

// A word is on when set to anything but "", "0", "off", "false", "no" (case as written in env files).
inline bool value_on(const char* raw) {
    if (raw == nullptr || raw[0] == '\0') return false;
    for (const char* f : {"0", "off", "OFF", "false", "no"})
        if (std::strcmp(raw, f) == 0) return false;
    return true;
}

struct Facts {
    bool read = false;         // the runtime asked for it (getenv outside a QuietScope)
    bool present = false;      // set in the environment now
    const char* raw = nullptr; // current value (nullptr = unset)
    bool ignored = false;      // code refused it (reason recorded)
    int primary = 0;           // evidence counters that prove use
    uint64_t primary_sum = 0;  // their total
    bool final_pass = false;   // runtime init done: unread = UNUSED (else PENDING)
};
inline Decision decide(const Facts& f) {
    if (!f.read) return f.present ? (f.final_pass ? Decision::unused : Decision::pending) : Decision::off;
    if (f.ignored) return Decision::ignored;
    if (!value_on(f.raw)) return Decision::off;
    if (f.final_pass && f.primary > 0 && f.primary_sum == 0) return Decision::on_unused;
    return Decision::on;
}

// Evidence counters: (id, word, unit, primary). primary = proves the feature ran; others are detail (diffs, opens).
#define NWIIU_FEAT_EVIDENCE(X)                                       \
    X(so_fast_jobs, "NWIIU_SO_FAST", "jobs", true)                   \
    X(so_fast_diff, "NWIIU_SO_FAST", "verify_diffs", false)          \
    X(so_spec_jobs, "NWIIU_SO_SPEC", "jobs", true)                   \
    X(so_spec_diff, "NWIIU_SO_SPEC", "verify_diffs", false)          \
    X(so_gather_jobs, "NWIIU_SO_GATHER_ONCE", "jobs", true)          \
    X(pak_open, "NWIIU_NX_PAK", "opened", false)                     \
    X(pak_hits, "NWIIU_NX_PAK", "hits", true)                        \
    X(hw_alpha_shaders, "NWIIU_NX_HW_ALPHA", "shaders", true)        \
    X(pred_variant_hits, "NWIIU_NX_PRED_VARIANTS", "hits", true)     \
    X(timed_park_waits, "NWIIU_NX_TIMED_PARK", "waits", true)        \
    X(import_slot_tables, "NWIIU_NX_IMPORT_SLOTS", "tables", false)  \
    X(import_slot_hits, "NWIIU_NX_IMPORT_SLOTS", "hits", true)       \
    X(leaf_fast_hits, "NWIIU_NX_LEAF_FAST", "hits", true)            \
    X(resolve_batons, "NWIIU_NX_RESOLVE_AHEAD", "batons", true)      \
    X(audio_direct_frames, "NWIIU_AUDIO_DIRECT", "frames", true)     \
    X(render_bound_sweeps, "NWIIU_NX_RENDER_BOUND", "sweeps", true)  \
    X(render_bound_trims, "NWIIU_NX_RENDER_BOUND", "trims", false)   \
    X(cpu_reached, "NWIIU_NX_CPU_MHZ", "beats_at_target", true)      \
    X(cpu_test_reached, "NWIIU_NX_CPU_TEST_MHZ", "beats_at_target", true) \
    X(gpu_reached, "NWIIU_NX_GPU_MHZ", "beats_at_target", true)      \
    X(gpu_test_reached, "NWIIU_NX_GPU_TEST_MHZ", "beats_at_target", true) \
    X(mem_reached, "NWIIU_NX_MEM_BOOST", "beats_at_target", true)    \
    X(wait_sites_lines, "NWIIU_NX_WAIT_SITES", "lines", true)         \
    X(dl_same_replays, "NWIIU_NX_DL_SAME", "replays", true)          \
    X(tex_bytekey_hits, "NWIIU_NX_TEX_BYTEKEY", "hits", true)       \
    X(tex_bytekey_bad, "NWIIU_NX_TEX_BYTEKEY", "verify_diffs", false) \
    X(mp_ungated_calls, "NWIIU_NX_MP_UNGATED", "calls", true)     \
    X(round_skips, "NWIIU_NX_ROUND_SKIP", "skips", true)

enum Ev : uint8_t {
#define NWIIU_FEAT_ENUM(id, word, unit, primary) id,
    NWIIU_FEAT_EVIDENCE(NWIIU_FEAT_ENUM)
#undef NWIIU_FEAT_ENUM
    kEvCount
};
struct EvInfo {
    const char* word;
    const char* unit;
    bool primary;
};
inline constexpr EvInfo kEv[kEvCount] = {
#define NWIIU_FEAT_INFO(id, word, unit, primary) {word, unit, primary},
    NWIIU_FEAT_EVIDENCE(NWIIU_FEAT_INFO)
#undef NWIIU_FEAT_INFO
};

// Fixed storage, constant-initialised: usable from the first constructor (NX ctor 101 loads env.txt) and from any
// thread. Strings are truncated to their buffers.
class Registry {
public:
    static constexpr size_t kSlots = 2048;  // open addressing, power of two
    static constexpr size_t kName = 56, kText = 64;

    constexpr Registry() = default;

    // A setenv of an NWIIU_ word: prev = value before the call (nullptr = unset).
    void note_set(const char* name, const char* value, const char* prev, int overwrite) {
        if (!tracked(name)) return;
        const Source cur = source_.load(std::memory_order_relaxed);
        const Source src = cur == Source::none ? Source::runtime : cur;
        // texts are built before the lock: nothing allocates while it is held
        char lost[kText] = {}, over[kText] = {};
        const bool kept = prev != nullptr && overwrite == 0;
        if (kept) std::snprintf(lost, sizeof lost, "%s wanted %s, kept", source_name(src), value ? value : "");
        const bool changed = !kept && prev != nullptr && value != nullptr && std::strcmp(prev, value) != 0;
        Lock l(lock_);
        Word* w = slot(name);
        if (w == nullptr) return;
        if (kept) {  // unset-only writer lost: record who wanted what
            if (w->src == Source::none) w->src = Source::env;
            text(w->over, lost);
            return;
        }
        if (changed) {
            std::snprintf(over, sizeof over, "overrode %s=%s", source_name(w->src == Source::none ? Source::env : w->src),
                          prev);
            text(w->over, over);
        }
        w->src = src;
    }
    void note_read(const char* name) {
        if (!tracked(name) || quiet_.load(std::memory_order_relaxed) > 0) return;
        Lock l(lock_);
        if (Word* w = slot(name)) ++w->reads;
    }
    // Code refused the word (reason), or nullptr: no longer refused.
    void ignore(const char* name, const char* reason) {
        if (!tracked(name)) return;
        Lock l(lock_);
        Word* w = slot(name);
        if (w == nullptr) return;
        w->ignored = reason != nullptr;
        text(w->why, reason ? reason : "");
    }
    // Free text shown with the word (e.g. "target=768 read=460 chg=0").
    void detail(const char* name, const char* t) {
        if (!tracked(name)) return;
        Lock l(lock_);
        if (Word* w = slot(name)) text(w->detail, t ? t : "");
    }
    void use(Ev e, uint64_t n = 1) { ev_[e].fetch_add(n, std::memory_order_relaxed); }
    void set_used(Ev e, uint64_t v) { ev_[e].store(v, std::memory_order_relaxed); }
    uint64_t used(Ev e) const { return ev_[e].load(std::memory_order_relaxed); }

    Source source() const { return source_.load(std::memory_order_relaxed); }
    void set_source(Source s) { source_.store(s, std::memory_order_relaxed); }
    void quiet(int delta) { quiet_.fetch_add(delta, std::memory_order_relaxed); }

    struct Row {
        std::string name, value, over, why, detail;
        bool present = false;
        Source src = Source::none;
        uint32_t reads = 0;
        Decision dec = Decision::off;
        std::vector<Ev> ev;
    };
    // All rows the log cares about: words set now (env_names), read, refused, or carrying evidence.
    // get = the real getenv (not hooked), env_names = NWIIU_ names present in the environment.
    template <class Get>
    std::vector<Row> rows(Get&& get, const std::vector<std::string>& env_names, bool final_pass) {
        std::vector<Row> out;
        std::vector<Word> snap;
        snap.reserve(kSlots);  // allocated before the lock: the copy below never reallocates
        {
            Lock l(lock_);
            for (const auto& n : env_names) slot(n.c_str());
            for (const auto& e : kEv) slot(e.word);
            for (const Word& w : words_)
                if (w.name[0] != '\0') snap.push_back(w);
        }
        out.reserve(snap.size());
        for (const Word& w : snap) {
            Row r;
            r.name = w.name;
            r.over = w.over;
            r.why = w.why;
            r.detail = w.detail;
            r.src = w.src;
            r.reads = w.reads;
            r.dec = w.ignored ? Decision::ignored : Decision::off;  // finished below
            out.push_back(std::move(r));
        }
        for (Row& r : out) {
            const char* v = get(r.name.c_str());
            r.present = v != nullptr;
            r.value = v ? v : "-";
            if (r.present && r.src == Source::none) r.src = Source::env;
            Facts f;
            f.read = r.reads > 0;
            f.present = r.present;
            f.raw = v;
            f.ignored = r.dec == Decision::ignored;
            f.final_pass = final_pass;
            for (int e = 0; e < kEvCount; ++e) {
                if (r.name != kEv[e].word) continue;
                r.ev.push_back(static_cast<Ev>(e));
                if (kEv[e].primary) {
                    ++f.primary;
                    f.primary_sum += used(static_cast<Ev>(e));
                }
            }
            r.dec = decide(f);
        }
        std::sort(out.begin(), out.end(), [](const Row& a, const Row& b) { return a.name < b.name; });
        return out;
    }

    // "nxfeat: ..." lines: every set / refused / evidence-carrying word; unset words that were only read (the code
    // default) go on compact "nxfeat-default:" lines when final_pass.
    template <class Get>
    std::vector<std::string> table(Get&& get, const std::vector<std::string>& env_names, bool final_pass) {
        std::vector<std::string> lines;
        std::string defaults;
        size_t ndef = 0;
        for (const Row& r : rows(get, env_names, final_pass)) {
            const bool listed = r.present || r.dec == Decision::ignored || !r.ev.empty() || !r.over.empty();
            if (!listed) {
                if (r.reads > 0) {
                    ++ndef;
                    defaults += " " + r.name.substr(6);  // without "NWIIU_"
                }
                continue;
            }
            std::string s = "nxfeat: " + r.name + "=" + r.value + " src=" + source_name(r.src) +
                            " dec=" + decision_name(r.dec) + " reads=" + std::to_string(r.reads);
            if (!r.over.empty()) s += " over=\"" + r.over + "\"";
            if (!r.why.empty()) s += " why=\"" + r.why + "\"";
            if (!r.ev.empty()) {
                s += " use=";
                for (size_t i = 0; i < r.ev.size(); ++i)
                    s += (i ? "," : "") + std::to_string(used(r.ev[i])) + "/" + kEv[r.ev[i]].unit;
            }
            if (!r.detail.empty()) s += " detail=\"" + r.detail + "\"";
            lines.push_back(std::move(s));
        }
        if (final_pass && ndef > 0) {
            // chunks of ~600 chars so a log line stays readable
            std::string head = "nxfeat-default: " + std::to_string(ndef) + " words read unset (code default):";
            std::string cur = head;
            size_t at = 0;
            while (at < defaults.size()) {
                const size_t next = defaults.find(' ', at + 1);
                const std::string tok = defaults.substr(at, next == std::string::npos ? std::string::npos : next - at);
                if (cur.size() + tok.size() > 600) {
                    lines.push_back(cur);
                    cur = "nxfeat-default+";
                }
                cur += tok;
                at = next == std::string::npos ? defaults.size() : next;
            }
            lines.push_back(cur);
        }
        return lines;
    }

    // "nxfeat-use: <word> <count> <unit>" per evidence counter. changed_only: counters that moved since the last
    // changed_only call (the 5 s beat); otherwise all whose word is ON or that counted anything.
    template <class Get>
    std::vector<std::string> uses(Get&& get, bool changed_only) {
        std::vector<std::string> lines;
        for (int e = 0; e < kEvCount; ++e) {
            const uint64_t n = used(static_cast<Ev>(e));
            const char* v = get(kEv[e].word);
            const bool on = value_on(v);
            if (changed_only) {
                if (n == last_[e]) continue;
                last_[e] = n;
            } else if (!on && n == 0) {
                continue;
            }
            std::string s = std::string("nxfeat-use: ") + kEv[e].word + " " + std::to_string(n) + " " + kEv[e].unit;
            if (!changed_only && on && kEv[e].primary && n == 0) {
                // ON-UNUSED only when every primary counter of the word is 0
                uint64_t sum = 0;
                for (int k = 0; k < kEvCount; ++k)
                    if (kEv[k].primary && std::strcmp(kEv[k].word, kEv[e].word) == 0) sum += used(static_cast<Ev>(k));
                if (sum == 0) s += " ON-UNUSED";
            }
            if (!on) s += std::string(" (word ") + (v ? v : "unset") + ")";
            lines.push_back(std::move(s));
        }
        return lines;
    }

    template <class Get>
    std::string summary(Get&& get, const std::vector<std::string>& env_names, bool final_pass, const char* pass) {
        size_t n[6] = {}, ndef = 0, words = 0;
        std::string flagged[6];
        for (const Row& r : rows(get, env_names, final_pass)) {
            const bool listed = r.present || r.dec == Decision::ignored || !r.ev.empty() || !r.over.empty();
            if (!listed) {
                if (r.reads > 0) ++ndef;
                continue;
            }
            ++words;
            const int d = static_cast<int>(r.dec);
            ++n[d];
            if (r.dec == Decision::ignored || r.dec == Decision::unused || r.dec == Decision::on_unused)
                flagged[d] += (flagged[d].empty() ? "" : ",") + r.name.substr(6);
        }
        std::string s = std::string("nxfeat-summary: pass=") + pass + " words=" + std::to_string(words) +
                        " on=" + std::to_string(n[0]) + " off=" + std::to_string(n[1]) +
                        " ignored=" + std::to_string(n[2]) + " unused=" + std::to_string(n[3]) +
                        " on_unused=" + std::to_string(n[4]) + " pending=" + std::to_string(n[5]) +
                        " default_read=" + std::to_string(ndef);
        for (int d : {2, 3, 4})
            if (!flagged[d].empty()) s += std::string(" | ") + decision_name(static_cast<Decision>(d)) + ": " + flagged[d];
        return s;
    }

    static bool tracked(const char* name) { return name != nullptr && std::strncmp(name, "NWIIU_", 6) == 0; }

private:
    struct Word {
        char name[kName] = {};
        char over[kText] = {};
        char why[kText] = {};
        char detail[kText] = {};
        uint32_t reads = 0;
        Source src = Source::none;
        bool ignored = false;
    };
    struct Lock {
        std::atomic<bool>& f;
        // Spin briefly, then sleep: on Horizon a higher-priority thread spinning on the same core would never let a
        // lower-priority holder run (strict priorities), so the waiter must really sleep.
        explicit Lock(std::atomic<bool>& flag) : f(flag) {
            for (int n = 0; f.exchange(true, std::memory_order_acquire); ++n)
                if (n >= 64) std::this_thread::sleep_for(std::chrono::microseconds(50));
        }
        ~Lock() { f.store(false, std::memory_order_release); }
    };
    template <size_t N>
    static void text(char (&dst)[N], const char* s) {  // no allocation (called under the lock)
        const size_t len = std::strlen(s);
        const size_t n = len < N - 1 ? len : N - 1;
        std::memcpy(dst, s, n);
        dst[n] = '\0';
    }
    static uint32_t hash(const char* s) {
        uint32_t h = 2166136261u;
        for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 16777619u;
        return h;
    }
    // Find or create (under the lock). nullptr when the table is full.
    Word* slot(const char* name) {
        const size_t len = std::strlen(name);
        if (len >= kName) return nullptr;
        for (size_t i = 0, at = hash(name) & (kSlots - 1); i < kSlots; ++i, at = (at + 1) & (kSlots - 1)) {
            Word& w = words_[at];
            if (w.name[0] == '\0') {
                std::memcpy(w.name, name, len + 1);
                return &w;
            }
            if (std::strcmp(w.name, name) == 0) return &w;
        }
        return nullptr;
    }

    Word words_[kSlots] = {};
    std::atomic<uint64_t> ev_[kEvCount] = {};
    uint64_t last_[kEvCount] = {};
    std::atomic<bool> lock_{false};
    std::atomic<Source> source_{Source::none};
    std::atomic<int> quiet_{0};
};

// ---- the process registry + helpers (feat_registry.cpp: hooks, environment walk, pollers) ----
inline Registry& global() {
    static constinit Registry r;
    return r;
}
inline void use(Ev e, uint64_t n = 1) { global().use(e, n); }
inline void set_used(Ev e, uint64_t v) { global().set_used(e, v); }
inline void ignore(const char* word, const char* reason) { global().ignore(word, reason); }
inline void detail(const char* word, const char* text) { global().detail(word, text); }
// Loaders: setenv calls inside the scope are attributed to `s`.
struct SourceScope {
    Source prev;
    explicit SourceScope(Source s) : prev(global().source()) { global().set_source(s); }
    ~SourceScope() { global().set_source(prev); }
    SourceScope(const SourceScope&) = delete;
    SourceScope& operator=(const SourceScope&) = delete;
};
// Loaders / log loops that look at words without using them (they must not count as "read").
struct QuietScope {
    QuietScope() { global().quiet(1); }
    ~QuietScope() { global().quiet(-1); }
    QuietScope(const QuietScope&) = delete;
    QuietScope& operator=(const QuietScope&) = delete;
};

// feat_registry.cpp (platform glue)
const char* real_getenv(const char* name);  // the environment without recording a read
std::vector<std::string> env_names();       // NWIIU_ names set in the environment now
void poll_known();                          // evidence from global stats (timed park, audio direct)
bool hook_live();                           // the getenv hook is linked (false: reads are not recorded)
// Table (+ uses + summary) through `emit` (one call per line). pass: "boot" | "beat" | "exit".
void report(void (*emit)(const char* line), const char* pass, bool with_table);
// Changed counters since the last call (the 5 s beat).
void report_uses(void (*emit)(const char* line));
#if !defined(__SWITCH__)
void host_boot_report();  // macOS: boot table now (stderr) + table at exit; NWIIU_FEAT_LOG=0 = silent
#endif

}  // namespace nwii::runtime::feat
