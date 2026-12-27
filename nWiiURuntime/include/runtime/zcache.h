#pragma once

// Compressed cache entries (nu/shadercache-zstd).
//
// Every shader cache entry file (tr/ st/ src/ msl/) may be stored as an NWZ1
// container: a 24-byte header + one zstd frame of the ORIGINAL entry file bytes
// (so the entry's own magic / key / checksum still validate after decoding).
//
//   u32 'NWZ1'  u32 container version (1)  u32 dict id (0 = none)  u32 reserved
//   u64 raw size                                   then the zstd frame (with
//                                                  its content checksum)
//
//   * Reads always accept both forms (plain entries of older caches are the
//     migration path: they stay readable and are rewritten by `nwiiu_cache_pack`
//     or when the translator stores them again).
//   * Writes compress only when NWIIU_SHADER_CACHE_ZSTD=1 (default off); the
//     level is NWIIU_SHADER_CACHE_ZSTD_LEVEL (default 3, 1..19).
//   * A damaged frame, a size that disagrees with the header, or a dictionary
//     id this cache dir does not hold decodes as "unreadable": the caller sees
//     a miss / corrupt entry and re-translates. Never wrong bytes.
//   * Optional trained dictionary: `<dir>/zdict.<id8hex>.bin` files and a
//     `<dir>/zdict.current` text file naming the id writes use. Entries record
//     the id they were written with; all dictionaries present stay readable.
//   * Entries are independent files, so each can be decoded on demand with no
//     index and no mmap (a hit costs one read + one zstd decode, a few 100 us).

#include <cstdint>
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace nwii::runtime::zcache {

inline constexpr uint32_t kMagic = 0x315A574Eu;  // "NWZ1"
inline constexpr size_t kHeader = 24;
inline constexpr uint64_t kMaxRaw = 1ull << 30;   // sanity cap on a declared size

bool is_packed(std::span<const uint8_t> bytes);   // starts with the NWZ1 magic

// Whether stores compress (env NWIIU_SHADER_CACHE_ZSTD=1) and at what level.
bool write_enabled();
int level_from_env();

class Codec {
public:
    // Loads the dictionaries of `dir` (if any). `dir` may not exist yet.
    explicit Codec(const std::filesystem::path& dir);
    ~Codec();
    Codec(const Codec&) = delete;
    Codec& operator=(const Codec&) = delete;

    // `raw` -> container. level <= 0: the env level. use_dict: the current dictionary.
    std::vector<uint8_t> pack(std::span<const uint8_t> raw, int level = 0, bool use_dict = true) const;
    enum class Status { ok, not_packed, damaged, missing_dict };
    // container -> original bytes. not_packed leaves `out` empty.
    Status unpack(std::span<const uint8_t> file, std::vector<uint8_t>& out) const;

    uint32_t current_dict_id() const { return current_id_; }
    size_t dict_count() const;
    // Trains a dictionary from `samples`, writes `<dir>/zdict.<id>.bin` (not yet
    // current), returns its id or 0 when training failed.
    static uint32_t train(const std::filesystem::path& dir,
                          const std::vector<std::vector<uint8_t>>& samples, size_t dict_size);
    static bool set_current(const std::filesystem::path& dir, uint32_t id);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    uint32_t current_id_ = 0;
};

// Shared codec of a cache dir (created on first use, never freed).
Codec& codec_for(const std::filesystem::path& dir);

// Entry file IO for a cache dir: read_entry decodes a packed file transparently
// (false = unreadable file, or a damaged / undecodable container); write_entry
// writes tmp + rename, compressed when write_enabled().
bool read_entry(const std::filesystem::path& cache_dir, const std::filesystem::path& file,
                std::vector<uint8_t>& out);
bool write_entry(const std::filesystem::path& cache_dir, const std::filesystem::path& file,
                 const std::vector<uint8_t>& raw);
// Atomic tmp + rename write of exact bytes (no compression).
bool write_atomic(const std::filesystem::path& file, const std::vector<uint8_t>& bytes);

struct PackStats {
    uint64_t files = 0, packed = 0, already = 0, failed = 0;
    uint64_t bytes_in = 0, bytes_out = 0;
};
// Rewrites every entry file under <dir>/{tr,st,src,msl} (plain or packed with
// another dictionary) as a packed entry at `level`, verifying the round trip
// before the replace. unpack=true restores plain files. Only touches names
// ending .nwtr .nwst .nwsrc .nwcm .nwmsl. Threads: 0 = hardware.
PackStats pack_tree(const std::filesystem::path& dir, int level, bool unpack, unsigned threads);
// Trains a dictionary from up to `max_files` sampled entries per subdir and
// makes it current. Returns the id (0 = failed). Existing entries are not
// rewritten: run pack_tree afterwards.
uint32_t train_tree(const std::filesystem::path& dir, size_t dict_size, size_t max_files);

}  // namespace nwii::runtime::zcache
