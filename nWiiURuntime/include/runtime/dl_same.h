#pragma once
// yoshiwaits (nxslow yoshimain lead 4): NWIIU_NX_DL_SAME=1 (default off; counters only, no behaviour change).
// Can a memo of a whole display-list replay pay? GX2DirectCallDisplayList replays run 413-846 lists/f (7.9-11.2k
// commands/f) and replay + live_snap_capture + record + gen_end_frame + wgen::bump are ~10 % of the main thread.
// A replay could be served from a memo only when (a) the recording is the one replayed last time at that address
// (same list bytes: no re-record since) AND (b) every range its commands capture (live_snap_capture adds: kind,
// address, size, and the bytes) is equal to the previous call's, in the same order. This counts both per top-level
// replay (nested lists fold into the outer call). DL_MEMO's "skip" is (a) only; the nxrbr0 xfer-prof key is the
// inherited bind state, neither is (b).
// Line every 300 swaps (gx2 runtime, beside dlmemo:):
//   dlsame: swap= calls/f= first/f= repeat/f= same_all/f= same%= cmds_same/f= ranges/f= nested/f=
// first = the first call of a recording (new or re-recorded list), repeat = a later call of the same recording,
// same% = same_all of repeats, cmds_same = commands in same_all replays (the work a memo could skip).
// Cost with the word on: one 64-bit hash of every captured range's bytes (profile arm: do not read ms/f from it).
// Guest thread(s) under the replay's own lock discipline (the list entry is only touched by its replaying thread).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::runtime::dlsame {

inline bool word_from_env() {
    const char* v = std::getenv("NWIIU_NX_DL_SAME");
    return v != nullptr && v[0] == '1' && v[1] == '\0';
}

// Per recorded list (RecordedDisplayList member, not saved; a new recording replaces the entry).
struct ListState {
    uint64_t rec{};   // identity of the recording replayed last
    uint64_t snap{};  // hash of the captures of that replay
    uint32_t calls{};
};

struct Stats {
    bool on{};
    uint64_t calls{}, first{}, repeat{}, same_all{}, cmds_same_all{}, ranges{}, nested{};
    // the same classification for nested list calls (GX2CallDisplayList inside a replay: rig 12-26 showed the
    // top-level lists are re-recorded every frame, the ~1300 nested calls/f are where repeats can be)
    uint64_t n_first{}, n_repeat{}, n_same{}, n_cmds_same{};
    uint64_t last_swap{};
};

struct Acc {
    uint64_t h = 0x9E3779B97F4A7C15ull;
    uint64_t ranges = 0;
    Acc* parent = nullptr;  // enclosing replay (nested calls fold into every enclosing one)
};
inline thread_local Acc* t_acc = nullptr;
// nxswhd49: true once any replay scope was armed (NWIIU_NX_DL_SAME on). Per-range capture code tests this plain
// global first, so with the word off it never reads t_acc (a TLS call on Switch: rig census ~7.8k calls/f on main).
inline std::atomic<bool> g_any{false};
[[gnu::always_inline]] inline bool active() { return g_any.load(std::memory_order_relaxed) && t_acc != nullptr; }

inline uint64_t mix(uint64_t h, uint64_t v) {
    h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2);
    h *= 0xff51afd7ed558ccdull;
    return h ^ (h >> 29);
}
// Bytes of one captured range (8 bytes per step; tail zero-padded).
inline uint64_t hash_bytes(const uint8_t* p, uint64_t n) {
    uint64_t h = 0xcbf29ce484222325ull ^ n;
    uint64_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t v;
        std::memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x100000001b3ull;
        h ^= h >> 31;
    }
    if (i < n) {
        uint64_t v = 0;
        std::memcpy(&v, p + i, static_cast<size_t>(n - i));
        h = (h ^ v) * 0x100000001b3ull;
    }
    return h ^ (h >> 33);
}
// One captured range of the current top-level replay (no-op outside one). bytes_hash = hash of its bytes.
inline void fold(uint32_t kind, uint32_t address, uint64_t size, uint64_t bytes_hash) {
    for (Acc* a = t_acc; a != nullptr; a = a->parent) {
        a->h = mix(mix(mix(mix(a->h, kind), address), size), bytes_hash);
        ++a->ranges;
    }
}

// RAII around one replay_display_list call. rec = identity of the recording (changes with every re-record).
class Replay {
public:
    Replay(Stats& s, ListState& l, uint64_t rec, uint32_t cmds) : s_(s), l_(l), rec_(rec), cmds_(cmds) {
        if (!s_.on) return;
        g_any.store(true, std::memory_order_relaxed);
        nested_ = t_acc != nullptr;  // nested list: its captures also fold into the caller's replay
        acc_.parent = t_acc;
        t_acc = &acc_;
        active_ = true;
    }
    ~Replay() {
        if (!active_) return;
        t_acc = acc_.parent;
        const uint64_t snap = mix(acc_.h, acc_.ranges);
        const bool first = l_.calls == 0 || l_.rec != rec_;
        const bool same = !first && l_.snap == snap;
        if (nested_) {
            ++s_.nested;
            ++(first ? s_.n_first : s_.n_repeat);
            if (same) {
                ++s_.n_same;
                s_.n_cmds_same += cmds_;
            }
        } else {
            ++s_.calls;
            s_.ranges += acc_.ranges;
            ++(first ? s_.first : s_.repeat);
            if (same) {
                ++s_.same_all;
                s_.cmds_same_all += cmds_;
            }
        }
        l_.rec = rec_;
        l_.snap = snap;
        ++l_.calls;
    }
    Replay(const Replay&) = delete;
    Replay& operator=(const Replay&) = delete;

private:
    Stats& s_;
    ListState& l_;
    uint64_t rec_;
    uint32_t cmds_;
    Acc acc_;
    bool active_ = false, nested_ = false;
};

// One line per window; resets the window counters.
inline std::string take_line(Stats& s, uint64_t frames, uint64_t swap) {
    const double f = frames ? static_cast<double>(frames) : 1.0;
    char b[512];
    std::snprintf(b, sizeof b,
                  "dlsame: swap=%llu calls/f=%.1f first/f=%.1f repeat/f=%.1f same_all/f=%.1f same%%=%.1f "
                  "cmds_same/f=%.0f ranges/f=%.0f nested/f=%.1f n_first/f=%.1f n_repeat/f=%.1f n_same/f=%.1f "
                  "n_same%%=%.1f n_cmds_same/f=%.0f",
                  static_cast<unsigned long long>(swap), s.calls / f, s.first / f, s.repeat / f, s.same_all / f,
                  s.repeat ? 100.0 * static_cast<double>(s.same_all) / static_cast<double>(s.repeat) : 0.0,
                  s.cmds_same_all / f, s.ranges / f, s.nested / f, s.n_first / f, s.n_repeat / f, s.n_same / f,
                  s.n_repeat ? 100.0 * static_cast<double>(s.n_same) / static_cast<double>(s.n_repeat) : 0.0,
                  s.n_cmds_same / f);
    const bool on = s.on;
    s = Stats{};
    s.on = on;
    s.last_swap = swap;
    return b;
}

}  // namespace nwii::runtime::dlsame
