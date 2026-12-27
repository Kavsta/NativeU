// pmnx: replace a file by renaming a finished temp file over it, on every platform.
// POSIX rename() replaces an existing destination; Horizon's (libnx fsdev -> fsFsRenameFile) fails with
// PathAlreadyExists instead, so on the Switch every "write tmp, rename over" update after the first one silently
// failed: the shader stage index stayed at its first (empty) version, the scan marker, cache entries, saves
// (save_journal) and save states never changed again (seen in Ryujinx: st_index.nwsi frozen at 41 bytes while the
// scan reported index=363). On the Switch the destination is removed first: not atomic (a crash in between leaves the
// temp file and no destination), which the readers already treat as a missing file.
#pragma once

#include <cstdio>
#include <filesystem>
#include <system_error>

namespace nwii::runtime::fsx {

inline constexpr bool kRenameReplaces =
#if defined(__SWITCH__)
    false;
#else
    true;
#endif

inline void replace(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec) {
    if (!kRenameReplaces) {
        std::error_code ignored;
        std::filesystem::remove(to, ignored);
    }
    std::filesystem::rename(from, to, ec);
}

// Throwing form (std::filesystem::rename semantics).
inline void replace(const std::filesystem::path& from, const std::filesystem::path& to) {
    std::error_code ec;
    replace(from, to, ec);
    if (ec) throw std::filesystem::filesystem_error("rename", from, to, ec);
}

// C form for ::rename callers: 0 on success.
inline int replace_c(const char* from, const char* to) {
    if (!kRenameReplaces) std::remove(to);
    return std::rename(from, to);
}

}  // namespace nwii::runtime::fsx
