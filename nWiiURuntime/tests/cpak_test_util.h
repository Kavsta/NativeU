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

}  // namespace cpak_test
