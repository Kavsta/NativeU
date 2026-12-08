#pragma once

// zgfx2 NWIIU_PC_LOG=<pc>[,<pc>...] (diagnostic, default off): log every
// dispatch of the listed guest PCs (hex, at most 16; a PC must be a block
// start the executor dispatches: a function entry or a branch target) with
// the caller's registers and a guest stack backtrace, so a game-side decision
// (which function skipped a draw, which key missed a table) can be read from
// a run instead of guessed from static code. One line per hit:
//   PCLOG pc=PC n=HIT th=THREAD lr=LR r3=.. r4=.. r5=.. r6=.. r20=.. r31=..
//         bt=LR1,LR2,... [mem=REG@ADDR:HEX...]
// for the first NWIIU_PC_LOG_MAX hits per PC (default 32, 1..100000), then
// only every NWIIU_PC_LOG_EVERY-th hit (default 4096; 0 = never). The
// backtrace walks the EABI back chain from r1 (frame[0] = previous r1,
// frame[4] = the saved LR of the caller) for up to 8 frames.
// NWIIU_PC_LOG_MEM=r<N>:<len> appends <len> bytes (hex, <= 0x400) at gpr N.
// Setting NWIIU_PC_LOG turns block chaining and the lean dispatcher off
// (block_chain.cpp dispatch_diagnostics_enabled), like NWIIU_WATCH_RANGE.

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>

namespace nwii::runtime::pclog {

struct Config {
    std::array<uint32_t, 16> pcs{};
    uint32_t count = 0;
    uint32_t max_lines = 32;
    uint32_t every = 4096;
    int mem_reg = -1;
    uint32_t mem_len = 0;
    bool enabled() const { return count != 0; }
    // Index of pc in the list, -1 when not listed.
    int index_of(uint32_t pc) const {
        for (uint32_t i = 0; i < count; ++i)
            if (pcs[i] == pc) return static_cast<int>(i);
        return -1;
    }
    // Whether hit number n (1-based) of one PC gets a line.
    bool should_log(uint64_t n) const {
        if (n <= max_lines) return true;
        return every != 0 && n % every == 0;
    }
};

// Parses the four env values (any may be null). Malformed entries are skipped.
inline Config parse(const char* pcs, const char* max, const char* every, const char* mem) {
    Config c;
    if (pcs != nullptr) {
        const char* p = pcs;
        while (*p != '\0' && c.count < c.pcs.size()) {
            char* end = nullptr;
            const unsigned long v = std::strtoul(p, &end, 16);
            if (end == p) {  // not a hex number: skip one character
                ++p;
                continue;
            }
            if (v != 0 && v <= 0xFFFFFFFFul && (v & 3u) == 0) c.pcs[c.count++] = static_cast<uint32_t>(v);
            p = end;
            while (*p == ',' || *p == ' ') ++p;
        }
    }
    if (max != nullptr) {
        const unsigned long v = std::strtoul(max, nullptr, 10);
        if (v >= 1 && v <= 100000) c.max_lines = static_cast<uint32_t>(v);
    }
    if (every != nullptr) {
        char* end = nullptr;
        const unsigned long v = std::strtoul(every, &end, 10);
        if (end != every) c.every = static_cast<uint32_t>(v > 0xFFFFFFFFul ? 0xFFFFFFFFul : v);
    }
    if (mem != nullptr && (mem[0] == 'r' || mem[0] == 'R')) {
        char* end = nullptr;
        const unsigned long reg = std::strtoul(mem + 1, &end, 10);
        if (end != mem + 1 && *end == ':' && reg < 32) {
            const unsigned long len = std::strtoul(end + 1, nullptr, 0);
            if (len >= 1 && len <= 0x400) {
                c.mem_reg = static_cast<int>(reg);
                c.mem_len = static_cast<uint32_t>(len);
            }
        }
    }
    return c;
}

inline const Config& config() {
    static const Config c = parse(std::getenv("NWIIU_PC_LOG"), std::getenv("NWIIU_PC_LOG_MAX"),
                                  std::getenv("NWIIU_PC_LOG_EVERY"), std::getenv("NWIIU_PC_LOG_MEM"));
    return c;
}

// The values one line needs; read32 / read8 read guest memory (they may
// return 0 for unmapped addresses; the caller decides).
struct Hit {
    uint32_t pc = 0, lr = 0, thread = 0;
    uint64_t n = 0;
    const uint32_t* gpr = nullptr;  // 32 registers
};

// Formats one PCLOG line (no trailing newline).
inline std::string format(const Config& c, const Hit& h,
                          const std::function<uint32_t(uint32_t)>& read32,
                          const std::function<uint8_t(uint32_t)>& read8) {
    std::string out;
    char buf[96];
    std::snprintf(buf, sizeof buf, "PCLOG pc=%08X n=%llu th=%u lr=%08X", h.pc,
                  static_cast<unsigned long long>(h.n), h.thread, h.lr);
    out += buf;
    for (const int r : {3, 4, 5, 6, 20, 31}) {
        std::snprintf(buf, sizeof buf, " r%d=%08X", r, h.gpr[r]);
        out += buf;
    }
    out += " bt=";
    uint32_t sp = h.gpr[1];
    for (int k = 0; k < 8; ++k) {
        // A back chain must grow upwards and stay word-aligned; anything else
        // ends the walk (bad frame, bottom of the stack).
        const uint32_t prev = read32(sp);
        if (prev == 0 || (prev & 3u) != 0 || prev <= sp || prev - sp > 0x100000u) break;
        std::snprintf(buf, sizeof buf, "%s%08X", k == 0 ? "" : ",", read32(prev + 4));
        out += buf;
        sp = prev;
    }
    if (c.mem_reg >= 0 && c.mem_len != 0) {
        const uint32_t base = h.gpr[c.mem_reg];
        std::snprintf(buf, sizeof buf, " mem=r%d@%08X:", c.mem_reg, base);
        out += buf;
        for (uint32_t i = 0; i < c.mem_len; ++i) {
            std::snprintf(buf, sizeof buf, "%02X", read8(base + i));
            out += buf;
        }
    }
    return out;
}

}  // namespace nwii::runtime::pclog
