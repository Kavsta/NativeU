#pragma once

#include "runtime/state_archive.h"

#include "runtime/cafe_locale.h"
#include "runtime/dir_listing_cache.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/save_journal.h"
#include "runtime/wua_vfs.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace nwii::runtime {
class CafeRuntime;

class CafeFilesystem {
public:
    CafeFilesystem(ExecutionImage& image, std::filesystem::path title_root,
                   std::optional<std::filesystem::path> save_root);
    CafeFilesystem(const CafeFilesystem&) = delete;
    CafeFilesystem& operator=(const CafeFilesystem&) = delete;
    CafeFilesystem(CafeFilesystem&&) = delete;
    CafeFilesystem& operator=(CafeFilesystem&&) = delete;

    void register_handlers(CafeRuntime& runtime);

    // tphd-render NWIIU_FS_EARLY_INIT=1 (default off; on in NWIIU_PROFILE=tphd):
    // the filesystem counts as initialised before FSInit, like Cemu
    // (coreinit_FS.cpp sFSInitialized = true: "some games rely on FSInit being
    // called before main()? Twilight Princess for example reads files before it
    // calls FSInit"). Off, FSAddClient / FSInitCmdBlock / commands before FSInit
    // fail (FATAL / FS_ERROR_NOT_INIT), so Twilight Princess HD never loaded
    // InputMap_game.binput (its controller mapping) and los.bin.
    static bool early_init_enabled(const char* value) {
        return value != nullptr && value[0] != '\0' && value[0] != '0';
    }
    bool initialized() const { return fs_initialized_; }

    // tphd-hle: FS*Async completion. The async entry points run the matching
    // synchronous command at once (the content is local) and then post the
    // FSAsyncResult message to the caller's ioMsgQueue through this hook
    // (Machine wires it to the coreinit message queue; false = queue full).
    using AsyncPost = std::function<bool(uint32_t queue, uint32_t message,
                                         uint32_t pc)>;
    void set_async_post(AsyncPost post) { async_post_ = std::move(post); }
    // FS*Async with a callback and no ioMsgQueue: the callback runs as a guest
    // callback(client, block, status, context) (Cemu coreinit_FS.cpp).
    using AsyncCallback = std::function<void(uint32_t function, uint32_t client,
                                             uint32_t block, uint32_t status,
                                             uint32_t context)>;
    void set_async_callback(AsyncCallback callback) {
        async_callback_ = std::move(callback);
    }
    // Guest layout of the FSAsyncResult kept inside the caller's FSCmdBlock.
    static constexpr uint32_t kAsyncResultOffset = 0x900;
    static constexpr uint32_t kAsyncResultSize = 0x30;
    static constexpr uint32_t kAsyncMessageType = 8;

    std::optional<std::filesystem::path>
    resolve_content_path(std::string_view guest_path) const noexcept;

    // nxload: path-resolution cost counters (tests + FRAME-COST style logs).
    // probes = std::filesystem metadata calls made while resolving/opening.
    struct ResolveStats {
        uint64_t probes{};
        uint64_t fast{};        // resolved without weakly_canonical
        uint64_t slow{};        // symlink / missing component: full check
        uint64_t cache_hits{};  // content resolve served from the cache
        uint64_t stat_hits{};   // FSGetStat(File) served from the cache
        uint64_t dir_listings{};   // content directories read for a case-insensitive lookup
        uint64_t dir_hits{};       // case-insensitive lookups served from the listing cache
        uint64_t snapshot_hits{};  // guest FSOpenDir of content served from the snapshot cache
    };
    const ResolveStats& resolve_stats() const { return stats_; }
    // Content is read-only at run time; call this if something changes the
    // content tree under a live filesystem (tests, mod tools).
    void invalidate_content_cache() {
        resolve_cache_.clear();
        stat_cache_.clear();
        content_dirs_.clear();
        content_snapshots_.clear();
    }

    CafeLocale locale() const { return locale_; }

    // True when the title root is a .wua archive served in place.
    bool wua_backed() const { return static_cast<bool>(wua_); }

    // The save root the launch was given (--save-root), canonical; nullopt without one.
    const std::optional<std::filesystem::path>& save_root() const { return save_root_; }
    // The title folder's content/ directory (its parent holds code/ and meta/ for a folder title).
    const std::filesystem::path& content_root() const { return content_root_; }
    // nustate (savestate.h): clients, handles, open files (re-opened on load
    // by root-relative path: a state moves between machines), directories.
    void state_io(state::Archive& ar);

private:
    struct OpenMode {
        bool read{};
        bool write{};
        bool truncate{};
        bool append{};
        bool create{};
    };

    struct File {
        uint32_t client{};
        std::filesystem::path path;
        std::fstream stream;
        // .wua file: reads go through this buffer (set as the stream's rdbuf
        // after the File is stored; a moved fstream keeps its own buffer).
        std::unique_ptr<std::streambuf> wua_buf;
        std::vector<uint8_t> decoded_contents;
        uint64_t position{};
        bool read{};
        bool write{};
        bool append{};
        bool namespace_writable{};
        bool system_language{};
        std::string save_quota;
        // pmnx3 NWIIU_MOVIE_SKIP: the shortened moov (+ free padding) the guest sees from movie_tail_off to the end.
        std::vector<uint8_t> movie_tail;
        uint64_t movie_tail_off{};
        bool movie_tail_tried{};
    };

    struct DirectoryEntry {
        std::string name;
        uint32_t flags{};
        uint32_t mode{};
        uint32_t size{};
        NWII_STATE_FIELDS(name, flags, mode, size)
    };

    struct Directory {
        uint32_t client{};
        std::vector<DirectoryEntry> entries;
        size_t position{};
        std::string save_quota;
        NWII_STATE_FIELDS(client, entries, position, save_quota)
    };

    struct ResolvedPath {
        std::filesystem::path path;
        bool writable{};
        bool regular{};  // lstat of the final component said: plain file, no link
    };

    static bool contains(const std::filesystem::path& root,
                         const std::filesystem::path& candidate);
    static bool invalid_relative(std::string_view path);
    static std::optional<OpenMode> parse_mode(std::string_view mode);
    static int32_t error_from_code(const std::error_code& error);
    static std::filesystem::path canonical_root(
        const std::filesystem::path& path) noexcept;

    std::optional<std::filesystem::path> resolve_under(
        const std::filesystem::path& root, std::string_view relative,
        bool allow_missing, int32_t& detail,
        bool* regular = nullptr) const noexcept;
    std::optional<ResolvedPath> resolve_content(
        std::string_view guest_path, bool allow_missing,
        int32_t& detail, uint32_t client = 0) const noexcept;
    std::optional<ResolvedPath> resolve_save(uint8_t slot,
                                             std::string_view guest_path,
                                             bool allow_missing,
                                             int32_t& detail) const noexcept;
    std::optional<std::filesystem::path> save_slot(uint8_t slot,
                                                   int32_t& detail) const;
    static std::string save_quota_name(uint8_t slot);
    bool has_open_save_handles(std::string_view quota) const;

    std::optional<std::string> guest_string(uint32_t address,
                                            uint32_t limit,
                                            uint32_t pc) const;
    void write_stat(uint32_t address, const std::filesystem::path& path,
                    bool writable, uint32_t pc);
    void write_stat(uint32_t address, const DirectoryEntry& entry,
                    uint32_t pc);
    void write_directory_entry(uint32_t address,
                               const DirectoryEntry& entry, uint32_t pc);
    // .wua helpers: the content root of an archive is a virtual path
    // "<file>.wua/<layer>/content"; nothing exists on disk there.
    std::optional<std::string> wua_relative(
        const std::filesystem::path& path) const;
    std::optional<ResolvedPath> resolve_wua(std::string_view relative,
                                            int32_t& detail) const;
    std::optional<std::vector<DirectoryEntry>> snapshot_directory(
        const std::filesystem::path& path, bool writable,
        int32_t& detail) const;
    std::optional<std::vector<DirectoryEntry>> snapshot_directory_uncached(
        const std::filesystem::path& path, bool writable,
        int32_t& detail) const;

    int32_t finish(uint32_t client, int32_t detail, uint32_t error_mask);
    int32_t success(uint32_t client, int32_t result = 0);
    std::optional<int32_t> command_failure(uint32_t client, uint32_t command,
                                           uint32_t error_mask);
    int32_t open_file(uint32_t client, uint32_t command,
                      std::string_view guest_path, std::string_view mode,
                      uint32_t output_handle, uint32_t error_mask,
                      bool save, uint8_t slot, uint32_t pc);
    int32_t open_directory(uint32_t client, uint32_t command,
                           std::string_view guest_path,
                           uint32_t output_handle, uint32_t error_mask,
                           bool save, uint8_t slot, uint32_t pc);
    void close_client_handles(uint32_t client);
    uint32_t allocate_handle();
    int32_t flush_save_quota(uint32_t client, uint8_t slot,
                             uint32_t error_mask);
    struct Completion {
        uint32_t callback, context, queue, record;
    };
    Completion prepare_async(CPUContext& cpu, uint32_t block, uint32_t async_data);
    int32_t complete_async(CPUContext& cpu, uint32_t client, uint32_t block,
                           Completion dispatch, int32_t result);

    ExecutionImage& image_;
    GuestMemory& memory_;
    std::filesystem::path content_root_;
    std::shared_ptr<wua::Archive> wua_;
    CafeLocale locale_;
    uint64_t title_id_{};
    std::optional<std::filesystem::path> save_root_;
    std::unique_ptr<SaveJournal> save_journal_;
    bool fs_initialized_{};
    bool save_initialized_{};
    uint32_t next_handle_{1};
    std::set<uint32_t> clients_;
    std::map<uint32_t, std::string> current_directories_;
    std::set<uint32_t> commands_;
    std::map<uint32_t, uint32_t> command_priorities_;
    std::map<uint32_t, int32_t> last_errors_;
    std::map<uint32_t, std::array<uint32_t, 3>> notifications_;
    std::map<uint32_t, File> files_;
    std::map<uint32_t, Directory> directories_;
    std::map<std::string, std::function<int32_t(CPUContext&)>> sync_ops_;
    AsyncPost async_post_;
    AsyncCallback async_callback_;
    mutable ResolveStats stats_;
    // nxload: content is read-only, so a successful (or definitively
    // not-found) content resolve is reusable; capped, cleared when full.
    struct ResolveEntry {
        int32_t detail{};
        ResolvedPath resolved;
        bool ok{};
    };
    mutable std::unordered_map<std::string, ResolveEntry> resolve_cache_;
    struct StatEntry {
        uint32_t flags{};
        uint32_t size{};
    };
    std::unordered_map<std::string, StatEntry> stat_cache_;
    static constexpr size_t kResolveCacheMax = 4096;
    // nxboot3: content directory listings (case-insensitive miss lookups) and guest directory snapshots of
    // content (read-only; NWIIU_FS_DIR_CACHE=0 off).
    mutable DirListingCache content_dirs_;
    mutable std::unordered_map<std::string, std::vector<DirectoryEntry>> content_snapshots_;
    static constexpr size_t kSnapshotCacheMax = 256;
    static bool dir_cache_on();
};
} // namespace nwii::runtime
