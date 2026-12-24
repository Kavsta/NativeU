#pragma once

// .nxpak: one read-only file holding a shipped shader set (deko3d DKSH + translated shader cache entries) so a
// Switch SD card gets ONE big file instead of thousands of small ones (USER 2026-12-22: small-file copies over
// MTP/USB take 30+ min).
//
// Layout (little endian):
//   header   64 B   magic "NXPAK001", u32 version(1), u32 count, u64 index_off(=64), u64 blobs_off,
//                   u64 file_size, u32 strtab_bytes, u32 align, rest reserved
//   index    count * 32 B, sorted by key bytes (memcmp order):
//                   u32 key_off (into strtab) | u16 key_len | u8 method | u8 pad |
//                   u64 off | u32 stored_len | u32 raw_len | u64 xxh64(raw)
//   strtab   key strings (relative path from the pack's folder, '/' separated, no NUL)
//   blobs    each at an `align` boundary. method 0 = raw bytes (random access, readable by range straight into the
//            destination buffer), method 1 = one zstd frame of the raw bytes.
// The reader loads header + index + strtab with one read and keeps them in memory; a lookup is a binary search.

#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime::nxpak {

inline constexpr char kMagic[8] = {'N', 'X', 'P', 'A', 'K', '0', '0', '1'};
inline constexpr uint32_t kVersion = 1;
inline constexpr size_t kHeaderBytes = 64;
inline constexpr size_t kIndexEntryBytes = 32;
enum Method : uint8_t { kRaw = 0, kZstd = 1 };

uint64_t xxh64(const void* data, size_t len, uint64_t seed = 0);

struct Entry {
    uint32_t key_off = 0;
    uint16_t key_len = 0;
    uint8_t method = 0;
    uint64_t off = 0;
    uint32_t stored_len = 0;
    uint32_t raw_len = 0;
    uint64_t hash = 0;
};

class Reader {
public:
    // nullptr when the file is missing / not a pack / damaged (a short or inconsistent index).
    static std::unique_ptr<Reader> open(const std::filesystem::path& file);
    ~Reader();
    Reader(const Reader&) = delete;
    Reader& operator=(const Reader&) = delete;

    size_t count() const { return entries_.size(); }
    uint64_t file_size() const { return file_size_; }
    std::string key_of(size_t i) const;
    const Entry& entry(size_t i) const { return entries_[i]; }

    const Entry* find(std::string_view key) const;  // binary search
    // Whole entry decoded into dst (dst_cap >= raw_len). false on a short read / damaged frame.
    bool read(const Entry& e, uint8_t* dst, size_t dst_cap, bool check_hash = false) const;
    bool read(const Entry& e, std::vector<uint8_t>& out, bool check_hash = false) const;
    // Bytes [off, off+len) of the raw content. Raw entries: one seek + read straight into dst (no copy, no decode).
    // zstd entries: decodes the whole entry into a temporary first.
    bool read_range(const Entry& e, uint64_t off, size_t len, uint8_t* dst) const;
    // True when read_range is a plain read (method 0).
    static bool is_raw(const Entry& e) { return e.method == kRaw; }

    // Path helpers: the pack covers files under `root()` (the folder that holds the pack file).
    const std::filesystem::path& root() const { return root_; }
    // key for `p` when p is under root(), else empty.
    std::string key_for(const std::filesystem::path& p) const;

    struct Stats {
        uint64_t hits = 0, misses = 0, bytes = 0;
        // nxprewarm: raw pack reads (read_at calls), their wall time, the slowest one, time spent waiting for the reader lock
        uint64_t reads = 0, read_us = 0, read_max_us = 0, wait_us = 0;
    };
    Stats stats() const;
    void note_miss() const;

private:
    Reader() = default;
    bool read_at(uint64_t off, void* dst, size_t len) const;

    std::filesystem::path root_;
    FILE* f_ = nullptr;
    int fd_ = -1;  // NWIIU_NX_PAK_FDREAD=1 (default off): reads go lseek+read on the descriptor, one request each, not through stdio's small buffer
    uint64_t file_size_ = 0;
    std::vector<Entry> entries_;
    std::string strtab_;
    mutable std::mutex mu_;
    mutable Stats stats_;
};

// ------------------------------------------------------------------ process-wide pack (the runtime's lookup path)
// init_for(dir): looks for <dirname(dir)>/shaders.nxpak (env NWIIU_NX_PAK=<file> overrides, =0 disables). First call
// decides; later calls are no-ops. Returns the pack or nullptr.
const Reader* init_for(const std::filesystem::path& any_dir_in_pack_root);
const Reader* global();
// NWIIU_NX_PAK_FDREAD value test aid: true when the word asks for descriptor reads.
bool fd_read_requested(const char* env_value);
// Test hook: install/replace/clear the global pack.
void set_global_for_test(std::unique_ptr<Reader> r);
// Whether the pack holds this file path (a path under its root).
bool has_path(const std::filesystem::path& p);
// Reads the file's bytes from the pack. false when absent from the pack (caller falls back to the loose file).
bool read_path(const std::filesystem::path& p, std::vector<uint8_t>& out);

// ------------------------------------------------------------------ writer (host tool)
struct PackOptions {
    bool zstd = true;           // default zstd per entry (USER 2026-12-22); raw (method 0) stays readable
    int level = 19;
    uint32_t align = 256;       // raw blob offsets; 4096 optional
    uint32_t min_gain_pct = 3;  // zstd entries that do not shrink by this much stay raw
};
struct PackResult {
    bool ok = false;
    std::string error;
    uint64_t files = 0, raw_bytes = 0, file_bytes = 0, zstd_entries = 0, pad_bytes = 0;
};
// dirs are relative to `base`; every regular file below them becomes an entry keyed "<dir>/<rel>".
PackResult pack_dirs(const std::filesystem::path& base, const std::vector<std::string>& dirs,
                     const std::filesystem::path& out, const PackOptions& opt);
// Decode every entry and compare its hash (and length). Returns the number of bad entries (-1 = cannot open).
int64_t verify_pack(const std::filesystem::path& file, std::string* first_error = nullptr);
// Write every entry to dest/<key>. Returns the number of files written (-1 = cannot open).
int64_t unpack_to(const std::filesystem::path& file, const std::filesystem::path& dest);

}  // namespace nwii::runtime::nxpak
