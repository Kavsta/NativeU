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
//
// relsize (2026-12-26):
//  - identical blobs are stored once: several index entries may share one off/stored_len (any reader accepts that).
//  - method 2 = one zstd frame compressed with a pack dictionary. The index entry's pad byte is the dictionary id
//    (1..255); the dictionary is the entry "meta/zdict/<id>" (raw content, itself method 0 or 1), loaded on the first
//    lookup that needs it and kept (its raw size is RAM). Shader cache entries are near-copies of each other, so a
//    shared dictionary cuts them 2-3x further while every entry still decodes on its own (lazy, on lookup).
//    A pack with method-2 entries has header version 2: readers without this code refuse it (default pack / loose).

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
inline constexpr uint32_t kVersionDict = 2;
inline constexpr const char* kDictPrefix = "meta/zdict/";
inline constexpr size_t kHeaderBytes = 64;
inline constexpr size_t kIndexEntryBytes = 32;
enum Method : uint8_t { kRaw = 0, kZstd = 1, kZstdDict = 2 };

uint64_t xxh64(const void* data, size_t len, uint64_t seed = 0);

struct Entry {
    uint32_t key_off = 0;
    uint16_t key_len = 0;
    uint8_t method = 0;
    uint8_t dict = 0;  // method 2: dictionary id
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
    // sopack: the entry's stored bytes as they sit in the file (zstd frame or raw), for verbatim re-packing.
    bool read_stored(const Entry& e, std::vector<uint8_t>& out) const;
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
        // relsize: decodes with a pack dictionary, dictionaries loaded and their raw bytes (RAM held)
        uint64_t dict_decodes = 0, dicts_loaded = 0, dict_bytes = 0;
    };
    uint32_t version() const { return version_; }
    Stats stats() const;
    void note_miss() const;

private:
    Reader() = default;
    bool read_at(uint64_t off, void* dst, size_t len) const;
    struct Dicts;                      // relsize: lazily loaded dictionaries (nxpak.cpp)
    void* dict_for(uint8_t id) const;  // ZSTD_DDict* or nullptr
    uint32_t version_ = kVersion;
    std::shared_ptr<Dicts> dicts_;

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
// Added by pack_dirs when the pack holds DKSH: decimal text, the largest per-warp scratch request of any of them.
inline constexpr const char* kScratchKey = "meta/dksh_scratch";
// That value; 0 when the pack has no such entry (older pack).
uint32_t pack_scratch(const Reader& r);
// nxpredgate: every file named pred_table.tsv under the packed dirs (nx_dksh_build --pred-table) is merged into this
// one entry (lines sorted, each once) instead of being packed under its own name. Read by NWIIU_NX_PRED_CENSUS.
inline constexpr const char* kPredTableKey = "meta/pred_table";
inline constexpr const char* kPredTableFile = "pred_table.tsv";
// Same merge for the predicate variant list (nx_dksh_build --pred-variants).
inline constexpr const char* kPredVariantsKey = "meta/pred_variants";
inline constexpr const char* kPredVariantsFile = "pred_variants.tsv";
// Whole entry as text; empty when absent or unreadable.
std::string pack_text(const Reader& r, const char* key);
// nxhwalpha: pack_dirs folds every file named alpha_hw.tsv (nx_dksh_build --alpha-hw) into this one entry: the
// fragment DKSH whose alpha-test block was removed, with the byte offset of `at` (nx/hw_alpha.h Table).
inline constexpr const char* kAlphaHwKey = "meta/alpha_hw";
inline constexpr const char* kAlphaHwFile = "alpha_hw.tsv";
// The record's text; empty when the pack has none.
std::string pack_alpha_hw(const Reader& r);
// NWIIU_NX_HW_ALPHA = 1 | verify.
bool hw_alpha_word_on(const char* v);
// Opens `file`; a pack with meta/alpha_hw while the word is off is refused (its shaders test no alpha) and
// `fallback` (the default shaders.nxpak) is opened instead, unless it carries the record too. note = why (empty when
// nothing was refused). init_for uses it with NWIIU_NX_HW_ALPHA.
std::unique_ptr<Reader> open_checked(const std::filesystem::path& file, const std::filesystem::path& fallback,
                                     const char* hw_alpha_word, std::string* note);
// The refusal note of init_for (empty = none).
std::string init_note();
// nxrswview: `nx_dksh_build --rsw-fold` writes this file next to its DKSH; pack_dirs does not pack it and records
// meta/rsw_fold instead (the pack's pixel shaders have no uniform component map: runtime/rsw_view.h).
inline constexpr const char* kRswFoldMarker = "rsw_fold.marker";
inline constexpr const char* kRswFoldKey = "meta/rsw_fold";
bool pack_rsw_fold(const Reader& r);

struct PackOptions {
    bool zstd = true;           // default zstd per entry (USER 2026-12-22); raw (method 0) stays readable
    int level = 19;
    uint32_t align = 256;       // raw blob offsets; 4096 optional
    uint32_t min_gain_pct = 3;  // zstd entries that do not shrink by this much stay raw
    // relsize
    bool dedupe = true;         // identical stored blobs are written once
    struct Dict {
        std::string prefix, suffix;   // keys starting with prefix and ending with suffix use this dictionary
        std::vector<uint8_t> bytes;   // raw content (or a trained zstd dictionary)
    };
    std::vector<Dict> dicts;    // ids 1..n in this order (at most 255); written as meta/zdict/<id>
    uint32_t dict_gain_pct = 2; // an entry keeps its plain form unless the dictionary form is this much smaller
    bool recode_layers = false; // layer entries matching a dictionary are decoded and re-encoded (else copied verbatim)
};
struct PackResult {
    bool ok = false;
    std::string error;
    uint64_t files = 0, raw_bytes = 0, file_bytes = 0, zstd_entries = 0, pad_bytes = 0;
    uint64_t dict_entries = 0, dict_bytes = 0, dedup_entries = 0, dedup_bytes = 0;
};
// dirs are relative to `base`; every regular file below them becomes an entry keyed "<dir>/<rel>".
PackResult pack_dirs(const std::filesystem::path& base, const std::vector<std::string>& dirs,
                     const std::filesystem::path& out, const PackOptions& opt);
// sopack: layered pack. Every entry of each `layers` pack (later layers replace earlier ones; `renames` rewrite a
// key prefix, e.g. {"dksh_fc/", "dksh_cg/"}) is copied verbatim (stored bytes, method, hash: no decode, no
// recompression), then the files of `dirs` (relative to `base`, as pack_dirs) replace / add entries. The meta
// entries are merged, not copied: meta/dksh_scratch = max(layer values, new DKSH), meta/pred_table,
// meta/pred_variants = union of lines, meta/alpha_hw = concatenation (layer order, then dirs), meta/rsw_fold when any
// source has it. A pack without layers is exactly pack_dirs. Lets a big pack grow without unpacking it to disk.
// relsize: a layer's method-2 entries are decoded and stored again under the output's own options (their dictionary
// belongs to the layer pack); the layer's meta/zdict/ entries are never copied.
struct Layer {
    std::filesystem::path pack;
    std::vector<std::pair<std::string, std::string>> renames;
    std::vector<std::string> drops;  // keys with these prefixes (before renaming) are not taken from this layer
};
PackResult pack_layers(const std::vector<Layer>& layers, const std::filesystem::path& base,
                       const std::vector<std::string>& dirs, const std::filesystem::path& out,
                       const PackOptions& opt);
// Decode every entry and compare its hash (and length). Returns the number of bad entries (-1 = cannot open).
int64_t verify_pack(const std::filesystem::path& file, std::string* first_error = nullptr);
// Write every entry to dest/<key>. Returns the number of files written (-1 = cannot open).
int64_t unpack_to(const std::filesystem::path& file, const std::filesystem::path& dest);

}  // namespace nwii::runtime::nxpak
