#pragma once

#include "nwiiu/analyzer/analysis.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <istream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace nwiiu::recomp {

// Give existing functions priority, then spend the extra block budget on
// frequent interpreter work. The sublinear size penalty favours short loops
// without excluding larger functions that account for substantial work.
inline void extend_profile(const analyzer::Analysis& analysis, std::istream& input,
                           size_t budget, std::set<uint32_t>& pcs) {
    std::map<uint32_t, uint64_t> hits;
    std::string line;
    size_t row = 0;
    while (std::getline(input, line)) {
        ++row;
        std::istringstream fields(line.substr(0, line.find('#')));
        std::string address, count, extra;
        if (!(fields >> address)) continue;
        auto valid = [](const std::string& text, uint32_t& value, int base) {
            const char* end = text.data() + text.size();
            auto result = std::from_chars(text.data(), end, value, base);
            return result.ec == std::errc{} && result.ptr == end;
        };
        uint32_t pc = 0, n = 0;
        if (!(fields >> count) || (fields >> extra) || !valid(address, pc, 16) ||
            (pc & 3u) || !valid(count, n, 10) || !n)
            throw std::runtime_error("invalid fallback profile row " + std::to_string(row));
        auto it = analysis.functions.upper_bound(pc);
        if (it == analysis.functions.begin()) continue;
        const auto& fn = (--it)->second;
        if (pc >= fn.start && pc < fn.end) hits[fn.start] += n;
    }
    if (input.bad()) throw std::runtime_error("error reading fallback profile");
    struct Candidate { uint32_t start; size_t blocks; double score; };
    std::vector<Candidate> candidates;
    for (auto [start, count] : hits) {
        const auto& f = analysis.functions.at(start);
        const auto existing = pcs.lower_bound(start);
        if (existing != pcs.end() && *existing < f.end) continue;
        const auto blocks = f.basic_blocks.size();
        if (blocks && blocks <= budget)
            candidates.push_back({start, blocks, count / std::pow(double(blocks), 0.65)});
    }
    std::sort(candidates.begin(), candidates.end(), [](const auto& a, const auto& b) {
        return a.score != b.score ? a.score > b.score : a.start < b.start;
    });
    for (const auto& entry : candidates) {
        if (entry.blocks > budget) continue;
        pcs.insert(entry.start);
        budget -= entry.blocks;
        if (!budget) break;
    }
}

} // namespace nwiiu::recomp
