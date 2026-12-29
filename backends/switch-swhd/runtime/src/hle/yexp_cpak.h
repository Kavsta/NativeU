// This Source Code Form is subject to the terms of the Mozilla Public License, v. 2.0. If a copy of the MPL was not
// distributed with this file, You can obtain one at https://mozilla.org/MPL/2.0/.
//
// (yoshi-exp) read-only content pack ("NXCPAK01", version 1): a title's content/ tree as one index (content.cpak)
// plus part files (content.cpak.000, .001, ...) holding the raw file bytes, so a Switch SD card holds a handful of
// files instead of thousands. Little endian:
//   header 64 B  magic, u32 version, files, dirs, parts, align, strtab_bytes, u64 total_bytes, u64 fnv1a64 of every
//                index byte after the header, rest 0
//   parts  16 B each: u64 size, u64 0
//   files  56 B each: u32 name_off, u16 name_len, u16 part, u64 offset, u64 size, u8 sha256[32]
//                (name relative to content/, '/' separated, true case)
//   dirs    8 B each: u32 name_off, u16 name_len, u16 0
//   string table
// Version 2 (zstd chunks) is not supported and is refused. No dependency on the runtime: tools/yexp_cpak_test.cpp.
// (pmcs-exp) open_wua(): the same lookups over a Wii U .wua (Exzap's ZArchive, zstd blocks of 64 KiB), the content/
// tree of its title folder(s); a later _v<n> folder (an update) wins over an earlier one. hle/yexp_wua.cpp, needs zstd.
#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace yexp {

class ContentPack {
public:
    using Log = std::function<void(const std::string&)>;
    struct Info {
        bool dir;
        uint64_t size;  // 0 for a directory
        uint32_t file;  // index for read() when not a directory
    };
    struct Entry {
        std::string name;  // last component, true case
        bool dir;
        uint64_t size;
    };

    // nullptr (and one log line) when the index is damaged, truncated, of another version or a part is missing or
    // has the wrong size. open_parts = false: index only (checks and lookups, no reads).
    static std::unique_ptr<ContentPack> open(const std::string& index_path, bool open_parts, const Log& log);
    // (pmcs-exp) a .wua archive instead of a pack; nullptr (and one log line) when it cannot be read
    static std::unique_ptr<ContentPack> open_wua(const std::string& wua_path, const Log& log);
    bool is_wua() const { return (bool)reader_; }
    ~ContentPack();

    // rel is relative to content/, '/' separated, no leading slash, any case; "" is the root
    bool stat(const std::string& rel, Info& out) const;
    // bytes read into dst from `offset` of the file (fewer at its end, 0 past it); -1 on a host read error.
    // Safe from any number of threads.
    int64_t read(uint32_t file, uint64_t offset, void* dst, uint64_t bytes);
    // the files and directories directly in `rel`, sorted by name; false when rel is not a directory
    bool list(const std::string& rel, std::vector<Entry>& out) const;
    uint64_t file_size(uint32_t file) const { return files_[file].size; }

    uint32_t version() const { return version_; }
    uint32_t files() const { return (uint32_t)files_.size(); }
    uint32_t dirs() const { return dir_count_; }
    uint32_t parts() const { return (uint32_t)parts_.size(); }
    uint32_t align() const { return align_; }
    uint64_t total_bytes() const { return total_; }

private:
    struct File {
        uint16_t part;
        uint64_t offset, size;
    };
    struct Part {
        uint64_t size = 0;
        int fd = -1;
        std::mutex m;  // seek + read on the held descriptor
    };
    ContentPack() = default;
    std::vector<File> files_;
    std::vector<std::unique_ptr<Part>> parts_;
    std::unordered_map<std::string, uint32_t> by_name_;              // lower-cased path -> files_
    std::unordered_map<std::string, std::vector<Entry>> children_;   // lower-cased dir path ("" root) -> entries
    uint32_t version_ = 0, dir_count_ = 0, align_ = 0;
    uint64_t total_ = 0;
    // (pmcs-exp) set by open_wua: reads `bytes` at `offset` of the archive's uncompressed stream (File::offset is in it)
    std::function<int64_t(uint64_t offset, void* dst, uint64_t bytes)> reader_;
};

}  // namespace yexp
