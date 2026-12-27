#pragma once
// nxcpak tests: a minimal content-pack writer (same layout as tools/nx_cpak.py, sha256 left zero: the runtime never
// checks it) so the reader and CafeFilesystem can be tested on synthetic trees.
#include "runtime/content_pack.h"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace cpak_test {
namespace fs = std::filesystem;

inline void put(std::string& out, const void* p, size_t n) { out.append(static_cast<const char*>(p), n); }
template <class T> inline void put_le(std::string& out, T v) { put(out, &v, sizeof v); }

// Packs every file below `content` into <index> + .000 …, a new part when the next file would pass `part_cap`.
// Returns the number of parts.
inline size_t pack(const fs::path& content, const fs::path& index, uint64_t part_cap = 4000000000ull,
                   uint32_t align = 4096) {
    std::vector<std::string> files, dirs;
    for (auto it = fs::recursive_directory_iterator(content); it != fs::recursive_directory_iterator(); ++it) {
        const auto rel = it->path().lexically_relative(content).generic_string();
        if (it->is_directory()) dirs.push_back(rel);
        else if (it->is_regular_file()) files.push_back(rel);
    }
    std::sort(files.begin(), files.end());
    std::sort(dirs.begin(), dirs.end());
    struct F { uint32_t off; uint16_t len; uint16_t part; uint64_t at; uint64_t size; };
    std::vector<F> fe;
    std::vector<uint64_t> part_sizes{0};
    std::string strtab;
    std::ofstream part_out;
    const auto open_part = [&](size_t n) {
        char suffix[8];
        std::snprintf(suffix, sizeof suffix, ".%03zu", n);
        part_out = std::ofstream(index.string() + suffix, std::ios::binary | std::ios::trunc);
    };
    open_part(0);
    uint64_t total = 0;
    for (const auto& name : files) {
        std::ifstream in(content / name, std::ios::binary);
        std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        uint64_t at = (part_sizes.back() + align - 1) / align * align;
        if (part_sizes.back() > 0 && at + bytes.size() > part_cap) {
            part_out.close();
            part_sizes.push_back(0);
            open_part(part_sizes.size() - 1);
            at = 0;
        }
        const std::string pad(size_t(at - part_sizes.back()), '\0');
        part_out.write(pad.data(), std::streamsize(pad.size()));
        part_out.write(bytes.data(), std::streamsize(bytes.size()));
        part_sizes.back() = at + bytes.size();
        fe.push_back({uint32_t(strtab.size()), uint16_t(name.size()), uint16_t(part_sizes.size() - 1), at, bytes.size()});
        strtab += name;
        total += bytes.size();
    }
    part_out.close();
    std::vector<std::pair<uint32_t, uint16_t>> de;
    for (const auto& d : dirs) {
        de.push_back({uint32_t(strtab.size()), uint16_t(d.size())});
        strtab += d;
    }
    std::string body;
    for (const auto s : part_sizes) { put_le<uint64_t>(body, s); put_le<uint64_t>(body, 0); }
    for (const auto& f : fe) {
        put_le(body, f.off); put_le(body, f.len); put_le(body, f.part); put_le(body, f.at); put_le(body, f.size);
        body.append(32, '\0');
    }
    for (const auto& [off, len] : de) { put_le(body, off); put_le(body, len); put_le<uint16_t>(body, 0); }
    body += strtab;
    std::string head;
    put(head, nwii::runtime::cpak::kMagic, 8);
    put_le<uint32_t>(head, 1);
    put_le<uint32_t>(head, uint32_t(fe.size()));
    put_le<uint32_t>(head, uint32_t(de.size()));
    put_le<uint32_t>(head, uint32_t(part_sizes.size()));
    put_le<uint32_t>(head, align);
    put_le<uint32_t>(head, uint32_t(strtab.size()));
    put_le<uint64_t>(head, total);
    put_le<uint64_t>(head, nwii::runtime::cpak::fnv1a64(body.data(), body.size()));
    head.resize(64, '\0');
    std::ofstream out(index, std::ios::binary | std::ios::trunc);
    out.write(head.data(), 64);
    out.write(body.data(), std::streamsize(body.size()));
    return part_sizes.size();
}


// relsize: version-2 (chunked zstd) writer, same walk as pack(). Files whose chunks do not shrink by 3 % in total stay
// raw (method 0); single chunks that do not shrink are stored raw inside a chunked file. `dict` (may be empty) is a zstd
// dictionary used for every chunk. Needs <zstd.h> included before this header (CPAK_TEST_ZSTD).
#ifdef ZSTD_VERSION_MAJOR
inline size_t pack_v2(const fs::path& content, const fs::path& index, uint32_t chunk, uint64_t part_cap = 4000000000ull,
                      uint32_t align = 4096, int level = 3, const std::string& dict = {}) {
    std::vector<std::string> files, dirs;
    for (auto it = fs::recursive_directory_iterator(content); it != fs::recursive_directory_iterator(); ++it) {
        const auto rel = it->path().lexically_relative(content).generic_string();
        if (it->is_directory()) dirs.push_back(rel);
        else if (it->is_regular_file()) files.push_back(rel);
    }
    std::sort(files.begin(), files.end());
    std::sort(dirs.begin(), dirs.end());
    struct F { uint32_t off; uint16_t len; uint16_t part; uint64_t at; uint64_t size; uint64_t stored; uint32_t first; uint32_t method; };
    std::vector<F> fe;
    std::vector<uint64_t> part_sizes{0};
    std::vector<uint32_t> table;
    std::string strtab;
    std::ofstream part_out;
    const auto open_part = [&](size_t n) {
        char suffix[8];
        std::snprintf(suffix, sizeof suffix, ".%03zu", n);
        part_out = std::ofstream(index.string() + suffix, std::ios::binary | std::ios::trunc);
    };
    open_part(0);
    ZSTD_CCtx* cc = ZSTD_createCCtx();
    ZSTD_CCtx_setParameter(cc, ZSTD_c_compressionLevel, level);
    ZSTD_CCtx_setParameter(cc, ZSTD_c_checksumFlag, 1);
    if (!dict.empty()) ZSTD_CCtx_loadDictionary(cc, dict.data(), dict.size());
    uint64_t total = 0;
    for (const auto& name : files) {
        std::ifstream in(content / name, std::ios::binary);
        const std::string bytes{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
        std::string stored;
        std::vector<uint32_t> lens;
        for (size_t at = 0; at < bytes.size(); at += chunk) {
            const size_t n = std::min<size_t>(chunk, bytes.size() - at);
            std::string z(ZSTD_compressBound(n), '\0');
            const size_t got = ZSTD_compress2(cc, z.data(), z.size(), bytes.data() + at, n);
            if (!ZSTD_isError(got) && got * 100 <= n * 97) {
                stored.append(z.data(), got);
                lens.push_back(uint32_t(got));
            } else {
                stored.append(bytes.data() + at, n);
                lens.push_back(uint32_t(n) | nwii::runtime::cpak::kChunkRawBit);
            }
        }
        const bool chunked = !bytes.empty() && stored.size() * 100 <= bytes.size() * 97;
        const std::string& body = chunked ? stored : bytes;
        uint64_t at = (part_sizes.back() + align - 1) / align * align;
        if (part_sizes.back() > 0 && at + body.size() > part_cap) {
            part_out.close();
            part_sizes.push_back(0);
            open_part(part_sizes.size() - 1);
            at = 0;
        }
        const std::string pad(size_t(at - part_sizes.back()), '\0');
        part_out.write(pad.data(), std::streamsize(pad.size()));
        part_out.write(body.data(), std::streamsize(body.size()));
        part_sizes.back() = at + body.size();
        fe.push_back({uint32_t(strtab.size()), uint16_t(name.size()), uint16_t(part_sizes.size() - 1), at, bytes.size(),
                      body.size(), chunked ? uint32_t(table.size()) : 0u, chunked ? 1u : 0u});
        if (chunked) table.insert(table.end(), lens.begin(), lens.end());
        strtab += name;
        total += bytes.size();
    }
    ZSTD_freeCCtx(cc);
    part_out.close();
    std::vector<std::pair<uint32_t, uint16_t>> de;
    for (const auto& d : dirs) {
        de.push_back({uint32_t(strtab.size()), uint16_t(d.size())});
        strtab += d;
    }
    std::string body;
    for (const auto s : part_sizes) { put_le<uint64_t>(body, s); put_le<uint64_t>(body, 0); }
    for (const auto& f : fe) {
        put_le(body, f.off); put_le(body, f.len); put_le(body, f.part); put_le(body, f.at); put_le(body, f.size);
        body.append(32, '\0');
        put_le(body, f.stored); put_le(body, f.first); put_le(body, f.method);
    }
    for (const auto& [off, len] : de) { put_le(body, off); put_le(body, len); put_le<uint16_t>(body, 0); }
    body += strtab;
    for (const auto w : table) put_le(body, w);
    body += dict;
    std::string head;
    put(head, nwii::runtime::cpak::kMagic, 8);
    put_le<uint32_t>(head, 2);
    put_le<uint32_t>(head, uint32_t(fe.size()));
    put_le<uint32_t>(head, uint32_t(de.size()));
    put_le<uint32_t>(head, uint32_t(part_sizes.size()));
    put_le<uint32_t>(head, align);
    put_le<uint32_t>(head, uint32_t(strtab.size()));
    put_le<uint64_t>(head, total);
    put_le<uint64_t>(head, nwii::runtime::cpak::fnv1a64(body.data(), body.size()));
    put_le<uint32_t>(head, chunk);
    put_le<uint32_t>(head, uint32_t(table.size()));
    put_le<uint32_t>(head, uint32_t(dict.size()));
    head.resize(64, '\0');
    std::ofstream out(index, std::ios::binary | std::ios::trunc);
    out.write(head.data(), 64);
    out.write(body.data(), std::streamsize(body.size()));
    return part_sizes.size();
}
#endif

}  // namespace cpak_test
