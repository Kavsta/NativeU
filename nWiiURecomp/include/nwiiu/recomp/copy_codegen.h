#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <cstdlib>
#include <string_view>

namespace nwiiu::recomp {
// The caller must already have a chainable, unpatched edge back to the
// beginning of this block. Accept precisely the non-linking relative bdnz.
inline std::string counted_copy_edge(std::span<const uint32_t> words) {
    if (words.size() != 3 || words[2] != 0x4200fff8u ||
        (words[0] & 0xfc00ffffu) != 0x8c000001u || // lbzu
        (words[1] & 0xfc00ffffu) != 0x9c000001u)   // stbu
        return {};
    const auto tmp = (words[0] >> 21) & 31;
    const auto src = (words[0] >> 16) & 31;
    const auto dst = (words[1] >> 16) & 31;
    if (((words[1] >> 21) & 31) != tmp || !src || !dst ||
        src == dst || tmp == src || tmp == dst)
        return {};
    const auto* opt = std::getenv("NWIIU_COPY_LOOPS");
    if (!opt || std::string_view(opt) != "1") return {};
    return "if (nwii::runtime::counted_copy(cpu, memory, " +
           std::to_string(tmp) + ", " + std::to_string(src) + ", " +
           std::to_string(dst) + ")) return;";
}
}
