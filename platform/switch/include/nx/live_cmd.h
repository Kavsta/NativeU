// nxlive49 (2026-12-26): commands of the Wi-Fi debug server added on top of nxab (ab_proto.h) and nxnetdbg
// (netdbg.h), NWIIU_NX_NETDBG=1 only. Parsed first; Op::none = not one of these (try the others).
//   SET <word> <value> | SET <word>=<value>   live word (runtime/live_words.h), applied at the owner's frame boundary
//   GET <word>                                 value + live/boot
//   LIST live|boot|all
//   SHOT [1|2|4] [png|ppm]                     presented picture at 1/f size (default 2 = 640x360, png), <= 1/s
//   SHADER override <key> default|plain|base|off
//   SHADER inject <key> <bytes>                + exactly <bytes> raw DKSH bytes after the newline
//   SHADER revert <key> | SHADER clear | SHADER list
//   DRAWS dump                                 the draws of the next frame, one `R` line each
// Pure, host-tested.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "nx/shader_ovr.h"

namespace nwii::nx::livecmd {

enum class Op : uint8_t { none, bad, set, get, list, shot, sh_override, sh_inject, sh_revert, sh_clear, sh_list, draws };
struct Cmd {
    Op op{Op::none};
    std::string word, value, why;
    int list_what{0};  // 0 live, 1 boot, 2 all
    uint32_t factor{2};
    bool ppm{false};
    shovr::Key key{};
    std::string key_text;
    shovr::Mode mode{shovr::Mode::none};
    uint32_t bytes{0};
};

inline std::vector<std::string> split(const std::string& s) {
    std::vector<std::string> t;
    for (size_t i = 0; i < s.size();) {
        while (i < s.size() && s[i] == ' ') ++i;
        size_t j = i;
        while (j < s.size() && s[j] != ' ') ++j;
        if (j > i) t.push_back(s.substr(i, j - i));
        i = j;
    }
    return t;
}
inline std::string up(std::string s) {
    for (char& c : s) if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    return s;
}

inline Cmd parse(const char* line) {
    Cmd c;
    if (line == nullptr) return c;
    std::string s(line);
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' ')) s.pop_back();
    if (s.size() > 256) return c;
    for (const char ch : s)
        if (ch < ' ' || ch > '~') return c;
    const auto t = split(s);
    if (t.empty()) return c;
    const std::string k = up(t[0]);
    auto bad = [&](const char* why) { c.op = Op::bad; c.why = why; return c; };
    if (k == "SET") {
        if (t.size() == 2 && t[1].find('=') != std::string::npos && t[1].find('=') > 0) {
            c.word = t[1].substr(0, t[1].find('='));
            c.value = t[1].substr(t[1].find('=') + 1);
        } else if (t.size() == 3) {
            c.word = t[1];
            c.value = t[2];
        } else {
            return bad("usage: SET <word> <value> | SET <word>=<value>");
        }
        if (c.value.empty() || c.word.size() > 64 || c.value.size() > 40) return bad("usage: SET <word> <value>");
        c.op = Op::set;
    } else if (k == "GET") {
        if (t.size() != 2) return bad("usage: GET <word>");
        c.op = Op::get;
        c.word = t[1];
    } else if (k == "LIST") {
        const std::string w = t.size() >= 2 ? up(t[1]) : "LIVE";
        if (t.size() > 2 || (w != "LIVE" && w != "BOOT" && w != "ALL")) return bad("usage: LIST live|boot|all");
        c.op = Op::list;
        c.list_what = w == "LIVE" ? 0 : w == "BOOT" ? 1 : 2;
    } else if (k == "SHOT") {
        c.op = Op::shot;
        for (size_t i = 1; i < t.size(); ++i) {
            const std::string a = up(t[i]);
            if (a == "1" || a == "2" || a == "4") c.factor = static_cast<uint32_t>(a[0] - '0');
            else if (a == "PNG") c.ppm = false;
            else if (a == "PPM") c.ppm = true;
            else return bad("usage: SHOT [1|2|4] [png|ppm]");
        }
    } else if (k == "SHADER") {
        if (t.size() < 2) return bad("usage: SHADER override|inject|revert|clear|list ...");
        const std::string sub = up(t[1]);
        if (sub == "CLEAR" && t.size() == 2) { c.op = Op::sh_clear; return c; }
        if (sub == "LIST" && t.size() == 2) { c.op = Op::sh_list; return c; }
        if (t.size() < 3) return bad("usage: SHADER override|inject|revert <key> ...");
        c.key_text = t[2];
        if (!shovr::parse_key(t[2], c.key, &c.why)) { c.op = Op::bad; return c; }
        if (sub == "OVERRIDE") {
            if (t.size() != 4 || !shovr::parse_mode(t[3], c.mode) || c.mode == shovr::Mode::inject)
                return bad("usage: SHADER override <key> default|plain|base|off");
            c.op = Op::sh_override;
        } else if (sub == "INJECT") {
            uint64_t n = 0;
            if (t.size() != 4 || t[3].empty() || t[3].size() > 8) return bad("usage: SHADER inject <key.vert|key.frag> <bytes>");
            for (const char ch : t[3]) {
                if (ch < '0' || ch > '9') return bad("usage: SHADER inject <key.vert|key.frag> <bytes>");
                n = n * 10 + static_cast<uint64_t>(ch - '0');
            }
            if (c.key.bits != 64 || c.key.stage == 2) return bad("inject needs the full 16-digit key with .vert or .frag");
            if (n < 24 || n > shovr::kMaxInject) return bad("inject size must be 24 B .. 1 MiB");
            c.bytes = static_cast<uint32_t>(n);
            c.mode = shovr::Mode::inject;
            c.op = Op::sh_inject;
        } else if (sub == "REVERT" && t.size() == 3) {
            c.op = Op::sh_revert;
        } else {
            return bad("usage: SHADER override|inject|revert <key> ...");
        }
    } else if (k == "DRAWS") {
        if (t.size() != 2 || up(t[1]) != "DUMP") return bad("usage: DRAWS dump");
        c.op = Op::draws;
    }
    return c;
}

}  // namespace nwii::nx::livecmd
