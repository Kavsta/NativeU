#pragma once
// Synthetic AGL shader archives for tests: SHARCFB ("BAHS") payloads with
// GX2 shader descriptors, SARC archives and Yaz0 streams. No game data.
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace sharc_fx {

inline void put_le(std::vector<uint8_t>& o, size_t at, uint32_t v) {
    if (o.size() < at + 4) o.resize(at + 4, 0);
    for (int i = 0; i < 4; ++i) o[at + i] = static_cast<uint8_t>(v >> (8 * i));
}
inline void put_be(std::vector<uint8_t>& o, size_t at, uint32_t v) {
    if (o.size() < at + 4) o.resize(at + 4, 0);
    for (int i = 0; i < 4; ++i) o[at + i] = static_cast<uint8_t>(v >> (24 - 8 * i));
}
inline void put_be16(std::vector<uint8_t>& o, size_t at, uint32_t v) {
    if (o.size() < at + 2) o.resize(at + 2, 0);
    o[at] = static_cast<uint8_t>(v >> 8);
    o[at + 1] = static_cast<uint8_t>(v);
}

struct Stage {
    bool pixel = false;
    std::vector<uint32_t> regs;       // register words (the rest of the 52 / 41 are 0)
    std::vector<uint8_t> program;     // microcode (a vertex program starts with CALL_FS)
    uint32_t mode = 1;
    std::vector<std::string> names;   // one record per name in the first table (uniform blocks)
    std::vector<std::string> attribs; // vertex: attribute table records
};

// One BAHS payload: a small header, the descriptors at 4-aligned offsets from
// 0x40, their name pools, then each program at a 0x100-aligned offset.
inline std::vector<uint8_t> bahs(const std::vector<Stage>& stages, uint32_t pad_before = 0) {
    std::vector<uint8_t> o{'B', 'A', 'H', 'S'};
    o.resize(0x40 + pad_before, 0);
    put_le(o, 4, 9);  // version-like word (not interpreted)
    std::vector<size_t> bases;
    for (const auto& st : stages) {
        const size_t base = (o.size() + 3) & ~size_t{3};
        bases.push_back(base);
        const size_t dsize = st.pixel ? 0xE8 : 0x134;
        o.resize(base + dsize, 0);
        const uint32_t nregs = st.pixel ? 41 : 52;
        for (uint32_t i = 0; i < nregs && i < st.regs.size(); ++i) put_le(o, base + i * 4, st.regs[i]);
        put_le(o, base + nregs * 4, static_cast<uint32_t>(st.program.size()));
        put_le(o, base + (nregs + 2) * 4, st.mode);
        // tables: (count offset, table offset, stride) of the first table and the attribute table
        const size_t blocks_count = st.pixel ? 0xB0 : 0xDC;
        const auto table = [&](size_t count_at, const std::vector<std::string>& names, size_t stride) {
            if (names.empty()) return;
            const size_t table_at = o.size();
            o.resize(table_at + names.size() * stride, 0);
            put_le(o, base + count_at, static_cast<uint32_t>(names.size()));
            put_le(o, base + count_at + 4, static_cast<uint32_t>(table_at - base));
            for (size_t i = 0; i < names.size(); ++i) {
                const size_t name_at = o.size();
                o.insert(o.end(), names[i].begin(), names[i].end());
                o.push_back(0);
                put_le(o, table_at + i * stride, static_cast<uint32_t>(name_at - base));
                put_le(o, table_at + i * stride + 4, 0x0A);  // type
            }
            o.resize((o.size() + 3) & ~size_t{3}, 0);
        };
        table(blocks_count, st.names, 12);
        if (!st.pixel) table(0x104, st.attribs, 16);
    }
    for (size_t i = 0; i < stages.size(); ++i) {
        const size_t prog = (o.size() + 0xFF) & ~size_t{0xFF};
        o.resize(prog, 0);
        o.insert(o.end(), stages[i].program.begin(), stages[i].program.end());
        const uint32_t nregs = stages[i].pixel ? 41 : 52;
        put_le(o, bases[i] + (nregs + 1) * 4, static_cast<uint32_t>(prog - bases[i]));
    }
    o.resize(o.size() + 0x80, 0);  // the descriptor scan stops 0x40 before the end
    return o;
}

// Big-endian (or little-endian) SARC with the given named files.
inline std::vector<uint8_t> sarc(const std::vector<std::pair<std::string, std::vector<uint8_t>>>& files,
                                 bool big = true) {
    const auto p32 = [&](std::vector<uint8_t>& o, size_t at, uint32_t v) { big ? put_be(o, at, v) : put_le(o, at, v); };
    const auto p16 = [&](std::vector<uint8_t>& o, size_t at, uint32_t v) {
        if (o.size() < at + 2) o.resize(at + 2, 0);
        if (big) {
            put_be16(o, at, v);
        } else {
            o[at] = static_cast<uint8_t>(v);
            o[at + 1] = static_cast<uint8_t>(v >> 8);
        }
    };
    std::vector<uint8_t> o{'S', 'A', 'R', 'C'};
    o.resize(0x14, 0);
    p16(o, 4, 0x14);
    o[6] = big ? 0xFE : 0xFF;
    o[7] = big ? 0xFF : 0xFE;
    const size_t sfat = 0x14;
    o.resize(sfat + 12, 0);
    o[sfat] = 'S'; o[sfat + 1] = 'F'; o[sfat + 2] = 'A'; o[sfat + 3] = 'T';
    p16(o, sfat + 4, 12);
    p16(o, sfat + 6, static_cast<uint32_t>(files.size()));
    p32(o, sfat + 8, 0x65);
    const size_t nodes = sfat + 12;
    o.resize(nodes + files.size() * 16, 0);
    const size_t sfnt = o.size();
    o.resize(sfnt + 8, 0);
    o[sfnt] = 'S'; o[sfnt + 1] = 'F'; o[sfnt + 2] = 'N'; o[sfnt + 3] = 'T';
    p16(o, sfnt + 4, 8);
    std::vector<uint32_t> name_off;
    for (const auto& f : files) {
        name_off.push_back(static_cast<uint32_t>((o.size() - (sfnt + 8)) / 4));
        o.insert(o.end(), f.first.begin(), f.first.end());
        o.push_back(0);
        o.resize((o.size() + 3) & ~size_t{3}, 0);
    }
    const size_t data = (o.size() + 0xFF) & ~size_t{0xFF};
    o.resize(data, 0);
    p32(o, 12, static_cast<uint32_t>(data));
    for (size_t i = 0; i < files.size(); ++i) {
        const size_t start = ((o.size() + 0x7F) & ~size_t{0x7F}) - data;
        o.resize(data + start, 0);
        o.insert(o.end(), files[i].second.begin(), files[i].second.end());
        const size_t node = nodes + i * 16;
        p32(o, node, static_cast<uint32_t>(i * 0x1111));
        p32(o, node + 4, 0x01000000u | name_off[i]);
        p32(o, node + 8, static_cast<uint32_t>(start));
        p32(o, node + 12, static_cast<uint32_t>(start + files[i].second.size()));
    }
    p32(o, 8, static_cast<uint32_t>(o.size()));
    return o;
}

// Yaz0 stream: literals, plus a back reference for every run of >= 3 equal
// bytes (distance 0 = the previous byte; short form up to 17, long form up to 0x111).
inline std::vector<uint8_t> yaz0(const std::vector<uint8_t>& raw) {
    std::vector<uint8_t> o{'Y', 'a', 'z', '0'};
    o.resize(0x10, 0);
    put_be(o, 4, static_cast<uint32_t>(raw.size()));
    size_t i = 0;
    while (i < raw.size()) {
        const size_t head = o.size();
        o.push_back(0);
        uint8_t group = 0;
        for (int bit = 7; bit >= 0 && i < raw.size(); --bit) {
            size_t run = 0;
            if (i > 0) {
                while (i + run < raw.size() && raw[i + run] == raw[i - 1] && run < 0x111) ++run;
            }
            if (run >= 3) {
                if (run <= 17) {
                    o.push_back(static_cast<uint8_t>((run - 2) << 4));
                    o.push_back(0);
                } else {
                    o.push_back(0);
                    o.push_back(0);
                    o.push_back(static_cast<uint8_t>(run - 0x12));
                }
                i += run;
            } else {
                group |= static_cast<uint8_t>(1u << bit);
                o.push_back(raw[i++]);
            }
        }
        o[head] = group;
    }
    return o;
}

}  // namespace sharc_fx
