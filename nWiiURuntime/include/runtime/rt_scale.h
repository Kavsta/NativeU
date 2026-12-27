#pragma once

// NWIIU_RT_SCALE: render-target redefine rules (the idea of Cemu's
// TextureRedefine graphic-pack rule, reimplemented; no pack content). A rule
// matches a render target by guest size + guest surface format (+ usage) and
// gives it a scale factor:
//   factor < 1 (0.5, 0.25, 0.33): the GPU texture is guest / N (N = 2..4),
//       e.g. a 1024x1024 shadow map rendered at 512x512. Viewport, scissor and
//       the default render area follow; sampling is by normalised coords so it
//       needs no change. A depth-only pass (the Yoshi shadow map is a D16
//       depth buffer) is matched on the depth surface; its placeholder colour
//       target follows the depth size.
//   factor 0.75: guest * 3 / 4 (1280x720 -> 960x540), sizes divisible by 4.
//   factor 2..4 (integer): the existing NWIIU_RES_SCALE upscale for that target.
//
//   NWIIU_RT_SCALE="1024x1024:5:0.5"          one rule
//   NWIIU_RT_SCALE="1024x1024:5:0.5,1280x720:*:2"
// Rule = WxH[:fmt[:factor[:usage]]] with fmt a guest GX2 surface format (decimal
// or 0x..., `*` or empty = any; colour and depth surfaces share the numbering,
// 0x5 = R16 colour or D16 depth) and usage color|depth|all (default all: the
// colour target and the depth buffer of that size/format). Malformed rules are
// dropped. Default off (unset or no valid rule).
//
// Pure helpers, no SDL: unit tested in tests/rt_scale_test.cpp.

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::rtscale {

enum class Usage : uint8_t { color = 1, depth = 2, all = 3 };

struct Rule {
    uint32_t w{}, h{};
    int64_t fmt{-1};   // -1 = any guest format
    uint32_t up{1};    // 1..4
    uint32_t down{1};  // 1..4 (up > 1 with down > 1 only for 3/4)
    Usage usage{Usage::all};
    bool controller{false};  // nxscalectl: the NWIIU_NX_RENDER_SCALE=auto rule (dynres.h)
};

struct Result {
    uint32_t up{1}, down{1};
    bool changed() const { return up != 1 || down != 1; }
};

inline bool parse_uint(std::string_view t, uint64_t& out, int base = 10) {
    if (t.empty()) return false;
    std::string s(t);
    char* end = nullptr;
    const unsigned long long v = std::strtoull(s.c_str(), &end, base);
    if (end == s.c_str() || *end != '\0' || s[0] == '-' || s[0] == '+') return false;
    out = v;
    return true;
}

// factor text -> (up, down); false = unsupported (not 1/2..1/4 or 2..4).
inline bool parse_factor(std::string_view t, uint32_t& up, uint32_t& down) {
    if (t.empty()) return false;
    std::string s(t);
    char* end = nullptr;
    const double f = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !(f > 0.0) || !std::isfinite(f)) return false;
    up = down = 1;
    if (std::fabs(f - 1.0) < 1e-6) return true;  // identity rule: harmless
    if (f > 1.0) {
        const double r = std::round(f);
        if (std::fabs(f - r) > 1e-3 || r < 2 || r > 4) return false;
        up = static_cast<uint32_t>(r);
        return true;
    }
    if (std::fabs(f - 0.75) < 1e-3) {  // 720p -> 540p
        up = 3;
        down = 4;
        return true;
    }
    if (std::fabs(f - 0.875) < 1e-3 || std::fabs(f - 0.625) < 1e-3) {  // nxscalectl: 630p / 450p notches
        up = f > 0.75 ? 7u : 5u;
        down = 8;
        return true;
    }
    const double inv = 1.0 / f;
    const double r = std::round(inv);
    if (r < 2 || r > 4 || std::fabs(inv - r) > 0.05 * r) return false;  // 0.33 -> 3
    down = static_cast<uint32_t>(r);
    return true;
}

inline std::vector<std::string_view> split(std::string_view s, char c) {
    std::vector<std::string_view> out;
    size_t at = 0;
    while (true) {
        const size_t n = s.find(c, at);
        if (n == std::string_view::npos) {
            out.push_back(s.substr(at));
            return out;
        }
        out.push_back(s.substr(at, n - at));
        at = n + 1;
    }
}

inline bool parse_rule(std::string_view text, Rule& out) {
    const auto f = split(text, ':');
    if (f.size() < 3 || f.size() > 4) return false;  // WxH:fmt:factor[:usage]
    Rule r;
    const size_t x = f[0].find_first_of("xX");
    uint64_t w = 0, h = 0;
    if (x == std::string_view::npos || !parse_uint(f[0].substr(0, x), w) ||
        !parse_uint(f[0].substr(x + 1), h) || w == 0 || h == 0 || w > 16384 || h > 16384) {
        return false;
    }
    r.w = static_cast<uint32_t>(w);
    r.h = static_cast<uint32_t>(h);
    if (!f[1].empty() && f[1] != "*") {
        uint64_t v = 0;
        const bool hex = f[1].size() > 2 && f[1][0] == '0' && (f[1][1] == 'x' || f[1][1] == 'X');
        if (!(hex ? parse_uint(f[1].substr(2), v, 16) : parse_uint(f[1], v)) || v > 0xFFFF) {
            return false;
        }
        r.fmt = static_cast<int64_t>(v);
    }
    if (!parse_factor(f[2], r.up, r.down)) return false;
    if (f.size() == 4) {
        if (f[3] == "color") r.usage = Usage::color;
        else if (f[3] == "depth") r.usage = Usage::depth;
        else if (f[3] == "all" || f[3].empty()) r.usage = Usage::all;
        else return false;
    }
    out = r;
    return true;
}

inline std::vector<Rule> parse_rules(const char* text) {
    std::vector<Rule> out;
    if (text == nullptr) return out;
    for (auto item : split(text, ',')) {
        Rule r;
        if (parse_rule(item, r)) out.push_back(r);
    }
    return out;
}

// First matching rule wins. A downscale needs a size divisible by N so the
// guest extent is exact; otherwise it does not match. fmt < 0 = no format known
// (depth buffer, placeholder): only rules with fmt any or usage depth match.
inline Result match(const std::vector<Rule>& rules, uint32_t w, uint32_t h, int64_t fmt,
                    Usage usage) {
    for (const auto& r : rules) {
        if (r.w != w || r.h != h) continue;
        if ((static_cast<uint8_t>(r.usage) & static_cast<uint8_t>(usage)) == 0) continue;
        // a known guest format must equal the rule's; an unknown one (-1: a
        // placeholder that follows its depth buffer) matches on size alone
        if (r.fmt >= 0 && fmt >= 0 && r.fmt != fmt) continue;
        if (usage == Usage::depth && r.usage == Usage::color) continue;
        if (r.down > 1 && (w * r.up % r.down != 0 || h * r.up % r.down != 0)) continue;
        return {r.up, r.down};
    }
    return {};
}

// NWIIU_NX_RENDER_SCALE=0.875|0.75|0.625|0.5: render the 1280x720 TV scene (colour and
// depth, any format) at that factor; the scan copy upscales at present.
// Any other value = off (auto[:min[:max]] is dynres.h). Appended after the NWIIU_RT_SCALE rules (those win).
inline void add_render_scale(std::vector<Rule>& rules, const char* text) {
    if (text == nullptr) return;
    const std::string_view v(text);
    if (v != "0.875" && v != "0.75" && v != "0.625" && v != "0.5") return;
    Rule r;
    if (parse_rule(std::string("1280x720:*:") + std::string(v), r)) rules.push_back(r);
}

}  // namespace nwii::runtime::rtscale
