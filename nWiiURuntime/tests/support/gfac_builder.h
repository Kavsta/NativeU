#pragma once

// Synthetic Good-Feel GFAC / GFCP builder for tests (no game data): writes the
// layout documented in runtime/gfac.h. The byte pair encoder is a small greedy
// one (most frequent adjacent pair -> an unused code, repeated), enough to
// produce real pair expansions, nested pairs and several blocks.

#include <array>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace gfac_fx {

inline void le32(std::vector<uint8_t>& o, size_t at, uint32_t v) {
    if (o.size() < at + 4) o.resize(at + 4, 0);
    for (int i = 0; i < 4; ++i) o[at + i] = static_cast<uint8_t>(v >> (8 * i));
}

// One block: pair table + u16 BE count + codes. `pairs` rounds of pair replacement.
inline void bpe_block(std::vector<uint8_t>& out, std::vector<uint8_t> data, int pairs) {
    std::array<int, 256> left{}, right{};
    for (int i = 0; i < 256; ++i) left[i] = i;
    for (int round = 0; round < pairs; ++round) {
        std::array<bool, 256> used{};
        for (uint8_t b : data) used[b] = true;
        for (int c = 0; c < 256; ++c) if (left[c] != c) used[c] = true;
        int code = -1;
        for (int c = 255; c >= 0; --c) if (!used[c]) { code = c; break; }
        if (code < 0) break;
        std::map<std::pair<uint8_t, uint8_t>, int> count;
        for (size_t i = 0; i + 1 < data.size(); ++i) ++count[{data[i], data[i + 1]}];
        std::pair<uint8_t, uint8_t> best{};
        int best_n = 1;
        for (const auto& [p, n] : count) if (n > best_n) { best = p; best_n = n; }
        if (best_n < 2) break;
        left[code] = best.first;
        right[code] = best.second;
        std::vector<uint8_t> next;
        for (size_t i = 0; i < data.size(); ++i) {
            if (i + 1 < data.size() && data[i] == best.first && data[i + 1] == best.second) {
                next.push_back(static_cast<uint8_t>(code));
                ++i;
            } else {
                next.push_back(data[i]);
            }
        }
        data = std::move(next);
    }
    // pair table: runs of literal codes are skipped (count byte 128 + run - 1), defined codes written as entries
    int c = 0;
    while (c < 256) {
        int run = 0;
        while (c + run < 256 && left[c + run] == c + run && run < 128) ++run;
        if (run > 0 && c + run == 256) {
            out.push_back(static_cast<uint8_t>(127 + run));  // skip to the end
            break;
        }
        // skip `run` literals (0 = none), then one entry for code c + run
        out.push_back(static_cast<uint8_t>(run > 0 ? 127 + run : 0));
        c += run;
        out.push_back(static_cast<uint8_t>(left[c]));
        if (left[c] != c) out.push_back(static_cast<uint8_t>(right[c]));
        ++c;
    }
    out.push_back(static_cast<uint8_t>(data.size() >> 8));
    out.push_back(static_cast<uint8_t>(data.size()));
    out.insert(out.end(), data.begin(), data.end());
}

// GFCP method-1 stream (no header) of `raw`, `block` bytes per block.
inline std::vector<uint8_t> bpe(const std::vector<uint8_t>& raw, int pairs = 8, size_t block = 4096) {
    std::vector<uint8_t> out;
    for (size_t i = 0; i < raw.size(); i += block) {
        const size_t n = std::min(block, raw.size() - i);
        bpe_block(out, std::vector<uint8_t>(raw.begin() + static_cast<std::ptrdiff_t>(i),
                                            raw.begin() + static_cast<std::ptrdiff_t>(i + n)),
                  pairs);
    }
    return out;
}

struct Member {
    std::string name;
    std::vector<uint8_t> bytes;
};

// A GFAC archive: header, file table, names, data at `data_offset` (members 16-byte aligned).
inline std::vector<uint8_t> archive(const std::vector<Member>& members, bool compressed = true,
                                    uint32_t data_offset = 0x2000) {
    std::vector<uint8_t> image;  // data region
    std::vector<uint32_t> offsets;
    for (const auto& m : members) {
        while (image.size() % 16 != 0) image.push_back(0);
        offsets.push_back(data_offset + static_cast<uint32_t>(image.size()));
        image.insert(image.end(), m.bytes.begin(), m.bytes.end());
    }
    std::vector<uint8_t> f(data_offset, 0);
    f[0] = 'G'; f[1] = 'F'; f[2] = 'A'; f[3] = 'C';
    le32(f, 0x04, 0x0301);
    le32(f, 0x08, compressed ? 1 : 0);
    le32(f, 0x0C, 0x2C);
    le32(f, 0x14, data_offset);
    le32(f, 0x2C, static_cast<uint32_t>(members.size()));
    size_t names = 0x30 + 16 * members.size();
    for (size_t i = 0; i < members.size(); ++i) {
        const size_t e = 0x30 + 16 * i;
        le32(f, e, 0x1234 + static_cast<uint32_t>(i));
        le32(f, e + 4, static_cast<uint32_t>(names) | (i + 1 == members.size() ? 0x80000000u : 0));
        le32(f, e + 8, static_cast<uint32_t>(members[i].bytes.size()));
        le32(f, e + 12, offsets[i]);
        for (char ch : members[i].name) f[names++] = static_cast<uint8_t>(ch);
        f[names++] = 0;
    }
    le32(f, 0x10, static_cast<uint32_t>(names - 0x2C));
    std::vector<uint8_t> block;
    if (compressed) {
        const auto stream = bpe(image);
        block = {'G', 'F', 'C', 'P'};
        le32(block, 0x04, 1);
        le32(block, 0x08, 1);
        le32(block, 0x0C, static_cast<uint32_t>(image.size()));
        le32(block, 0x10, static_cast<uint32_t>(stream.size()));
        block.insert(block.end(), stream.begin(), stream.end());
    } else {
        block = image;
    }
    le32(f, 0x18, static_cast<uint32_t>(block.size()));
    f.insert(f.end(), block.begin(), block.end());
    return f;
}

}  // namespace gfac_fx
