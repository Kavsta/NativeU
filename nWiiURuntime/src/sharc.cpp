#include "runtime/sharc.h"

#include <algorithm>
#include <map>

namespace nwii::runtime::sharc {
namespace {

bool magic(std::span<const uint8_t> d, size_t at, const char (&tag)[5]) {
    if (at > d.size() || d.size() - at < 4) return false;
    for (size_t i = 0; i < 4; ++i) {
        if (d[at + i] != static_cast<uint8_t>(tag[i])) return false;
    }
    return true;
}

bool le32(std::span<const uint8_t> d, size_t at, uint32_t& v) {
    if (at > d.size() || d.size() - at < 4) return false;
    v = uint32_t{d[at]} | (uint32_t{d[at + 1]} << 8) | (uint32_t{d[at + 2]} << 16) | (uint32_t{d[at + 3]} << 24);
    return true;
}

uint32_t rd32(std::span<const uint8_t> d, size_t at, bool big) {
    if (at > d.size() || d.size() - at < 4) return 0;
    return big ? (uint32_t{d[at]} << 24) | (uint32_t{d[at + 1]} << 16) | (uint32_t{d[at + 2]} << 8) | d[at + 3]
               : uint32_t{d[at]} | (uint32_t{d[at + 1]} << 8) | (uint32_t{d[at + 2]} << 16) | (uint32_t{d[at + 3]} << 24);
}

uint16_t rd16(std::span<const uint8_t> d, size_t at, bool big) {
    if (at > d.size() || d.size() - at < 2) return 0;
    return big ? static_cast<uint16_t>((d[at] << 8) | d[at + 1]) : static_cast<uint16_t>(d[at] | (d[at + 1] << 8));
}

// ---- SHARCFB descriptors

constexpr size_t kProgramAlignment = 0x100;
constexpr uint32_t kCfInstCallFs = 19;
constexpr size_t kMaxName = 128;
constexpr uint32_t kMaxRecords = 8192;

struct Table {
    size_t count, offset, stride;
};

struct Spec {
    bool pixel;
    size_t descriptor_size;
    uint32_t size_word;  // = register word count
    uint32_t ptr_word;
    Table tables[4];
    size_t table_count;
};

// GX2VertexShader: regs 0x00-0xCF, size 0xD0, program 0xD4, mode 0xD8, uniform blocks (0xDC, 0xE0, 12-byte
// records), uniform vars (0xE4, 0xE8, 20), initial values, loop vars, samplers (0xFC, 0x100, 12), attribs
// (0x104, 0x108, 16), ring item size, stream out, gx2r buffer (0x134 bytes). GX2PixelShader: regs 0x00-0xA3,
// size 0xA4, program 0xA8, mode 0xAC, uniform blocks (0xB0, 0xB4), vars (0xB8, 0xBC), samplers (0xD0, 0xD4).
constexpr Spec kVertex{false, 0x134, gfd::kVsSizeWord, gfd::kVsPtrWord,
                       {{0xDC, 0xE0, 12}, {0xE4, 0xE8, 20}, {0xFC, 0x100, 12}, {0x104, 0x108, 16}}, 4};
constexpr Spec kPixel{true, 0xE8, gfd::kPsSizeWord, gfd::kPsPtrWord,
                      {{0xB0, 0xB4, 12}, {0xB8, 0xBC, 20}, {0xD0, 0xD4, 12}, {0, 0, 0}}, 3};

bool name_ok(std::span<const uint8_t> d, size_t at) {
    if (at >= d.size()) return false;
    const size_t limit = std::min(d.size(), at + kMaxName);
    size_t stop = at;
    while (stop < limit && d[stop] != 0) {
        if (d[stop] < 0x20 || d[stop] >= 0x7F) return false;
        ++stop;
    }
    return stop != at && stop != limit;
}

// Number of records in the table (all names valid), or -1.
int64_t table_ok(std::span<const uint8_t> d, size_t base, const Table& t) {
    uint32_t count = 0, offset = 0;
    if (!le32(d, base + t.count, count) || !le32(d, base + t.offset, offset)) return -1;
    if (count > kMaxRecords) return -1;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t name = 0;
        if (!le32(d, base + offset + size_t{i} * t.stride, name)) return -1;
        if (!name_ok(d, base + name)) return -1;
    }
    return count;
}

// Accepts a descriptor at `base`: fills `shader`, `program` (absolute offset) and `richness` (table records).
bool descriptor(std::span<const uint8_t> d, size_t base, const Spec& spec, gfd::Shader& shader, size_t& program,
                int64_t& richness) {
    if (base > d.size() || d.size() - base < spec.descriptor_size) return false;
    uint32_t size = 0, ptr = 0, mode = 0;
    if (!le32(d, base + spec.size_word * 4, size) || !le32(d, base + spec.ptr_word * 4, ptr) ||
        !le32(d, base + (spec.ptr_word + 1) * 4, mode)) {
        return false;
    }
    if (mode > 3 || size == 0 || (size % 8) != 0 || ptr == 0) return false;
    program = base + ptr;
    if ((program % kProgramAlignment) != 0 || program >= d.size() || size > d.size() - program) return false;
    richness = 0;
    for (size_t i = 0; i < spec.table_count; ++i) {
        const int64_t n = table_ok(d, base, spec.tables[i]);
        if (n < 0) return false;
        richness += n;
    }
    uint32_t w0 = 0, w1 = 0;
    if (!le32(d, program, w0) || !le32(d, program + 4, w1)) return false;
    const bool vertex_code = w0 == 0 && ((w1 >> 23) & 0x7F) == kCfInstCallFs;
    if (vertex_code == spec.pixel) return false;
    shader = gfd::Shader{};
    shader.pixel = spec.pixel;
    shader.size_word = spec.size_word;
    shader.ptr_word = spec.ptr_word;
    shader.words.resize(spec.ptr_word + 1);
    for (uint32_t w = 0; w < spec.size_word; ++w) le32(d, base + w * 4, shader.words[w]);
    shader.words[spec.size_word] = size;
    shader.words[spec.ptr_word] = 0;
    shader.program.assign(d.begin() + static_cast<std::ptrdiff_t>(program),
                          d.begin() + static_cast<std::ptrdiff_t>(program + size));
    return true;
}

// Wii U BFRES v3 stores external files in the last resource dictionary.
// The signed offsets are relative to each pointer word. Bound the scan to
// each declared member so a bad descriptor cannot read the next member.
void collect_fres(std::span<const uint8_t> data, std::vector<gfd::Shader>& out, Stats& stats) {
    if (data.size() < 0x6C || data[4] != 3 || rd16(data, 8, true) != 0xFEFF) return;
    const size_t size = rd32(data, 12, true);
    if (size < 0x6C || size > data.size()) return;
    data = data.first(size);
    const auto relative = [&](size_t word) {
        const uint32_t raw = rd32(data, word, true);
        if (raw == 0) return size;
        const auto target = int64_t(word) + static_cast<int32_t>(raw);
        return target < 0 || target >= int64_t(size) ? size : static_cast<size_t>(target);
    };
    const auto count = rd16(data, 0x66, true);
    if (count == 0) return;
    const auto table = relative(0x4C);
    const size_t need = 24 + size_t{count} * 16;  // header, sentinel node, then entries
    if (need > size - table || rd32(data, table, true) < need ||
        rd32(data, table, true) > size - table || rd32(data, table + 4, true) != count) {
        ++stats.errors;
        return;
    }
    std::map<size_t, size_t> archives;
    for (size_t i = 0; i < count; ++i) {
        const auto desc = relative(table + 24 + i * 16 + 12);
        if (size - desc < 8) continue;
        const auto start = relative(desc);
        const auto length = rd32(data, desc + 4, true);
        if (length < 0x20 || length > size - start || !magic(data, start, "BAHS")) continue;
        if (rd32(data, start + 8, false) != length) continue;
        archives.emplace(start, length);
    }
    size_t end = 0;
    for (const auto& [start, length] : archives) {
        if (start < end) continue;  // never scan overlapping ranges twice
        end = start + length;
        ++stats.sharcfb;
        auto shaders = sharcfb_shaders(data.subspan(start, length));
        for (auto& shader : shaders) out.push_back(std::move(shader));
    }
}

constexpr int kMaxDepth = 8;

}  // namespace

std::optional<std::vector<uint8_t>> yaz0_decompress(std::span<const uint8_t> data, size_t max_output) {
    if (data.size() < 0x10 || !magic(data, 0, "Yaz0")) return std::nullopt;
    const uint32_t expected = rd32(data, 4, true);
    if (expected > max_output) return std::nullopt;
    std::vector<uint8_t> out;
    out.reserve(expected);
    size_t p = 0x10;
    uint8_t group = 0;
    int bits = 0;
    while (out.size() < expected) {
        if (bits == 0) {
            if (p >= data.size()) return std::nullopt;
            group = data[p++];
            bits = 8;
        }
        if ((group & 0x80) != 0) {
            if (p >= data.size()) return std::nullopt;
            out.push_back(data[p++]);
        } else {
            if (p + 1 >= data.size()) return std::nullopt;
            const uint32_t b1 = data[p], b2 = data[p + 1];
            p += 2;
            const size_t distance = ((b1 & 0x0F) << 8) | b2;
            size_t count = b1 >> 4;
            if (count == 0) {
                if (p >= data.size()) return std::nullopt;
                count = size_t{data[p++]} + 0x12;
            } else {
                count += 2;
            }
            if (distance + 1 > out.size()) return std::nullopt;
            const size_t start = out.size() - distance - 1;
            for (size_t i = 0; i < count && out.size() < expected; ++i) out.push_back(out[start + i]);
        }
        group = static_cast<uint8_t>(group << 1);
        --bits;
    }
    return out;
}

bool sarc_entries(std::span<const uint8_t> data, std::vector<Entry>& out) {
    out.clear();
    if (data.size() < 0x14 || !magic(data, 0, "SARC")) return false;
    bool big = true;
    if (data[6] == 0xFE && data[7] == 0xFF) {
        big = true;
    } else if (data[6] == 0xFF && data[7] == 0xFE) {
        big = false;
    } else {
        return false;
    }
    const size_t header = rd16(data, 4, big);
    const size_t data_offset = rd32(data, 12, big);
    if (data_offset > data.size()) return false;
    const size_t sfat = header;
    if (!magic(data, sfat, "SFAT") || data.size() - sfat < 12) return false;
    const size_t sfat_header = rd16(data, sfat + 4, big);
    const size_t nodes_count = rd16(data, sfat + 6, big);
    const size_t nodes = sfat + sfat_header;
    if (nodes > data.size() || (data.size() - nodes) / 16 < nodes_count) return false;
    const size_t sfnt = nodes + nodes_count * 16;
    if (!magic(data, sfnt, "SFNT") || data.size() - sfnt < 8) return false;
    const size_t pool = sfnt + rd16(data, sfnt + 4, big);
    if (pool > data.size()) return false;
    out.reserve(nodes_count);
    for (size_t i = 0; i < nodes_count; ++i) {
        const size_t node = nodes + i * 16;
        const uint32_t attributes = rd32(data, node + 4, big);
        const uint32_t start = rd32(data, node + 8, big), end = rd32(data, node + 12, big);
        if (end < start) continue;
        const size_t begin = data_offset + start, length = end - start;
        if (begin > data.size() || length > data.size() - begin) continue;
        Entry e;
        e.offset = begin;
        e.size = length;
        if ((attributes & 0x01000000u) != 0) {
            const size_t at = pool + size_t{attributes & 0xFFFFFFu} * 4;
            size_t stop = at;
            while (stop < data.size() && data[stop] != 0) ++stop;
            if (at < data.size()) e.name.assign(reinterpret_cast<const char*>(data.data() + at), stop - at);
        }
        out.push_back(std::move(e));
    }
    return true;
}

std::vector<gfd::Shader> sharcfb_shaders(std::span<const uint8_t> data) {
    std::vector<gfd::Shader> out;
    if (data.size() < 0x20 || !magic(data, 0, "BAHS")) return out;
    struct Claim {
        gfd::Shader shader;
        int64_t richness = -1;
    };
    std::map<size_t, Claim> claimed;  // program offset -> shader
    const size_t limit = data.size() > 0x40 ? data.size() - 0x40 : 0;
    for (size_t base = 0x18; base < limit; ++base) {
        for (const Spec* spec : {&kVertex, &kPixel}) {
            gfd::Shader s;
            size_t program = 0;
            int64_t richness = 0;
            if (!descriptor(data, base, *spec, s, program, richness)) continue;
            auto& c = claimed[program];
            if (richness > c.richness) {
                s.index = static_cast<uint32_t>(base);
                c.shader = std::move(s);
                c.richness = richness;
            }
            break;
        }
    }
    out.reserve(claimed.size());
    for (auto& [offset, c] : claimed) out.push_back(std::move(c.shader));
    return out;
}

void collect(std::span<const uint8_t> data, std::vector<gfd::Shader>& out, Stats& stats, int depth, Want want) {
    if (data.size() < 4) return;
    if (depth > kMaxDepth) {
        ++stats.errors;
        return;
    }
    if (magic(data, 0, "Yaz0")) {
        const auto plain = yaz0_decompress(data);
        if (!plain) {
            ++stats.errors;
            return;
        }
        ++stats.yaz0;
        collect(*plain, out, stats, depth + 1, want);
        return;
    }
    if (magic(data, 0, "SARC")) {
        std::vector<Entry> entries;
        if (!sarc_entries(data, entries)) {
            ++stats.errors;
            return;
        }
        ++stats.sarc;
        for (const auto& e : entries) collect(data.subspan(e.offset, e.size), out, stats, depth + 1, want);
        return;
    }
    if (magic(data, 0, "BAHS")) {
        if (!want.sharcfb) return;
        ++stats.sharcfb;
        auto shaders = sharcfb_shaders(data);
        for (auto& s : shaders) out.push_back(std::move(s));
        return;
    }
    if (want.sharcfb && magic(data, 0, "FRES")) collect_fres(data, out, stats);
    if (want.gfd) {
        auto shaders = gfd::find_shaders(data);
        if (shaders.empty()) return;
        ++stats.gfd_payloads;
        stats.gfd_shaders += shaders.size();
        for (auto& s : shaders) out.push_back(std::move(s));
    }
}

}  // namespace nwii::runtime::sharc
