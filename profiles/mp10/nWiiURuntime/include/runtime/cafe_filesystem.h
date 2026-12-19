#pragma once

#include "runtime/cafe_locale.h"
#include "runtime/execution_image.h"
#include "runtime/executor.h"
#include "runtime/save_journal.h"
#include "runtime/wua_vfs.h"

#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::runtime {
class CafeRuntime;
class Machine;

class CafeFilesystem {
public:
    CafeFilesystem(ExecutionImage& image, std::filesystem::path title_root,
                   std::optional<std::filesystem::path> save_root);
    CafeFilesystem(const CafeFilesystem&) = delete;
    CafeFilesystem& operator=(const CafeFilesystem&) = delete;
    CafeFilesystem(CafeFilesystem&&) = delete;
    CafeFilesystem& operator=(CafeFilesystem&&) = delete;

    void register_handlers(CafeRuntime& runtime);

    std::optional<std::filesystem::path>
    resolve_content_path(std::string_view guest_path) const noexcept;

    CafeLocale locale() const { return locale_; }
    bool wua_backed() const { return static_cast<bool>(wua_); }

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
        // The WUA buffer outlives the stream and is attached after the move
        // into files_, since a moved fstream keeps its own file buffer.
        std::unique_ptr<std::streambuf> wua_buf;
        std::fstream stream;
        std::vector<uint8_t> decoded_contents;
        uint64_t position{};
        bool read{};
        bool write{};
        bool append{};
        bool namespace_writable{};
        std::string save_quota;
    };

    struct DirectoryEntry {
        std::string name;
        uint32_t flags{};
        uint32_t mode{};
        uint32_t size{};
    };

    struct Directory {
        uint32_t client{};
        std::vector<DirectoryEntry> entries;
        size_t position{};
        std::string save_quota;
    };

    struct ResolvedPath {
        std::filesystem::path path;
        bool writable{};
    };
    struct AsyncDispatch {
        uint32_t callback{};
        uint32_t parameter{};
        uint32_t message_queue{};
        uint32_t result_address{};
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
        bool allow_missing, int32_t& detail) const noexcept;
    std::optional<ResolvedPath> resolve_content(
        std::string_view guest_path, bool allow_missing,
        int32_t& detail) const noexcept;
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
    int32_t stat_file(uint32_t client, uint32_t command, uint32_t handle,
                      uint32_t output, uint32_t error_mask, uint32_t pc);
    int32_t stat_path(uint32_t client, uint32_t command, uint32_t path,
                      uint32_t output, uint32_t error_mask, uint32_t pc);
    int32_t read_file(uint32_t client, uint32_t command, uint32_t destination,
                      uint32_t element_size, uint32_t element_count,
                      uint32_t handle, uint32_t error_mask, uint32_t pc);
    int32_t read_file_with_pos(uint32_t client, uint32_t command,
                               uint32_t destination, uint32_t element_size,
                               uint32_t element_count, uint32_t position,
                               uint32_t handle, uint32_t error_mask,
                               uint32_t pc);
    int32_t close_file(uint32_t client, uint32_t command, uint32_t handle,
                       uint32_t error_mask);
    std::optional<AsyncDispatch> prepare_async(
        CPUContext& cpu, uint32_t client, uint32_t command,
        uint32_t error_mask, uint32_t async_data);
    HleAction complete_async(CPUContext& cpu, uint32_t client,
                             uint32_t command, int32_t status,
                             const AsyncDispatch& dispatch);
    // "<file>.wua/content" is a virtual root for each selected archive layer.
    std::optional<std::string> wua_relative(const std::filesystem::path& path) const;
    std::optional<ResolvedPath> resolve_wua(std::string_view relative,
                                            int32_t& detail) const;
    std::optional<std::vector<DirectoryEntry>> snapshot_directory(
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

    ExecutionImage& image_;
    GuestMemory& memory_;
    Machine* machine_{};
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
};
} // namespace nwii::runtime
