#pragma once

// nxcpak (2026-12-23): read-only content pack. A title's content/ tree packed into a few big part files plus one
// small index, so a FAT32 Switch SD card holds a handful of files instead of thousands (each SD open/stat/dir scan is a
// FAT walk, ~16 ms per FSOpenFile on hw7; copying 8,000 small files takes 30+ min). Generic, no game content.
//
// Files on disk (next to code/ and meta/ in the title root):
//   content.cpak        index (below)
//   content.cpak.000    part 0: raw file bytes, each file at an `align` boundary, never split across parts
//   content.cpak.001 …  every part < 4 GiB (FAT32 limit)
// Index (little endian):
//   header 64 B  "NXCPAK01", u32 version(1), u32 files, u32 dirs, u32 parts, u32 align, u32 strtab_bytes,
//                u64 total_bytes (sum of file sizes), u64 fnv1a64 of every index byte after the header, rest 0
//   parts  parts * 16 B   u64 part size, u64 0
//   files  files * 56 B   u32 name_off, u16 name_len, u16 part, u64 offset, u64 size, u8 sha256[32]
//                         sorted by name (bytewise); name = path relative to content/, '/' separated, true case
//   dirs   dirs * 8 B     u32 name_off, u16 name_len, u16 0 (every directory below content/, empty ones too)
//   strtab
// The runtime opens the index and every part once at boot and keeps the handles; lookups are case-insensitive (Wii U
// FS semantics, like the loose path's listing fallback) and run from RAM; reads are seek+read on the held handle.
// Writer: tools/nx_cpak.py (host). This header is not included by machine.h (no shard rebuild).

#include <array>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <optional>
#include <streambuf>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nwii::runtime::cpak {

inline constexpr char kMagic[8] = {'N', 'X', 'C', 'P', 'A', 'K', '0', '1'};
inline constexpr uint32_t kVersion = 1;
inline constexpr size_t kHeaderBytes = 64;
inline constexpr size_t kPartBytes = 16;
inline constexpr size_t kFileBytes = 56;
inline constexpr size_t kDirBytes = 8;
inline constexpr uint32_t kNoFile = 0xFFFFFFFFu;

uint64_t fnv1a64(const void* data, size_t len, uint64_t h = 0xcbf29ce484222325ull);
// "a/./B//c.bin" -> "a/b/c.bin" (ASCII lower case, empty and "." components dropped). ".." is left in place; callers
// reject it before (CafeFilesystem::invalid_relative).
std::string fold(std::string_view relative);

struct FileEntry {
    std::string name;  // true-case relative path
    uint16_t part = 0;
    uint64_t offset = 0;
    uint64_t size = 0;
    std::array<uint8_t, 32> sha256{};
};

struct Child {
    std::string name;  // true-case leaf name
    bool is_dir = false;
    uint64_t size = 0;
};

struct Node {
    bool is_dir = false;
    uint64_t size = 0;
    uint32_t file = kNoFile;  // index into files() for a file
};

enum class Miss { NotFound, NotDir };

class Pack {
public:
    // index = ".../content.cpak"; parts are index + ".000", ".001", …  nullptr + *error on a missing/short/damaged
    // index or part (a part whose size differs from the index = an interrupted copy).
    static std::unique_ptr<Pack> open(const std::filesystem::path& index, std::string* error);
    ~Pack();
    Pack(const Pack&) = delete;
    Pack& operator=(const Pack&) = delete;

    const std::filesystem::path& index_path() const { return index_; }
    const std::vector<FileEntry>& files() const { return files_; }
    size_t dir_count() const { return dir_children_.size() - 1; }  // without content/ itself
    size_t part_count() const { return parts_.size(); }
    uint64_t total_bytes() const { return total_; }

    // relative to content/ ("" = content/ itself, a directory). canonical gets the true-case path.
    std::optional<Node> find(std::string_view relative, std::string* canonical = nullptr) const;
    // Why a find failed: NotDir when a leading component is a file (the host FS says ENOTDIR there).
    Miss miss_reason(std::string_view relative) const;
    // Children of a directory, sorted by name (bytewise); nullptr when not a directory.
    const std::vector<Child>* list(std::string_view relative) const;

    // Bytes [offset, offset+len) of a file, clamped to its end. Returns the count read (short only at EOF or on an
    // I/O error, which also bumps stats().errors).
    size_t read(uint32_t file, uint64_t offset, void* dst, size_t len) const;
    // Seekable read-only buffer over one file (64 KiB window; large reads go straight into the caller's buffer).
    std::unique_ptr<std::streambuf> open_stream(uint32_t file) const;

    struct Stats {
        uint64_t lookups = 0, reads = 0, bytes = 0, errors = 0;
    };
    Stats stats() const;

private:
    Pack() = default;
    struct Part {
        int fd = -1;
        uint64_t size = 0;
    };
    std::filesystem::path index_;
    std::vector<Part> parts_;
    std::vector<FileEntry> files_;
    uint64_t total_ = 0;
    // folded path -> node; folded dir path -> children
    std::unordered_map<std::string, Node> nodes_;
    std::unordered_map<std::string, std::vector<Child>> dir_children_;
    mutable std::mutex mu_;
    mutable Stats stats_;
};

// ---- process-wide registry: CafeFilesystem keys its pack by its content root (no header change in cafe_filesystem.h).
// attach(): NWIIU_FS_CPAK=0 -> none; =<file> -> that index; unset/1 -> <title_root>/content.cpak when it exists (one stat).
// Replaces whatever was registered for the root (nullptr = loose content). Throws nothing; logs one line to stderr.
std::shared_ptr<Pack> attach(const std::string& content_root, const std::filesystem::path& title_root);
// The pack for this content root, or nullptr (loose files).
Pack* for_root(const std::string& content_root);
// Tests.
void set_for_root(const std::string& content_root, std::shared_ptr<Pack> pack);

}  // namespace nwii::runtime::cpak
