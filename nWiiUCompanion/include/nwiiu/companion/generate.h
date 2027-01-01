#pragma once
// asa-unityperf: the companion block generator (see runtime/companion_blocks.h, plan.h).
#include "nwiiu/companion/plan.h"
#include "runtime/dynamic_rpl.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace nwiiu::companion {

// The first (lowest) executable segment of a linked module; null when it has none.
const nwii::runtime::RplMappedSegment* text_segment(const nwii::runtime::RplLinkedModule& module);

struct LinkedText {
    std::string name;
    std::string sha256;                 // of the module file
    uint32_t address{};                 // linked address of the text
    std::vector<uint8_t> bytes;         // linked (relocated) text
    std::map<uint32_t, uint32_t> branch_overrides;  // loader-routed branch sites (absolute)
};

struct GenerateSummary {
    size_t modules{};        // modules of the list that matched a local file
    size_t stale_modules{};  // digest or text size differs: left to the interpreter
    size_t missing_modules{};
    size_t blocks{};         // emitted
    size_t instructions{};
    size_t invalid{};        // not a straight-line range of the local text
    size_t routed{};         // a loader-routed branch before the last instruction
    size_t unsupported{};    // the block generator refused an instruction
};

// The whole translation unit (block code + catalog). `texts` by module name.
std::string generate_source(const std::vector<ModuleBlocks>& list,
                            const std::map<std::string, LinkedText>& texts,
                            GenerateSummary& summary);

} // namespace nwiiu::companion
