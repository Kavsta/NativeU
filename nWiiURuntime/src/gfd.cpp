#include "runtime/gfd.h"

#include <algorithm>
#include <cstring>
#include <set>

#include <zlib.h>

namespace nwii::runtime::gfd {

namespace {

constexpr uint32_t kBlockHeader = 0x20;
constexpr uint32_t kMaxBlocks = 4096;

uint32_t be32(std::span<const uint8_t> b, size_t at) {
    return (uint32_t{b[at]} << 24) | (uint32_t{b[at + 1]} << 16) | (uint32_t{b[at + 2]} << 8) |
           uint32_t{b[at + 3]};
}

struct Block {
    uint32_t type = 0, index = 0;
    size_t data = 0, size = 0;
    bool used = false;
};

}  // namespace

std::vector<Shader> find_shaders(std::span<const uint8_t> bytes) {
    std::vector<Shader> out;
    // Embedded GFD streams can start at any byte in a packed resource.
    // Skip directly to candidate magic bytes, then validate the full stream.
    for (size_t at = 0; bytes.size() - at >= 0x40; ++at) {
        const auto* next = static_cast<const uint8_t*>(
            std::memchr(bytes.data() + at, 'G', bytes.size() - at - 0x40 + 1));
        if (!next) break;
        at = static_cast<size_t>(next - bytes.data());
        if (std::memcmp(bytes.data() + at, "Gfx2", 4) != 0) continue;
        const uint32_t hs = be32(bytes, at + 4);
        if (hs < 0x10 || hs > 0x100 || at + hs + kBlockHeader > bytes.size()) continue;
        std::vector<Block> blocks;
        size_t p = at + hs;
        while (blocks.size() < kMaxBlocks && p + kBlockHeader <= bytes.size() &&
               std::memcmp(bytes.data() + p, "BLK{", 4) == 0) {
            if (be32(bytes, p + 4) != kBlockHeader) break;
            Block b;
            b.type = be32(bytes, p + 16);
            const uint32_t dsz = be32(bytes, p + 20);
            b.index = be32(bytes, p + 28);
            b.data = p + kBlockHeader;
            if (b.data > bytes.size() || dsz > bytes.size() - b.data) break;
            b.size = dsz;
            blocks.push_back(b);
            p = b.data + dsz;
            if (b.type == 1) break;  // end of file block
        }
        if (blocks.empty()) continue;
        for (size_t i = 0; i < blocks.size(); ++i) {
            const Block& h = blocks[i];
            const bool vs = h.type == 3, ps = h.type == 6;
            if (!vs && !ps) continue;
            const uint32_t size_word = vs ? kVsSizeWord : kPsSizeWord;
            const uint32_t ptr_word = vs ? kVsPtrWord : kPsPtrWord;
            if (h.size < (ptr_word + 1) * 4) continue;
            const uint32_t prog_type = vs ? 5 : 7;
            Block* prog = nullptr;  // the program block of the same index that follows
            for (size_t j = i + 1; j < blocks.size(); ++j) {
                if (blocks[j].type == prog_type && blocks[j].index == h.index && !blocks[j].used) {
                    prog = &blocks[j];
                    break;
                }
                if (blocks[j].type == h.type) break;  // the next header of this kind comes first
            }
            if (prog == nullptr) continue;
            Shader s;
            s.pixel = ps;
            s.size_word = size_word;
            s.ptr_word = ptr_word;
            s.index = h.index;
            s.words.resize(ptr_word + 1);
            for (uint32_t w = 0; w < s.words.size(); ++w) s.words[w] = be32(bytes, h.data + w * 4);
            const uint32_t psize = s.words[size_word];
            if (psize == 0 || psize > prog->size) continue;
            s.words[ptr_word] = 0;
            s.program.assign(bytes.begin() + static_cast<std::ptrdiff_t>(prog->data),
                             bytes.begin() + static_cast<std::ptrdiff_t>(prog->data + psize));
            prog->used = true;
            out.push_back(std::move(s));
        }
        at = p - 1;  // resume after this container's last block
    }
    return out;
}

std::vector<Region> rpx_data_regions(std::span<const uint8_t> rpx) {
    std::vector<Region> out;
    if (rpx.size() < 0x34 || std::memcmp(rpx.data(), "\x7f" "ELF", 4) != 0) return out;
    const uint32_t shoff = be32(rpx, 0x20);
    const uint32_t entsize = (uint32_t{rpx[0x2e]} << 8) | rpx[0x2f];
    const uint32_t count = (uint32_t{rpx[0x30]} << 8) | rpx[0x31];
    if (entsize < 40 || count == 0 || count > 256 || shoff > rpx.size() ||
        uint64_t{count} * entsize > rpx.size() - shoff) {
        return out;
    }
    constexpr uint32_t kAlloc = 2, kExec = 4, kZlib = 0x08000000;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t at = shoff + size_t{i} * entsize;
        const uint32_t type = be32(rpx, at + 4), flags = be32(rpx, at + 8), addr = be32(rpx, at + 12);
        const uint32_t off = be32(rpx, at + 16), size = be32(rpx, at + 20);
        if (type != 1 || (flags & kAlloc) == 0 || (flags & kExec) != 0 || size == 0) continue;
        if (off > rpx.size() || size > rpx.size() - off) continue;
        Region r;
        r.address = addr;
        if ((flags & kZlib) != 0) {
            if (size < 8) continue;
            const uint32_t inflated = be32(rpx, off);
            if (inflated == 0 || inflated > (64u << 20)) continue;
            r.bytes.resize(inflated);
            uLongf got = inflated;
            if (uncompress(r.bytes.data(), &got, rpx.data() + off + 4, size - 4) != Z_OK || got != inflated) continue;
        } else {
            r.bytes.assign(rpx.begin() + off, rpx.begin() + off + size);
        }
        out.push_back(std::move(r));
    }
    return out;
}

static std::vector<Shader> scan_structs(std::span<const Region> regions, bool relative) {
    std::vector<Shader> out;
    std::set<std::pair<std::vector<uint32_t>, std::vector<uint8_t>>> seen;
    const auto program_at = [&](uint32_t ptr, uint32_t size) -> const uint8_t* {
        for (const auto& r : regions) {
            if (ptr >= r.address && uint64_t{ptr} + size <= uint64_t{r.address} + r.bytes.size()) {
                return r.bytes.data() + (ptr - r.address);
            }
        }
        return nullptr;
    };
    std::vector<size_t> order(regions.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return regions[a].address < regions[b].address; });
    for (const size_t ri : order) {
        const auto& r = regions[ri];
        const std::span<const uint8_t> b(r.bytes);
        // GX2 fills unused vertex-shader slots with all-ones (out ids) / 0xFF (semantics): this is what tells a vertex
        // struct from a pixel struct read at the same size/pointer words (11 words apart).
        const auto vs_shape = [&](size_t at) {
            const uint32_t n_out = be32(b, at + 3 * 4), n_sem = be32(b, at + 16 * 4);
            if (n_out > 10 || n_sem > 32) return false;
            for (uint32_t i = n_out; i < 10; ++i) {
                if (be32(b, at + (4 + i) * 4) != 0xFFFFFFFFu) return false;
            }
            for (uint32_t i = n_sem; i < 32; ++i) {
                if (be32(b, at + (17 + i) * 4) != 0xFFu) return false;
            }
            return true;
        };
        for (const bool vs : {true, false}) {
            const uint32_t size_word = vs ? kVsSizeWord : kPsSizeWord;
            const uint32_t ptr_word = vs ? kVsPtrWord : kPsPtrWord;
            const size_t span_bytes = (ptr_word + 1) * 4;
            for (size_t at = 0; at + span_bytes <= b.size(); at += 4) {
                const size_t field = at + ptr_word * 4;
                const uint32_t raw = be32(b, field);
                if (!raw) continue;
                const int64_t address = relative ? int64_t(field) + static_cast<int32_t>(raw) : int64_t(raw);
                if (address <= 0 || address > UINT32_MAX) continue;
                const uint32_t ptr = static_cast<uint32_t>(address);
                if (ptr == 0 || (ptr & 0xFF) != 0) continue;
                const uint32_t psize = be32(b, at + size_word * 4);
                if (psize < 8 || psize > 0x10000 || (psize & 7) != 0) continue;
                if (vs) {
                    if (!vs_shape(at)) continue;
                } else {
                    if (be32(b, at + 4 * 4) > 32) continue;
                    // the same words read as a vertex struct 11 words earlier: that reading wins
                    if (at >= 11 * 4 && vs_shape(at - 11 * 4) && be32(b, at - 11 * 4 + 53 * 4) == raw) continue;
                }
                const uint8_t* prog = program_at(ptr, psize);
                if (prog == nullptr) continue;
                Shader s;
                s.pixel = !vs;
                s.size_word = size_word;
                s.ptr_word = ptr_word;
                s.words.resize(ptr_word + 1);
                for (uint32_t w = 0; w < s.words.size(); ++w) s.words[w] = be32(b, at + w * 4);
                s.words[ptr_word] = 0;
                s.program.assign(prog, prog + psize);
                if (!seen.emplace(s.words, s.program).second) continue;
                out.push_back(std::move(s));
            }
        }
    }
    return out;
}

std::vector<Shader> find_struct_shaders(std::span<const Region> regions) {
    return scan_structs(regions, false);
}

std::vector<Shader> find_fsha_struct_shaders(std::span<const uint8_t> file) {
    std::vector<Shader> out;
    for (size_t off = 0; off + 16 <= file.size(); off += 4) {
        if (be32(file, off) != 0x46534841 || file[off + 4] != 3 || file[off + 5] < 2 || file[off + 5] > 5 ||
            file[off + 8] != 0xfe || file[off + 9] != 0xff) continue;
        const uint32_t size = be32(file, off + 12);
        if (size < 0x40 || size > file.size() - off || size > (64u << 20) || size % 4) continue;
        const Region archive{0, {file.begin() + off, file.begin() + off + size}};
        auto stages = scan_structs(std::span<const Region>(&archive, 1), true);
        for (auto& s : stages) out.push_back(std::move(s));
        off += size - 4;
    }
    return out;
}

// FSHA 3.5 resources can store GX2 structs instead of PM4 display lists.
// Their program offsets are relative to the pointer word in the archive.
std::vector<Shader> find_resource_shaders(std::span<const uint8_t> file, bool tar) {
    std::vector<Shader> out;
    size_t budget = 1024u << 20;
    auto collect = [&](std::span<const uint8_t> bytes) {
        std::vector<uint8_t> storage;
        if (bytes.size() >= 128 && std::memcmp(bytes.data(), "ZCMP", 4) == 0) {
            if (be32(bytes, 4) != 0xffee3412 || be32(bytes, 8) != 0x01000000) return;
            const uint32_t size = bytes[16] | (uint32_t{bytes[17]} << 8) |
                                  (uint32_t{bytes[18]} << 16) | (uint32_t{bytes[19]} << 24);
            if (!size || size > (128u << 20) || size > budget) return;
            budget -= size;
            storage.resize(size);
            uLongf n = size;
            if (uncompress(storage.data(), &n, bytes.data() + 128, bytes.size() - 128) != Z_OK ||
                n != size) return;
            bytes = storage;
        }
        if (bytes.size() < 16) return;
        if (std::memcmp(bytes.data(), "FRES", 4) != 0) {
            auto stages = find_shaders(bytes);
            for (auto& s : stages) out.push_back(std::move(s));
            return;
        }
        for (size_t off = 0; off + 16 <= bytes.size(); off += 4) {
            if (be32(bytes, off) != 0x46534841 || bytes[off+4] != 3 || bytes[off+5] != 5 ||
                bytes[off+8] != 0xfe || bytes[off+9] != 0xff) continue;
            const uint32_t size = be32(bytes, off + 12);
            if (size < 0x40 || size > bytes.size() - off || size > (16u << 20) || size % 4) continue;
            Region archive{0, {bytes.begin() + off, bytes.begin() + off + size}};
            auto stages = scan_structs(std::span<const Region>(&archive, 1), true);
            for (auto& s : stages) out.push_back(std::move(s));
            off += size - 4;
        }
    };
    if (!tar) {
        collect(file);
        return out;
    }
    // A TBN is a sequence of tar members. Visit only regular members in
    // memory, never materialise paths or follow archive links.
    while (file.size() >= 512 && file[0] != 0) {
        const auto octal = [&](size_t pos, size_t width) {
            uint64_t value = 0;
            for (auto c : file.subspan(pos, width)) {
                if (c == ' ' || c == 0) continue;
                if (c < '0' || c > '7') return UINT64_MAX;
                value = value * 8 + (c - '0');
            }
            return value;
        };
        uint32_t sum = 0;
        for (size_t i = 0; i < 512; ++i) sum += i >= 148 && i < 156 ? 32 : file[i];
        const uint64_t size = octal(124, 12);
        if (octal(148, 8) != sum || size > file.size() - 512) break;
        if (file[156] == '0' || file[156] == 0) collect(file.subspan(512, size));
        const size_t step = 512 + ((size + 511) & ~size_t{511});
        if (step > file.size()) break;
        file = file.subspan(step);
    }
    return out;
}

}  // namespace nwii::runtime::gfd
