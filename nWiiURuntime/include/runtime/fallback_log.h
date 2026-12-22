#pragma once
// nxperf: NWIIU_FALLBACK_LOG=<file>[,<top N>] records where the executor leaves recompiled code.
//   kind 'I': the interpreter starts at a pc with no registered native block (a missing function entry,
//             indirect-jump target, jump-table case or mid-block address). One "entry" per interpreter run,
//             "steps" = interpreted instructions in those runs.
//   kind 'B': a native block is registered at pc but did not fit the slice's instruction budget.
// The file is rewritten at exit and by dump_now(); one TSV line per pc: pc, kind, entries, steps, sorted by
// entries. tools/fallback_seeds.py turns it into a seed file for `nwiiu-recompile --extra-roots`.
// Off (default): one cached flag test per interpreter step, nothing else.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace nwii::runtime::fallback_log {

struct Entry {
    uint64_t entries{};
    uint64_t steps{};
    char kind{'I'};
};

struct State {
    std::mutex mutex;
    std::unordered_map<uint32_t, Entry> table;
    std::string path;
    size_t top{0};
    bool on{false};
    bool atexit_set{false};
};

inline State& state() {
    static State s;
    return s;
}

// Parses "<path>[,<top>]" (no env access: testable).
inline void configure(const char* spec) {
    State& s = state();
    std::lock_guard lock(s.mutex);
    s.path.clear();
    s.top = 0;
    s.on = false;
    if (spec == nullptr || spec[0] == '\0') return;
    std::string text = spec;
    const size_t comma = text.rfind(',');
    if (comma != std::string::npos && comma + 1 < text.size() &&
        text.find_first_not_of("0123456789", comma + 1) == std::string::npos) {
        s.top = std::strtoull(text.c_str() + comma + 1, nullptr, 10);
        text.resize(comma);
    }
    s.path = text;
    s.on = !s.path.empty();
}

inline std::vector<std::pair<uint32_t, Entry>> sorted_snapshot(size_t top) {
    State& s = state();
    std::vector<std::pair<uint32_t, Entry>> rows;
    {
        std::lock_guard lock(s.mutex);
        rows.assign(s.table.begin(), s.table.end());
    }
    std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) {
        if (a.second.entries != b.second.entries) return a.second.entries > b.second.entries;
        return a.first < b.first;
    });
    if (top != 0 && rows.size() > top) rows.resize(top);
    return rows;
}

inline void dump_now() {
    State& s = state();
    if (!s.on) return;
    const auto rows = sorted_snapshot(s.top);
    std::FILE* f = std::fopen(s.path.c_str(), "w");
    if (f == nullptr) return;
    std::fprintf(f, "# pc\tkind\tentries\tsteps\n");
    for (const auto& [pc, e] : rows) {
        std::fprintf(f, "%08X\t%c\t%llu\t%llu\n", pc, e.kind, static_cast<unsigned long long>(e.entries),
                     static_cast<unsigned long long>(e.steps));
    }
    std::fclose(f);
}

inline bool on() {
    static const bool once = [] {
        configure(std::getenv("NWIIU_FALLBACK_LOG"));
        if (state().on && !state().atexit_set) {
            state().atexit_set = true;
            std::atexit([] { dump_now(); });
        }
        return state().on;
    }();
    return once || state().on;
}

// One interpreted instruction at `pc`. `native_present`: a block is registered here (budget miss).
// Per-thread run tracking: a step at last+4 continues the current interpreter run.
inline void step(uint32_t pc, bool native_present) {
    static thread_local uint32_t last_pc = 0xFFFFFFFFu;
    static thread_local uint32_t run_start = 0;
    State& s = state();
    const bool continues = last_pc != 0xFFFFFFFFu && pc == last_pc + 4;
    last_pc = pc;
    std::lock_guard lock(s.mutex);
    if (!continues) {
        run_start = pc;
        Entry& e = s.table[pc];
        e.kind = native_present ? 'B' : 'I';
        ++e.entries;
    }
    ++s.table[run_start].steps;
}

}  // namespace nwii::runtime::fallback_log
