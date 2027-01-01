#pragma once

// Player trace (yoshi3p-laneA 2026-12-31): a diagnostic line per player body
// every N frames, so a test can report each player's position (and any other
// field) over time. Title-neutral: every field is a path given by the caller.
//
//   NWIIU_SHADOW_PLAYER_TRACE=N          every N game frames (0 / unset = off)
//   NWIIU_SHADOW_PLAYER_TRACE_WORDS=...  comma list of paths (default "A0:f,A4:f,A8:f"):
//       a path is hex offsets joined by '>' = "load the pointer at this offset,
//       then go on from it": "184>70" = *(*(body + 0x184) + 0x70). A suffix
//       ":f" prints the word as a float, ":b" as a byte, ":x" (default) hex.
//
// Output: "PTRACE frame=F p1=<v,v,..> p2=<..> p3=<..>" (a missing body = "-",
// an unreadable path = "?").

#include "runtime/memory.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::ptrace {

struct Path {
    std::vector<uint32_t> offsets;  // the last one is the field, earlier ones pointers
    char kind = 'x';                // 'x' hex word, 'f' float, 'b' byte
};

inline std::vector<Path> parse_paths(std::string_view text) {
    std::vector<Path> out;
    if (text.empty()) text = "A0:f,A4:f,A8:f";
    while (!text.empty()) {
        const size_t comma = text.find(',');
        std::string_view item = text.substr(0, comma);
        text = comma == std::string_view::npos ? std::string_view{} : text.substr(comma + 1);
        while (!item.empty() && item.front() == ' ') item.remove_prefix(1);
        while (!item.empty() && item.back() == ' ') item.remove_suffix(1);
        if (item.empty()) continue;
        Path p;
        if (const size_t colon = item.find(':'); colon != std::string_view::npos) {
            const std::string_view k = item.substr(colon + 1);
            if (k != "f" && k != "b" && k != "x") throw std::runtime_error("player trace: kind must be :f, :b or :x");
            p.kind = k[0];
            item = item.substr(0, colon);
        }
        for (bool more = true; more;) {
            const size_t gt = item.find('>');
            more = gt != std::string_view::npos;
            std::string tmp(item.substr(0, gt));
            item = more ? item.substr(gt + 1) : std::string_view{};
            char* end = nullptr;
            const unsigned long v = std::strtoul(tmp.c_str(), &end, 16);
            if (tmp.empty() || end == nullptr || *end != '\0' || v > 0xFFFFFFFFul)
                throw std::runtime_error("player trace: bad path element '" + tmp + "'");
            p.offsets.push_back(static_cast<uint32_t>(v));
        }
        out.push_back(std::move(p));
    }
    return out;
}

// One field of `body` as text ("?" = unreadable or a null pointer on the way).
inline std::string read_path(const GuestMemory& memory, uint32_t body, const Path& p) {
    char buf[32];
    try {
        uint32_t base = body;
        for (size_t i = 0; i + 1 < p.offsets.size(); ++i) {
            base = memory.read32(base + p.offsets[i], 0);
            if (base == 0) return "?";
        }
        const uint32_t at = base + p.offsets.back();
        if (p.kind == 'b') {
            std::snprintf(buf, sizeof buf, "%02X", memory.read8(at, 0));
        } else {
            const uint32_t w = memory.read32(at, 0);
            if (p.kind == 'f') {
                float f;
                std::memcpy(&f, &w, sizeof f);
                std::snprintf(buf, sizeof buf, "%.2f", static_cast<double>(f));
            } else {
                std::snprintf(buf, sizeof buf, "%08X", w);
            }
        }
    } catch (const GuestFault&) {
        return "?";
    } catch (...) {  // a diagnostic must never throw into the game thread (callback-backed memory)
        return "?";
    }
    return buf;
}

// "p1=<..> p2=<..> p3=<..>" for the bodies (0 = none).
inline std::string format_bodies(const GuestMemory& memory, const uint32_t (&bodies)[3], const std::vector<Path>& paths) {
    std::string out;
    for (int i = 0; i < 3; ++i) {
        if (i) out += ' ';
        out += 'p';
        out += static_cast<char>('1' + i);
        out += '=';
        if (bodies[i] == 0) {
            out += '-';
            continue;
        }
        for (size_t k = 0; k < paths.size(); ++k) {
            if (k) out += ',';
            out += read_path(memory, bodies[i], paths[k]);
        }
    }
    return out;
}

// NWIIU_SHADOW_PLAYER_TRACE: frames between lines, 0 = off.
inline uint32_t interval_in(const char* env) {
    if (env == nullptr) return 0;
    const long v = std::strtol(env, nullptr, 10);
    return v > 0 ? static_cast<uint32_t>(v) : 0;
}

} // namespace nwii::runtime::ptrace
