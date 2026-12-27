#include "runtime/save_journal.h"
#include "runtime/fs_replace.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <limits>
#include <system_error>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace nwii::runtime {
namespace {
namespace fs = std::filesystem;

constexpr std::string_view kHeadPrefix = "NWIIU-SAVE-JOURNAL-V1\n";
std::atomic<uint64_t> g_unique_id{};

bool path_contains(const fs::path& root, const fs::path& candidate) {
    auto root_part = root.begin();
    auto candidate_part = candidate.begin();
    for (; root_part != root.end(); ++root_part, ++candidate_part) {
        if (candidate_part == candidate.end() || *root_part != *candidate_part) {
            return false;
        }
    }
    return true;
}

std::error_code system_error_code() {
#ifdef _WIN32
    return {static_cast<int>(GetLastError()), std::system_category()};
#else
    return {errno, std::generic_category()};
#endif
}

std::error_code io_error() {
    return std::make_error_code(std::errc::io_error);
}

std::error_code sync_path(const fs::path& path, bool directory);
std::error_code sync_parent_directory(const fs::path& path);

std::string unique_suffix() {
    const auto tick = static_cast<uint64_t>(
        std::chrono::steady_clock::now().time_since_epoch().count());
#ifdef _WIN32
    const auto process = static_cast<uint64_t>(GetCurrentProcessId());
#else
    const auto process = static_cast<uint64_t>(::getpid());
#endif
    const auto serial = g_unique_id.fetch_add(1, std::memory_order_relaxed);
    return std::to_string(process) + "-" + std::to_string(tick) + "-" +
           std::to_string(serial);
}

std::error_code ensure_directory(const fs::path& path) {
    std::error_code error;
    const auto status = fs::symlink_status(path, error);
    if (!error) {
        if (fs::is_symlink(status)) {
            return std::make_error_code(std::errc::too_many_symbolic_link_levels);
        }
        if (!fs::is_directory(status)) {
            return std::make_error_code(std::errc::not_a_directory);
        }
        const auto parent = path.parent_path();
        return parent == path || parent.empty()
                   ? std::error_code{}
                   : sync_parent_directory(parent);
    }
    if (error != std::errc::no_such_file_or_directory) {
        return error;
    }
    const auto parent = path.parent_path();
    if (parent.empty() || parent == path) {
        return std::make_error_code(std::errc::no_such_file_or_directory);
    }
    if (const auto parent_error = ensure_directory(parent)) {
        return parent_error;
    }
    error.clear();
    fs::create_directory(path, error);
    if (error) {
        return error;
    }
    const auto created_status = fs::symlink_status(path, error);
    if (error) {
        return error;
    }
    if (fs::is_symlink(created_status) || !fs::is_directory(created_status)) {
        return std::make_error_code(std::errc::not_a_directory);
    }
    return sync_parent_directory(parent);
}

std::error_code sync_path(const fs::path& path, bool directory) {
#ifdef _WIN32
    const DWORD flags = directory ? FILE_FLAG_BACKUP_SEMANTICS :
                                    FILE_ATTRIBUTE_NORMAL;
    HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ,
                                nullptr, OPEN_EXISTING, flags, nullptr);
    if (handle == INVALID_HANDLE_VALUE) {
        return system_error_code();
    }
    const BOOL synced = FlushFileBuffers(handle);
    const auto error = synced ? std::error_code{} : system_error_code();
    CloseHandle(handle);
    return error;
#else
    int flags = O_RDONLY;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
#ifdef O_DIRECTORY
    if (directory) {
        flags |= O_DIRECTORY;
    }
#endif
    const int descriptor = ::open(path.c_str(), flags);
    if (descriptor < 0) {
        return system_error_code();
    }
    const int result = ::fsync(descriptor);
    const auto error = result == 0 ? std::error_code{} : system_error_code();
    ::close(descriptor);
    return error;
#endif
}

std::error_code sync_parent_directory(const fs::path& path) {
#ifdef _WIN32
    (void)path;
    return {};
#else
    return sync_path(path, true);
#endif
}

std::error_code sync_tree(const fs::path& root) {
    std::error_code error;
    const auto root_status = fs::symlink_status(root, error);
    if (error) {
        return error;
    }
    if (fs::is_symlink(root_status) || !fs::is_directory(root_status)) {
        return std::make_error_code(std::errc::operation_not_supported);
    }

    std::vector<fs::path> directories;
    directories.push_back(root);
    fs::recursive_directory_iterator iterator(root, error);
    const fs::recursive_directory_iterator end;
    while (!error && iterator != end) {
        const auto path = iterator->path();
        const auto status = iterator->symlink_status(error);
        if (error) {
            break;
        }
        if (fs::is_symlink(status)) {
            return std::make_error_code(std::errc::operation_not_supported);
        }
        if (fs::is_directory(status)) {
            directories.push_back(path);
        } else if (fs::is_regular_file(status)) {
            if (const auto file_error = sync_path(path, false)) {
                return file_error;
            }
        } else {
            return std::make_error_code(std::errc::operation_not_supported);
        }
        iterator.increment(error);
    }
    if (error) {
        return error;
    }
    std::sort(directories.begin(), directories.end(),
              [](const fs::path& left, const fs::path& right) {
                  return std::distance(left.begin(), left.end()) >
                         std::distance(right.begin(), right.end());
              });
    for (const auto& directory : directories) {
        if (const auto directory_error = sync_path(directory, true)) {
            return directory_error;
        }
    }
    return {};
}

std::error_code copy_tree(const fs::path& source, const fs::path& destination) {
    std::error_code error;
    const auto source_status = fs::symlink_status(source, error);
    const bool source_missing = error == std::errc::no_such_file_or_directory;
    if (source_missing) {
        error.clear();
    } else if (error) {
        return error;
    } else if (fs::is_symlink(source_status) ||
               !fs::is_directory(source_status)) {
        return std::make_error_code(std::errc::operation_not_supported);
    }

    fs::create_directories(destination, error);
    if (error) {
        return error;
    }
    if (source_missing) {
        return {};
    }

    fs::recursive_directory_iterator iterator(source, error);
    const fs::recursive_directory_iterator end;
    while (!error && iterator != end) {
        const auto source_path = iterator->path();
        const auto relative = source_path.lexically_relative(source);
        if (relative.empty() || relative.is_absolute() ||
            *relative.begin() == "..") {
            return std::make_error_code(std::errc::invalid_argument);
        }
        const auto target_path = destination / relative;
        const auto status = iterator->symlink_status(error);
        if (error) {
            break;
        }
        if (fs::is_symlink(status)) {
            return std::make_error_code(std::errc::operation_not_supported);
        }
        if (fs::is_directory(status)) {
            fs::create_directory(target_path, error);
            if (error) {
                break;
            }
        } else if (fs::is_regular_file(status)) {
            fs::copy_file(source_path, target_path, fs::copy_options::none,
                          error);
            if (error) {
                break;
            }
        } else {
            return std::make_error_code(std::errc::operation_not_supported);
        }
        iterator.increment(error);
    }
    return error;
}

std::error_code write_file_sync(const fs::path& path,
                                std::string_view contents) {
    std::ofstream output(path, std::ios::binary | std::ios::trunc);
    if (!output) {
        return io_error();
    }
    output.write(contents.data(), static_cast<std::streamsize>(contents.size()));
    output.flush();
    if (!output) {
        return io_error();
    }
    output.close();
    if (!output) {
        return io_error();
    }
    return sync_path(path, false);
}

std::error_code replace_file(const fs::path& source,
                             const fs::path& destination) {
#ifdef _WIN32
    if (!MoveFileExW(source.c_str(), destination.c_str(),
                     MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        return system_error_code();
    }
    return {};
#else
    if (::nwii::runtime::fsx::replace_c(source.c_str(), destination.c_str()) != 0) {
        return system_error_code();
    }
    return {};
#endif
}

std::error_code atomic_write(const fs::path& directory,
                             const fs::path& destination,
                             std::string_view contents) {
    const auto temporary = directory / (".HEAD.tmp-" + unique_suffix());
    if (const auto error = write_file_sync(temporary, contents)) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return error;
    }
    if (const auto error = replace_file(temporary, destination)) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return error;
    }
    return sync_path(directory, true);
}

std::error_code read_generation(const fs::path& head_path,
                                uint64_t& generation) {
    std::ifstream input(head_path, std::ios::binary);
    if (!input) {
        return io_error();
    }
    std::string contents{std::istreambuf_iterator<char>{input},
                         std::istreambuf_iterator<char>{}};
    if (input.bad() || !contents.starts_with(kHeadPrefix)) {
        return std::make_error_code(std::errc::state_not_recoverable);
    }
    const std::string_view number{contents.data() + kHeadPrefix.size(),
                                  contents.size() - kHeadPrefix.size()};
    const auto newline = number.find('\n');
    if (newline == std::string_view::npos || newline + 1 != number.size() ||
        newline == 0) {
        return std::make_error_code(std::errc::state_not_recoverable);
    }
    const auto [end, error] = std::from_chars(
        number.data(), number.data() + newline, generation);
    if (error != std::errc{} || end != number.data() + newline) {
        return std::make_error_code(std::errc::state_not_recoverable);
    }
    return {};
}

std::string head_contents(uint64_t generation) {
    return std::string{kHeadPrefix} + std::to_string(generation) + "\n";
}

void remove_tree(const fs::path& path) {
    std::error_code ignored;
    fs::remove_all(path, ignored);
}

std::error_code make_generation(const fs::path& base,
                                const fs::path& legacy_root,
                                uint64_t generation) {
    const auto generations = base / "generations";
    if (auto error = ensure_directory(generations)) {
        return error;
    }
    const auto initializing = base / "INITIALIZING";
    if (auto error = write_file_sync(initializing, "1\n")) {
        return error;
    }
    const auto staged = base / (".gen-stage-" + unique_suffix());
    const auto committed = generations / ("gen-" + std::to_string(generation));
    if (auto error = copy_tree(legacy_root, staged)) {
        remove_tree(staged);
        return error;
    }
    if (auto error = sync_tree(staged)) {
        remove_tree(staged);
        return error;
    }
    if (auto error = replace_file(staged, committed)) {
        remove_tree(staged);
        return error;
    }
    if (auto error = sync_path(generations, true)) {
        return error;
    }
    if (auto error = atomic_write(base, base / "HEAD",
                                  head_contents(generation))) {
        return error;
    }
    std::error_code ignored;
    fs::remove(initializing, ignored);
    return sync_path(base, true);
}

void cleanup_workspaces(const fs::path& base,
                        const fs::path& keep_workspace) {
    std::error_code error;
    fs::directory_iterator iterator(base, error);
    const fs::directory_iterator end;
    while (!error && iterator != end) {
        const auto path = iterator->path();
        const auto name = path.filename().string();
        if (path != keep_workspace &&
            (name.starts_with("work-") || name.starts_with(".work-stage-") ||
             name.starts_with(".gen-stage-") ||
             name.starts_with(".HEAD.tmp-"))) {
            remove_tree(path);
        }
        iterator.increment(error);
    }
}

void cleanup_generations(const fs::path& generations,
                         uint64_t keep_generation) {
    const auto keep = "gen-" + std::to_string(keep_generation);
    std::error_code error;
    fs::directory_iterator iterator(generations, error);
    const fs::directory_iterator end;
    while (!error && iterator != end) {
        const auto path = iterator->path();
        const auto name = path.filename().string();
        if (name != keep &&
            (name.starts_with("gen-") || name.starts_with(".gen-stage-"))) {
            remove_tree(path);
        }
        iterator.increment(error);
    }
}

std::error_code create_workspace(const fs::path& base,
                                 const fs::path& generation,
                                 fs::path& workspace) {
    const auto staged = base / (".work-stage-" + unique_suffix());
    workspace = base / ("work-" + unique_suffix());
    if (auto error = copy_tree(generation, staged)) {
        remove_tree(staged);
        return error;
    }
    if (auto error = sync_tree(staged)) {
        remove_tree(staged);
        return error;
    }
    if (auto error = replace_file(staged, workspace)) {
        remove_tree(staged);
        return error;
    }
    return sync_path(base, true);
}

} // namespace

SaveJournal::SaveJournal(fs::path save_root, FaultInjector fault_injector)
    : fault_injector_(std::move(fault_injector)) {
    std::error_code error;
    root_ = fs::weakly_canonical(save_root, error);
    if (error) {
        error.clear();
        root_ = fs::absolute(save_root, error);
        if (error) {
            root_.clear();
        } else {
            root_ = root_.lexically_normal();
        }
    }
}

SaveJournal::~SaveJournal() {
    if (root_lock_handle_ == -1) {
        return;
    }
#ifdef _WIN32
    CloseHandle(reinterpret_cast<HANDLE>(root_lock_handle_));
#else
    const auto descriptor = static_cast<int>(root_lock_handle_);
    (void)::flock(descriptor, LOCK_UN);
    (void)::close(descriptor);
#endif
}

bool SaveJournal::enabled_by_environment() {
    const char* enabled = std::getenv("NWIIU_SAVE_JOURNAL");
    return enabled != nullptr && enabled[0] == '1' && enabled[1] == '\0';
}

bool SaveJournal::valid_quota_name(std::string_view name) const {
    if (name.empty() || name == "." || name == "..") {
        return false;
    }
    return std::all_of(name.begin(), name.end(), [](unsigned char character) {
        return (character >= 'a' && character <= 'z') ||
               (character >= 'A' && character <= 'Z') ||
               (character >= '0' && character <= '9') || character == '-' ||
               character == '_' || character == '.';
    });
}

fs::path SaveJournal::quota_directory(std::string_view name) const {
    return root_ / ".nwiiu-save-journal" / std::string{name};
}

SaveJournal::Result SaveJournal::open_quota(
    std::string_view quota_name, const fs::path& legacy_root) {
    std::lock_guard lock(mutex_);
    if (!valid_quota_name(quota_name) || root_.empty()) {
        return {{}, std::make_error_code(std::errc::invalid_argument)};
    }
    const std::string key{quota_name};
    if (const auto state = states_.find(key); state != states_.end()) {
        if (state->second.indeterminate) {
            return {{}, std::make_error_code(
                            std::errc::state_not_recoverable)};
        }
        return {state->second.workspace, {}};
    }

    std::error_code error;
    if (const auto root_error = ensure_directory(root_)) {
        return {{}, root_error};
    }
    const auto journal_root = root_ / ".nwiiu-save-journal";
    if (auto directory_error = ensure_directory(journal_root)) {
        return {{}, directory_error};
    }

    if (root_lock_handle_ == -1) {
        const auto lock_path = journal_root / ".root.lock";
#ifdef _WIN32
        const auto handle = CreateFileW(lock_path.c_str(),
                                        GENERIC_READ | GENERIC_WRITE, 0,
                                        nullptr, OPEN_ALWAYS,
                                        FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            const auto native_error = GetLastError();
            if (native_error == ERROR_SHARING_VIOLATION ||
                native_error == ERROR_LOCK_VIOLATION) {
                return {{}, std::make_error_code(
                                std::errc::device_or_resource_busy)};
            }
            return {{}, std::error_code(static_cast<int>(native_error),
                                        std::system_category())};
        }
        root_lock_handle_ = reinterpret_cast<std::intptr_t>(handle);
#else
        int flags = O_CREAT | O_RDWR;
#ifdef O_CLOEXEC
        flags |= O_CLOEXEC;
#endif
        const int descriptor = ::open(lock_path.c_str(), flags, 0600);
        if (descriptor < 0) {
            return {{}, system_error_code()};
        }
        if (::flock(descriptor, LOCK_EX | LOCK_NB) != 0) {
            const auto native_error = errno;
            (void)::close(descriptor);
            if (native_error == EWOULDBLOCK || native_error == EAGAIN) {
                return {{}, std::make_error_code(
                                std::errc::device_or_resource_busy)};
            }
            return {{}, std::error_code(native_error, std::generic_category())};
        }
        root_lock_handle_ = descriptor;
#endif
    }

    const auto base = quota_directory(key);
    if (auto directory_error = ensure_directory(base)) {
        return {{}, directory_error};
    }
    const auto legacy = fs::weakly_canonical(legacy_root, error);
    if (error || !path_contains(root_, legacy) || legacy == root_ ||
        path_contains(journal_root, legacy)) {
        return {{}, error ? error :
                            std::make_error_code(std::errc::invalid_argument)};
    }

    const auto head_path = base / "HEAD";
    const auto init_path = base / "INITIALIZING";
    const bool has_head = fs::exists(head_path, error);
    if (error) {
        return {{}, error};
    }
    uint64_t generation{};
    if (has_head) {
        if (auto head_error = read_generation(head_path, generation)) {
            return {{}, head_error};
        }
    } else {
        const bool initializing = fs::exists(init_path, error);
        if (error) {
            return {{}, error};
        }
        if (initializing) {
            remove_tree(base);
            if (auto directory_error = ensure_directory(base)) {
                return {{}, directory_error};
            }
        } else {
            const auto generations = base / "generations";
            if (fs::exists(generations, error) &&
                !fs::is_empty(generations, error)) {
                return {{}, std::make_error_code(
                                std::errc::state_not_recoverable)};
            }
            if (error) {
                return {{}, error};
            }
            fs::directory_iterator iterator(base, error);
            const fs::directory_iterator end;
            while (!error && iterator != end) {
                const auto name = iterator->path().filename().string();
                if (name != "generations") {
                    return {{}, std::make_error_code(
                                    std::errc::state_not_recoverable)};
                }
                iterator.increment(error);
            }
            if (error) {
                return {{}, error};
            }
        }
        generation = 0;
        if (auto init_error = make_generation(base, legacy, generation)) {
            remove_tree(base);
            return {{}, init_error};
        }
    }

    const auto generation_path =
        base / "generations" / ("gen-" + std::to_string(generation));
    const auto generation_status = fs::symlink_status(generation_path, error);
    if (error || fs::is_symlink(generation_status) ||
        !fs::is_directory(generation_status)) {
        return {{}, error ? error :
                            std::make_error_code(
                                std::errc::state_not_recoverable)};
    }

    fs::path workspace_path;
    if (auto workspace_error = create_workspace(base, generation_path,
                                                workspace_path)) {
        return {{}, workspace_error};
    }
    states_.emplace(key, State{generation, workspace_path});
    cleanup_workspaces(base, workspace_path);
    cleanup_generations(base / "generations", generation);
    std::error_code ignored;
    fs::remove(init_path, ignored);
    return {std::move(workspace_path), {}};
}

std::optional<fs::path> SaveJournal::workspace(
    std::string_view quota_name) const {
    std::lock_guard lock(mutex_);
    const auto state = states_.find(quota_name);
    return state == states_.end()
               ? std::nullopt
               : std::optional<fs::path>{state->second.workspace};
}

std::error_code SaveJournal::commit(
    std::string_view quota_name,
    std::span<const fs::path> open_writable_files) {
    std::lock_guard lock(mutex_);
    const auto state = states_.find(quota_name);
    if (state == states_.end()) {
        return std::make_error_code(std::errc::no_such_file_or_directory);
    }
    if (state->second.indeterminate) {
        return std::make_error_code(std::errc::state_not_recoverable);
    }
    const auto workspace_path = state->second.workspace;
    for (const auto& open_file : open_writable_files) {
        std::error_code error;
        const auto canonical = fs::weakly_canonical(open_file, error);
        if (error) {
            return error;
        }
        if (!path_contains(workspace_path, canonical)) {
            return std::make_error_code(std::errc::invalid_argument);
        }
    }
    if (state->second.generation == std::numeric_limits<uint64_t>::max()) {
        return std::make_error_code(std::errc::value_too_large);
    }
    if (auto error = sync_tree(workspace_path)) {
        return error;
    }

    const auto base = quota_directory(quota_name);
    const auto generations = base / "generations";
    const uint64_t next_generation = state->second.generation + 1;
    const auto staged = base / (".gen-stage-" + unique_suffix());
    const auto committed =
        generations / ("gen-" + std::to_string(next_generation));
    const auto head_tmp = base / (".HEAD.tmp-" + unique_suffix());
    bool head_published = false;
    try {
        if (auto error = copy_tree(workspace_path, staged)) {
            remove_tree(staged);
            return error;
        }
        if (auto error = sync_tree(staged)) {
            remove_tree(staged);
            return error;
        }
        if (fault_injector_) {
            fault_injector_(FaultPoint::after_generation_staged);
        }
        remove_tree(committed);  // an orphan from an earlier interrupted flush
        if (auto error = replace_file(staged, committed)) {
            remove_tree(staged);
            return error;
        }
        if (auto error = sync_path(generations, true)) {
            remove_tree(committed);
            return error;
        }
        if (auto error = write_file_sync(head_tmp,
                                         head_contents(next_generation))) {
            remove_tree(head_tmp);
            remove_tree(committed);
            return error;
        }
        if (fault_injector_) {
            fault_injector_(FaultPoint::before_head_publish);
        }
        if (auto error = replace_file(head_tmp, base / "HEAD")) {
            remove_tree(head_tmp);
            remove_tree(committed);
            return error;
        }
        head_published = true;
        state->second.generation = next_generation;
        try {
            if (fault_injector_) {
                fault_injector_(FaultPoint::before_head_directory_sync);
            }
        } catch (...) {
            state->second.indeterminate = true;
            throw;
        }
        if (auto error = sync_path(base, true)) {
            state->second.indeterminate = true;
            return error;
        }
        if (fault_injector_) {
            fault_injector_(FaultPoint::after_head_publish);
        }
        cleanup_generations(generations, next_generation);
        return {};
    } catch (const std::system_error& error) {
        if (!head_published) {
            remove_tree(staged);
            remove_tree(committed);
            remove_tree(head_tmp);
        } else {
            state->second.indeterminate = true;
        }
        return error.code();
    } catch (...) {
        if (head_published) {
            state->second.indeterminate = true;
        }
        throw;
    }
}

std::error_code SaveJournal::rollback(std::string_view quota_name) {
    std::lock_guard lock(mutex_);
    const auto state = states_.find(quota_name);
    if (state == states_.end()) {
        return std::make_error_code(std::errc::no_such_file_or_directory);
    }
    if (state->second.indeterminate) {
        return std::make_error_code(std::errc::state_not_recoverable);
    }
    const auto base = quota_directory(quota_name);
    const auto generation =
        base / "generations" / ("gen-" + std::to_string(state->second.generation));
    const auto old_workspace = state->second.workspace;
    fs::path replacement;
    const auto staged = base / (".work-stage-" + unique_suffix());
    replacement = base / ("work-" + unique_suffix());
    try {
        if (auto error = copy_tree(generation, staged)) {
            remove_tree(staged);
            return error;
        }
        if (auto error = sync_tree(staged)) {
            remove_tree(staged);
            return error;
        }
        if (fault_injector_) {
            fault_injector_(FaultPoint::before_rollback_switch);
        }
        if (auto error = replace_file(staged, replacement)) {
            remove_tree(staged);
            return error;
        }
        if (auto error = sync_path(base, true)) {
            remove_tree(replacement);
            return error;
        }
        state->second.workspace = replacement;
        remove_tree(old_workspace);
        return {};
    } catch (const std::system_error& error) {
        remove_tree(staged);
        return error.code();
    }
}

} // namespace nwii::runtime
