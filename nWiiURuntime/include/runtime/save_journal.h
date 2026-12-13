#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace nwii::runtime {

// A recoverable transaction journal for one SAVE quota per account/common
// directory. Each quota has an immutable committed generation and a private
// working tree. Publishing a new generation consists of one atomic HEAD
// replacement, so recovery selects a complete old or new tree.
class SaveJournal {
public:
    enum class FaultPoint {
        after_generation_staged,
        before_head_publish,
        before_head_directory_sync,
        after_head_publish,
        before_rollback_switch,
    };
    using FaultInjector = std::function<void(FaultPoint)>;

    struct Result {
        std::filesystem::path workspace;
        std::error_code error;
        explicit operator bool() const { return !error; }
    };

    explicit SaveJournal(std::filesystem::path save_root,
                         FaultInjector fault_injector = {});
    ~SaveJournal();
    SaveJournal(const SaveJournal&) = delete;
    SaveJournal& operator=(const SaveJournal&) = delete;

    // Product behavior remains opt-in to protect existing user save roots.
    // The first journaled launch copies legacy data and never moves or removes
    // the original slot directory.
    static bool enabled_by_environment();

    // Initializes/recoveries a quota and returns its transaction workspace.
    // quota_name must be a single safe path component (for example
    // "account-3" or "common").
    Result open_quota(std::string_view quota_name,
                      const std::filesystem::path& legacy_root);

    std::optional<std::filesystem::path>
    workspace(std::string_view quota_name) const;

    // Commits the current workspace as one quota generation. Open writable
    // handles are flushed by CafeFilesystem before this call; this list is
    // retained for callers that want the helper to validate the file set.
    std::error_code commit(
        std::string_view quota_name,
        std::span<const std::filesystem::path> open_writable_files = {});

    // Discards every uncommitted change. CafeFilesystem must reject rollback
    // while any file or directory handle in this quota remains open.
    std::error_code rollback(std::string_view quota_name);

private:
    struct State {
        uint64_t generation{};
        std::filesystem::path workspace;
        bool indeterminate{};
    };

    std::filesystem::path quota_directory(std::string_view quota_name) const;
    bool valid_quota_name(std::string_view quota_name) const;
    std::filesystem::path root_;
    FaultInjector fault_injector_;
    std::intptr_t root_lock_handle_{-1};
    mutable std::mutex mutex_;
    std::map<std::string, State, std::less<>> states_;
};

} // namespace nwii::runtime
