#pragma once
// nxscanmemo (fabletitle step 0 of T3): NWIIU_NX_CAP_CENSUS=1 (default off; counters only). One line per 300 swaps:
//   capcensus: swap= draws/f= adds/f= desc/f= samp/f= blk/f= frozen_draws%= carry/f= carry%= add_ns= est_saved_ms/f=
// adds = ranges live_snap_capture asks for per draw (desc / samp / blk = kinds 0 / 1 / 2). carry = those an earlier
// command of the same top-level display-list replay already asked for (same kind, address, size) while the write
// clock has not moved and no other host thread entered guest code. frozen_draws% = draws for which that held since
// the previous command. add_ns = capture ns per add, from one draw in 64; est_saved_ms/f = carry/f * add_ns.
// Approximate on purpose: lean imports do not count as entries, and a range served by the snap-targets path is not
// an add. Word off: callers skip on on(), nothing is read or written.
// Kept out of machine.h (header closure of the generated shards).
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unordered_map>

namespace nwii::runtime::capcensus {

inline bool& on_ref() {
    static bool v = [] {
        const char* e = std::getenv("NWIIU_NX_CAP_CENSUS");
        return e != nullptr && e[0] == '1' && e[1] == '\0';
    }();
    return v;
}
inline bool on() { return on_ref(); }

// ---- other host threads entering guest code (Machine::HostThreads::enter)
inline std::atomic<uint64_t> g_entries{0};
inline thread_local uint64_t t_entries = 0;
inline void note_enter() {
    if (!on()) return;
    g_entries.fetch_add(1, std::memory_order_relaxed);
    ++t_entries;
}
// Grows only when a thread other than the caller entered.
inline uint64_t other_entries() { return g_entries.load(std::memory_order_relaxed) - t_entries; }

// ---- top-level display-list replay of this thread (Gx2Runtime::replay_display_list)
inline std::atomic<uint64_t> g_replays{0};
inline thread_local uint64_t t_replay = 0;
inline thread_local uint32_t t_depth = 0;
inline uint64_t replay_id() { return t_replay; }  // 0 = not inside a replay
class ReplayScope {
public:
    ReplayScope() : on_(on()) {
        if (on_ && t_depth++ == 0) t_replay = g_replays.fetch_add(1, std::memory_order_relaxed) + 1;
    }
    ~ReplayScope() {
        if (on_ && --t_depth == 0) t_replay = 0;
    }
    ReplayScope(const ReplayScope&) = delete;
    ReplayScope& operator=(const ReplayScope&) = delete;

private:
    bool on_;
};

// Capturing thread only.
class Census {
public:
    void begin_command(uint64_t replay, uint32_t clock, uint64_t others, bool clock_ok, bool draw) {
        const bool frozen = clock_ok && replay != 0 && replay == replay_ && clock == clock_ && others == others_;
        if (!frozen) table_.clear();
        replay_ = clock_ok ? replay : 0;
        clock_ = clock;
        others_ = others;
        keep_ = clock_ok && replay != 0;
        draw_ = draw;
        ++command_;
        sampling_ = false;
        if (draw) {
            sampling_ = (seen_draws_++ % 64) == 0;
            ++draws_;
            frozen_ += frozen;
        }
    }
    void add(uint32_t kind, uint32_t address, uint64_t size) {
        bool carried = false;
        if (keep_) {
            const auto [it, fresh] = table_.try_emplace(Key{address, (size << 3) | kind}, command_);
            carried = !fresh && it->second != command_;
        }
        if (!draw_) return;
        ++adds_;
        if (kind < 3) ++kind_[kind];
        carry_ += carried;
        if (sampling_) ++sampled_adds_;
    }
    bool sampling() const { return sampling_; }
    void add_time(uint64_t ns) {
        if (sampling_) sampled_ns_ += ns;
    }
    void end_command() { sampling_ = false; }

    // The line for the 300 swaps since the last one; resets the counters.
    std::string take_line(uint64_t swap) {
        constexpr double kF = 300.0;
        const double add_ns = sampled_adds_ ? double(sampled_ns_) / double(sampled_adds_) : 0.0;
        char text[400];
        std::snprintf(text, sizeof text,
                      "capcensus: swap=%llu draws/f=%.3f adds/f=%.3f desc/f=%.3f samp/f=%.3f blk/f=%.3f "
                      "frozen_draws%%=%.1f carry/f=%.3f carry%%=%.1f add_ns=%.0f est_saved_ms/f=%.4f",
                      static_cast<unsigned long long>(swap), draws_ / kF, adds_ / kF, kind_[0] / kF, kind_[1] / kF,
                      kind_[2] / kF, draws_ ? 100.0 * double(frozen_) / double(draws_) : 0.0, carry_ / kF,
                      adds_ ? 100.0 * double(carry_) / double(adds_) : 0.0, add_ns, carry_ / kF * add_ns / 1e6);
        draws_ = adds_ = carry_ = frozen_ = sampled_adds_ = sampled_ns_ = 0;
        kind_[0] = kind_[1] = kind_[2] = 0;
        return text;
    }

private:
    struct Key {
        uint32_t address{};
        uint64_t size_kind{};
        bool operator==(const Key&) const = default;
    };
    struct Hash {
        size_t operator()(const Key& k) const {
            return static_cast<size_t>((k.size_kind << 32 ^ k.address) * 0x9E3779B97F4A7C15ull >> 16);
        }
    };
    std::unordered_map<Key, uint64_t, Hash> table_;  // range -> command that first asked for it
    uint64_t replay_{}, others_{}, command_{}, seen_draws_{};
    uint32_t clock_{};
    bool keep_{}, draw_{}, sampling_{};
    uint64_t draws_{}, adds_{}, carry_{}, frozen_{}, sampled_adds_{}, sampled_ns_{};
    uint64_t kind_[3]{};
};

}  // namespace nwii::runtime::capcensus
