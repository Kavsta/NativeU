#include "runtime/gfac.h"

#include <array>
#include <cstring>

namespace nwii::runtime::gfac {

namespace {

uint32_t le32(std::span<const uint8_t> b, size_t at) {
    return static_cast<uint32_t>(b[at]) | (static_cast<uint32_t>(b[at + 1]) << 8) |
           (static_cast<uint32_t>(b[at + 2]) << 16) | (static_cast<uint32_t>(b[at + 3]) << 24);
}

constexpr size_t kHeaderSize = 0x2C;
constexpr size_t kGfcpHeaderSize = 0x14;
constexpr size_t kMaxStack = 4096;  // a valid pair table expands at most 255 levels deep

}  // namespace

bool is_gfac(std::span<const uint8_t> file) {
    return file.size() >= 4 && std::memcmp(file.data(), "GFAC", 4) == 0;
}

std::optional<std::vector<uint8_t>> bpe_decompress(std::span<const uint8_t> src, size_t out_size) {
    std::vector<uint8_t> out;
    out.reserve(out_size);
    size_t p = 0;
    std::array<uint8_t, 256> left{}, right{};
    std::array<uint8_t, kMaxStack> stack{};
    while (out.size() < out_size) {
        if (p >= src.size()) return std::nullopt;
        for (size_t i = 0; i < 256; ++i) left[i] = static_cast<uint8_t>(i);
        size_t count = src[p++];
        size_t c = 0;
        for (;;) {
            if (count > 127) {
                c += count - 127;
                count = 0;
            }
            if (c > 256) return std::nullopt;
            if (c == 256) break;
            for (size_t i = 0; i <= count; ++i, ++c) {
                if (c >= 256 || p >= src.size()) return std::nullopt;
                left[c] = src[p++];
                if (left[c] != c) {
                    if (p >= src.size()) return std::nullopt;
                    right[c] = src[p++];
                }
            }
            if (c == 256) break;
            if (p >= src.size()) return std::nullopt;
            count = src[p++];
        }
        if (src.size() - p < 2) return std::nullopt;
        size_t codes = (static_cast<size_t>(src[p]) << 8) | src[p + 1];
        p += 2;
        if (src.size() - p < codes) return std::nullopt;
        for (; codes != 0; --codes) {
            size_t sp = 0;
            stack[sp++] = src[p++];
            while (sp != 0) {
                const uint8_t x = stack[--sp];
                if (left[x] == x) {
                    if (out.size() >= out_size) return std::nullopt;  // more data than declared
                    out.push_back(x);
                } else {
                    if (sp + 2 > kMaxStack) return std::nullopt;  // cyclic pair table
                    stack[sp++] = right[x];
                    stack[sp++] = left[x];
                }
            }
        }
    }
    return out;
}

ParseResult parse(std::span<const uint8_t> file, size_t max_output) {
    ParseResult r;
    const auto fail = [&](std::string message) {
        r.archive.reset();
        r.error = std::move(message);
        return r;
    };
    if (file.size() < kHeaderSize) return fail("file too small for a GFAC header");
    if (!is_gfac(file)) return fail("bad magic (not a GFAC archive)");
    Archive a;
    a.version = le32(file, 0x04);
    if ((a.version >> 8) != 3) return fail("unsupported GFAC version " + std::to_string(a.version));
    const uint32_t flag = le32(file, 0x08);
    const uint32_t table = le32(file, 0x0C);
    a.data_offset = le32(file, 0x14);
    const uint32_t stored = le32(file, 0x18);
    if (flag > 1) return fail("unknown GFAC compression flag");
    if (a.data_offset > file.size() || stored > file.size() - a.data_offset) {
        return fail("data block outside the file");
    }
    if (table < kHeaderSize || table > a.data_offset || a.data_offset - table < 4) {
        return fail("file table outside the header area");
    }
    const uint32_t count = le32(file, table);
    if (count > (a.data_offset - table - 4) / 16) return fail("file table count too large");
    for (uint32_t i = 0; i < count; ++i) {
        const size_t e = table + 4 + size_t{16} * i;
        Member m;
        m.name_hash = le32(file, e);
        const uint32_t name_off = le32(file, e + 4) & 0x7FFFFFFFu;
        m.size = le32(file, e + 8);
        m.offset = le32(file, e + 12);
        if (name_off != 0 && name_off < a.data_offset) {
            size_t end = name_off;
            while (end < a.data_offset && file[end] != 0) ++end;
            m.name.assign(reinterpret_cast<const char*>(file.data()) + name_off, end - name_off);
        }
        a.members.push_back(std::move(m));
    }
    const auto block = file.subspan(a.data_offset, stored);
    a.compressed = flag == 1;
    if (!a.compressed) {
        a.data.assign(block.begin(), block.end());
    } else {
        if (block.size() < kGfcpHeaderSize || std::memcmp(block.data(), "GFCP", 4) != 0) {
            return fail("compressed data block is not GFCP");
        }
        a.method = le32(block, 0x08);
        const uint32_t out_size = le32(block, 0x0C);
        const uint32_t csize = le32(block, 0x10);
        if (out_size > max_output) return fail("decompressed size above the cap");
        if (csize > block.size() - kGfcpHeaderSize) return fail("GFCP stream truncated");
        if (a.method != 1) return fail("unsupported GFCP method " + std::to_string(a.method));
        auto d = bpe_decompress(block.subspan(kGfcpHeaderSize, csize), out_size);
        if (!d) return fail("GFCP byte pair stream damaged");
        a.data = std::move(*d);
    }
    r.archive = std::move(a);
    return r;
}

std::span<const uint8_t> member_bytes(const Archive& archive, const Member& member) {
    if (member.offset < archive.data_offset) return {};
    const size_t at = member.offset - archive.data_offset;
    if (at > archive.data.size() || member.size > archive.data.size() - at) return {};
    return std::span<const uint8_t>(archive.data).subspan(at, member.size);
}

}  // namespace nwii::runtime::gfac
