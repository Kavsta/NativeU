#pragma once
// A synthetic module text for the companion block tests (no title code).
#include "nwiiu/companion/generate.h"

#include <cstdint>
#include <vector>

namespace companion_program {
inline constexpr uint32_t kText = 0x04000000;
inline constexpr uint32_t kData = 0x10000000;
inline constexpr uint32_t kFunction = kText + 0x40;
inline constexpr uint32_t kExit = kText + 0x60;   // a hand-registered native ends the run here
inline constexpr uint32_t kRoutedSite = kText + 36;

inline std::vector<uint32_t> words() {
    std::vector<uint32_t> w(0x80 / 4, 0x60000000);  // nop
    w[0] = 0x38600000;   // +0   li r3,0
    w[1] = 0x3880000A;   // +4   li r4,10
    w[2] = 0x7C8903A6;   // +8   mtctr r4
    w[3] = 0x7C632214;   // +12  add r3,r3,r4
    w[4] = 0x38630003;   // +16  addi r3,r3,3
    w[5] = 0x4200FFF8;   // +20  bdnz +12
    w[6] = 0x3CA01000;   // +24  lis r5,0x1000
    w[7] = 0x90650040;   // +28  stw r3,0x40(r5)
    w[8] = 0x80C50040;   // +32  lwz r6,0x40(r5)
    w[9] = 0x48000041;   // +36  bl +0x64 as encoded (a nop run); the loader routes it to kFunction
    w[10] = 0x38630001;  // +40  addi r3,r3,1
    w[11] = 0x48000034;  // +44  b kExit
    w[16] = 0x7CE331D6;  // +0x40 mullw r7,r3,r6
    w[17] = 0x7CE71670;  // +0x44 srawi r7,r7,2
    w[18] = 0x2C070064;  // +0x48 cmpwi r7,100
    w[19] = 0x41800008;  // +0x4C blt +0x54
    w[20] = 0x7CE700D0;  // +0x50 neg r7,r7
    w[21] = 0x4E800020;  // +0x54 blr
    return w;
}

inline std::vector<uint8_t> bytes() {
    std::vector<uint8_t> out;
    for (const uint32_t word : words())
        for (int shift = 24; shift >= 0; shift -= 8) out.push_back(static_cast<uint8_t>(word >> shift));
    return out;
}

inline std::vector<nwiiu::companion::ModuleBlocks> list() {
    return {{"synthetic", std::string(64, 'a'), 0x80,
             {{0, 3}, {12, 3}, {24, 4}, {40, 2}, {0x40, 4}, {0x50, 1}, {0x54, 1}}}};
}

inline std::map<std::string, nwiiu::companion::LinkedText> texts() {
    nwiiu::companion::LinkedText text;
    text.name = "synthetic";
    text.sha256 = std::string(64, 'a');
    text.address = kText;
    text.bytes = bytes();
    text.branch_overrides.emplace(kRoutedSite, kFunction);
    return {{"synthetic", std::move(text)}};
}
}
