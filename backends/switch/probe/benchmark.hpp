#pragma once
#include <cstddef>
#include <cstdint>

namespace nativeu::probe {
struct Sample {
    bool grouped;
    std::uint64_t ticks;
    std::uint64_t fingerprint;
};

// One warm pair, then each path appears first and second equally often.
// Each pass gets a fresh deterministic state. Setup and verification are untimed.
// The workload owns all mutable storage. No register, pointer or span may
// escape a restore. Call finish() inside run() if work is asynchronous.
template<class Workload, class Clock, class Report>
bool benchmark(Workload& job, Clock now, Report report) {
    constexpr char order[] = "ABABBABAAB";
    std::uint64_t expected = 0;
    std::size_t index = 0;
    for (char code : order) {
        if (!code) break;
        if (!job.reset()) return false;
        const auto start = now();
        if (!job.run(code == 'B')) return false;
        const auto stop = now();
        const auto result = job.fingerprint();
        if (!index) expected = result;
        if (result != expected || stop <= start) return false;
        if (index >= 2) report(Sample{code == 'B', stop - start, result});
        ++index;
    }
    return index == 10;
}
} // namespace nativeu::probe
