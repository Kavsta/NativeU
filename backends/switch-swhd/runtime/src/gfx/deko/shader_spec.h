// SPDX-License-Identifier: MPL-2.0
// (swhd-base yexpshspec) Per-state specialised pixel shaders, picked at draw time by EXACT uniform words.
// Pure (no deko3d, no guest memory): the host test (tools/swhdbase/test_shader_spec.cpp) checks it as is.
//
// YEXP_SHADER_SPEC=1 (default OFF): shaders_dk.cpp loads <dir>/yexp-shspec.tsv and <dir>/yexp-shspec.wdk1 (dir =
// YEXP_SHADER_SPEC_DIR, else the pack's folder). The table (tools/swhdbase/shspec.py emit) has one line per variant:
//   <ps glslHash, 16 hex> TAB <variant hash, 16 hex> TAB <slot>:<byte offset>=<hex32>[,...]
// slot = the deko3d UBO slot of the stock shader (glsl_to_deko's binding number; the ufBlock's slot too), offset = bytes
// into that buffer, value = the little-endian 32-bit word the GPU reads there. A draw of that pixel shader uses the FIRST
// variant whose every word equals the word in the buffer the draw binds (draw.cpp spec_pick reads the bound stream bytes,
// not guest memory: a memo's earlier copy is what the GPU reads); otherwise the stock shader. A variant folds exactly
// the words it lists. That the COMPILED variant computes what stock computes is not proven here: uam may fold the
// literals differently from run-time math (NaN / Inf / denormal operands); the bench proves it on captured inputs
// (shbench_verdict.py EXACT) and only such variants go into a table.
#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>
#include <unordered_map>
#include <vector>

namespace gfxdk::shspec {

struct Word {
    uint8_t slot = 0;
    uint32_t offset = 0;  // bytes, a multiple of 4
    uint32_t value = 0;
};
struct Variant {
    uint64_t hash = 0;
    std::vector<Word> words;
};
struct Table {
    std::unordered_map<uint64_t, std::vector<Variant>> byPs;  // in file order
    size_t variants = 0;
};

constexpr int kMaxSlots = 16;          // deko3d UBO slots per stage (glsl_convert.h kMaxUniformBuffers)
constexpr uint32_t kMaxOffset = 0x10000;  // a bound uniform buffer is at most 64 KiB

inline bool parse_hex(const std::string& s, uint64_t max, uint64_t* out) {
    if (s.empty() || s.size() > 16) return false;
    uint64_t v = 0;
    for (char c : s) {
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0) return false;
        v = v << 4 | uint64_t(d);
    }
    if (v > max) return false;
    *out = v;
    return true;
}

inline bool parse_dec(const std::string& s, uint64_t max, uint64_t* out) {
    if (s.empty() || s.size() > 6) return false;
    uint64_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return false;
        v = v * 10 + uint64_t(c - '0');
    }
    if (v > max) return false;
    *out = v;
    return true;
}

// one match list "slot:off=hex,..." -> words (sorted as given); false on any malformed item, a slot >= kMaxSlots,
// an offset not 4-aligned or past 64 KiB, or the same word twice
inline bool parse_match(const std::string& s, std::vector<Word>* out) {
    out->clear();
    size_t i = 0;
    while (i <= s.size()) {
        size_t e = s.find(',', i);
        if (e == std::string::npos) e = s.size();
        const std::string item = s.substr(i, e - i);
        const size_t colon = item.find(':'), eq = item.find('=');
        if (colon == std::string::npos || eq == std::string::npos || eq < colon) return false;  // (eq < colon: the slot holds '=' and fails anyway)
        uint64_t slot, off, val;
        if (!parse_dec(item.substr(0, colon), kMaxSlots - 1, &slot) ||
            !parse_dec(item.substr(colon + 1, eq - colon - 1), kMaxOffset - 4, &off) || (off & 3) ||
            !parse_hex(item.substr(eq + 1), 0xFFFFFFFFull, &val))
            return false;
        for (const Word& w : *out)
            if (w.slot == slot && w.offset == off) return false;
        out->push_back({uint8_t(slot), uint32_t(off), uint32_t(val)});
        i = e + 1;
    }
    return true;  // (an empty list never gets here: its one item has no ':')
}

// the whole table; '#' lines and blank lines skipped; false (with *error) on the first bad line: a table that is
// not fully understood is not used at all
inline bool parse_table(const std::string& text, Table* out, std::string* error) {
    out->byPs.clear();
    out->variants = 0;
    size_t pos = 0, lineNo = 0;
    while (pos < text.size()) {
        size_t e = text.find('\n', pos);
        if (e == std::string::npos) e = text.size();
        std::string line = text.substr(pos, e - pos);
        pos = e + 1;
        lineNo++;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t t1 = line.find('\t'), t2 = t1 == std::string::npos ? t1 : line.find('\t', t1 + 1);
        uint64_t ps, vh;
        Variant v;
        if (t2 == std::string::npos ||  // (a fourth column fails the match parse: a tab is no hex digit)
            !parse_hex(line.substr(0, t1), ~0ull, &ps) || !parse_hex(line.substr(t1 + 1, t2 - t1 - 1), ~0ull, &vh) ||
            vh == ps || !parse_match(line.substr(t2 + 1), &v.words)) {
            if (error) *error = "line " + std::to_string(lineNo) + ": not <ps>\\t<variant>\\t<slot:off=hex,...>";
            out->byPs.clear();
            out->variants = 0;
            return false;
        }
        v.hash = vh;
        out->byPs[ps].push_back(std::move(v));
        out->variants++;
    }
    return true;
}

// The first variant whose every word equals what read(slot, offset, &value) gives (read returns false when the
// word cannot be read: that variant is not taken). -1: none (draw the stock shader).
template <class Read>
inline int select(const std::vector<Variant>& vs, Read&& read) {
    for (size_t i = 0; i < vs.size(); i++) {
        bool all = true;
        for (const Word& w : vs[i].words) {
            uint32_t v;
            if (!read(w.slot, w.offset, &v) || v != w.value) {
                all = false;
                break;
            }
        }
        if (all) return int(i);
    }
    return -1;
}

// The word a draw's uniform buffer holds at `offset`, given the bytes the draw uploads from guest memory: `data` with
// `dataSize` valid bytes (the guest's block, min(guest size, the shader's declared size)), zeros after that up to the
// bound size (draw.cpp prepare_stage: a multiple of 256, at most 64 KiB). false: past the bound size (the GPU reads 0
// there too, but such a word is never keyed by the tool; refusing keeps a wrong table from matching).
inline bool word_at(const uint8_t* data, uint32_t dataSize, uint32_t bound, uint32_t offset, uint32_t* out) {
    if (offset + 4 > bound) return false;
    uint32_t v = 0;
    for (uint32_t k = 0; k < 4; k++) {
        const uint32_t at = offset + k;
        const uint32_t b = (data && at < dataSize) ? data[at] : 0;
        v |= b << (8 * k);  // little-endian: the GPU's view of the bytes
    }
    *out = v;
    return true;
}

// YEXP_SHADER_SPEC: nullptr, "" or "0" = off; "1" = on; anything else = off (logged by the caller)
inline bool enabled(const char* s) { return s && s[0] == '1' && s[1] == 0; }

}  // namespace gfxdk::shspec
