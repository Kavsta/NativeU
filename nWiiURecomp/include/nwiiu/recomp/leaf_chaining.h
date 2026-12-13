#pragma once

#include "nwiiu/analyzer/ppc_instruction.h"
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <set>
#include <span>
#include <string_view>

namespace nwiiu::recomp {

// Only a canonical blr terminator is known to leave a translated basic block
// without another direct edge. Never put a recursive guest call on the native
// stack. A caller may use one ordinary call to this leaf, then a tail jump.
inline bool emit_leaf_chains() {
    const auto* value = std::getenv("NWIIU_CHAIN_LEAVES");
    return value && std::string_view(value) == "1";
}

template<class Memory, class Block>
bool ends_in_blr(const Memory& memory, const Block& block) {
    return block.instruction_count != 0 &&
           uint64_t{block.start} + uint64_t{block.instruction_count} * 4 == block.end &&
           memory.fetch32(block.end - 4) == 0x4e800020u;
}

// Invoke only for an already resolved direct edge. The caller has filtered
// imports, hooks and branch overrides. The return site must be eligible too.
template<class Targets>
std::optional<uint32_t> leaf_resume(
    uint32_t start, std::span<const uint32_t> words, uint32_t destination,
    const std::set<uint32_t>& leaves, const Targets& targets) {
    if (words.empty() || leaves.empty()) return {};
    const analyzer::PpcInstruction last{words.back()};
    const uint64_t next = uint64_t{start} + words.size() * 4;
    if (last.opcode() != 18 || !last.link() || next > UINT32_MAX ||
        last.branch_target(static_cast<uint32_t>(next - 4)) != destination ||
        !leaves.contains(destination) ||
        !targets.contains(static_cast<uint32_t>(next))) return {};
    return static_cast<uint32_t>(next);
}

} // namespace nwiiu::recomp
