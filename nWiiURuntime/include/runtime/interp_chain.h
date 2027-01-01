#pragma once
// asa-unityperf NWIIU_INTERP_CHAIN: consecutive interpreter steps inside one slice without a trip
// through the full dispatcher (diagnostics, native-entry admission, import lookup) per instruction.
//   1 = while the pc is below the first import address (the original rule: enough for a program
//       whose import stubs sit behind its text).
//   2 = in every import-free span. Titles whose code runs from modules mapped ABOVE the program's
//       import stubs (NWIIU_CAFE_LIBS: Unity's Mono AOT assemblies at 0x04000000+) never chained
//       under rule 1, so every interpreted instruction paid the whole dispatcher.
// Both rules stop at a native entry, an import address, an unaligned pc, a patch bypass and the
// slice end, exactly where the dispatcher would decide something. Default off.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <string_view>

namespace nwii::runtime::interpchain {

inline int parse_mode(const char* value) {
    if (value == nullptr) return 0;
    const std::string_view v(value);
    return v == "1" ? 1 : v == "2" ? 2 : 0;
}

// Tests: >= 0 replaces the environment for slices that start afterwards.
inline std::atomic<int>& mode_override() {
    static std::atomic<int> value{-1};
    return value;
}

inline int mode() {
    static const int env = parse_mode(std::getenv("NWIIU_INTERP_CHAIN"));
    const int forced = mode_override().load(std::memory_order_relaxed);
    return forced >= 0 ? forced : env;
}

// Steps taken inside the chain loop (not the first step of a dispatcher trip).
inline std::atomic<uint64_t>& chained_steps() {
    static std::atomic<uint64_t> value{0};
    return value;
}

// [lo, hi): addresses the chain may run without meeting an import address.
struct Span {
    uint32_t lo{};
    uint64_t hi{};
    [[nodiscard]] bool contains(uint32_t pc) const { return pc >= lo && pc < hi; }
};

// Rule 1: everything below the first import (UINT32_MAX, as before, when there is none).
template<class Imports>
inline Span below_first_import(const Imports& imports) {
    return {0, imports.empty() ? uint64_t{UINT32_MAX} : uint64_t{imports.begin()->first}};
}

// Rule 2: the widest import-free span that holds pc; empty when pc is an import address.
template<class Imports>
inline Span import_free_span(const Imports& imports, uint32_t pc) {
    const auto above = imports.upper_bound(pc);
    Span span{0, above == imports.end() ? uint64_t{1} << 32 : uint64_t{above->first}};
    if (above != imports.begin()) {
        const uint32_t below = std::prev(above)->first;
        if (below == pc) return {pc, pc};
        span.lo = below + 1;
    }
    return span;
}

} // namespace nwii::runtime::interpchain
