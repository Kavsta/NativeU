#pragma once

#include "nwiiu/recomp/native_generator.h"

namespace kernels {
constexpr uint32_t a = 0x02000000, b = a + 0x40, c = a + 0x80,
                   d = a + 0xc0, loop = a + 0x100;
// Non-contiguous blocks. Two early exits and a fault in the first ordinary
// block after the maximum-length trace. A separate counted loop tests unroll.
inline const std::map<uint32_t, std::vector<uint32_t>> blocks{
    {a, {0x3863ffff,              // addi r3,r3,-1
         0x2d030000,              // cmpwi cr2,r3,0
         0x40880038}},            // bge cr2,b
    {b, {0x5464103b,              // rlwinm. r4,r3,2,0,29
         0x7ca41a15,              // add. r5,r4,r3
         0x42000038}},            // bdnz c
    {c, {0x3800ffff,              // li r0,-1 (RA = 0)
         0x7ca62b78,              // mr r6,r5
         0x2806ffff,              // cmplwi r6,65535
         0x48000034}},            // b d
    {d, {0x38e70001, 0x81090000}}, // addi r7,r7,1 and lwz r8,0(r9)
    {loop, {0x38630001, 0x4200fffc}}, // addi r3,r3,1 and bdnz loop
};

inline nwiiu::recomp::NativeBlockOptions options(std::string prefix) {
    nwiiu::recomp::NativeBlockOptions opt;
    opt.chain = opt.batch_accounting = opt.lean_guard = true;
    opt.trace_blocks = blocks;
    for (const auto& [pc, words] : blocks)
        opt.chain_targets[pc] = {static_cast<uint32_t>(words.size()),
                                 prefix + std::to_string(pc - a)};
    if (prefix == "fast") opt.hot_successors = {{a,b}, {b,c}, {c,d}, {loop,loop}};
    if (prefix == "train") opt.edge_sources = {a,b,c,d,loop};
    return opt;
}
} // namespace kernels
