#pragma once

#include "runtime/cpu_context.h"
#include "runtime/memory.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <limits>
#include <string>
#include <string_view>

namespace nwii::runtime {

inline constexpr std::string_view kSystemTitlePrefix =
    "/vol/storage_mlc01/sys/title/";

inline constexpr std::string_view kSharedSavePrefix =
    "/vol/storage_mlc01/usr/save/";

// Only files under an explicit, trusted local tree. Shared save files use
// a private subdirectory of this game's save root, never the system mount.
inline std::optional<std::filesystem::path> title_resource_file(
    const std::filesystem::path& root, std::string_view relative,
    bool shared, bool create) noexcept {
    namespace fs = std::filesystem;
    try {
        const auto hex_word = [](std::string_view word) {
            return word.size() == 8 &&
                   word.find_first_not_of("0123456789abcdefABCDEF") ==
                       std::string_view::npos;
        };
        const std::string_view scope = shared ? "/user/common/" : "/content/";
        if (relative.size() <= 17 + scope.size() || relative[8] != '/' ||
            relative.substr(17, scope.size()) != scope ||
            !hex_word(relative.substr(0, 8)) || !hex_word(relative.substr(9, 8)) ||
            relative.find('\0') != std::string_view::npos ||
            relative.find_first_of("\\:") != std::string_view::npos)
            return std::nullopt;
        if (!root.is_absolute()) return std::nullopt;
        fs::path file = fs::canonical(root);
        if (shared) {
            file /= ".nwiiu-private-shared";
            if (!fs::is_directory(fs::symlink_status(file))) return std::nullopt;
        }
        while (true) {
            const auto sep = relative.find('/');
            const auto part = relative.substr(0, sep);
            if (part.empty() || part == "." || part == "..") return std::nullopt;
            file /= part;
            const auto status = fs::symlink_status(file);
            if (sep == std::string_view::npos) {
                if (shared && create && status.type() == fs::file_type::not_found)
                    return file;
                if (!fs::is_regular_file(status) || fs::hard_link_count(file) != 1)
                    return std::nullopt;
                return file;
            }
            if (!fs::is_directory(status)) return std::nullopt;
            relative.remove_prefix(sep + 1);
        }
    } catch (...) {
        return std::nullopt;
    }
}

inline std::optional<std::filesystem::path> system_content_file(
    std::string_view relative) noexcept {
    const char* root = std::getenv("NWIIU_SYSTEM_TITLES");
    if (!root || !*root) return std::nullopt;
    try {
        return title_resource_file(root, relative, false, false);
    } catch (...) {
        return std::nullopt;
    }
}

inline bool private_shared_files_enabled() noexcept {
    const char* enabled = std::getenv("NWIIU_PRIVATE_SHARED_DATA");
    return enabled && std::string_view(enabled) == "1";
}

// Forms a guest path only. Resolving it still requires a mounted resource.
inline int32_t write_title_resource_path(GuestMemory& memory, const CPUContext& cpu,
                                  std::string_view root,
                                  std::string_view resource_suffix,
                                  std::string_view resource) {
    constexpr int32_t kStatusFatal = -0x400;
    constexpr int32_t kStatusOk = 0;
    const uint32_t output = cpu.gpr[6];
    const uint32_t output_length = cpu.gpr[7];
    if (output_length == 0 ||
        output_length >
            static_cast<uint32_t>(std::numeric_limits<int32_t>::max())) {
        return kStatusFatal;
    }

    char title_id_words[18]{};
    const int title_id_length = std::snprintf(
        title_id_words, sizeof(title_id_words), "%08x/%08x", cpu.gpr[3],
        cpu.gpr[4]);
    if (title_id_length != 17) {
        return kStatusFatal;
    }
    std::string path{root};
    path += title_id_words;
    path += resource_suffix;
    path += resource;

    const size_t capacity = output_length;
    const size_t chars_to_copy = std::min(path.size(), capacity - 1);
    const uint32_t bytes_to_write =
        static_cast<uint32_t>(chars_to_copy + 1);
    memory.validate(output, bytes_to_write, cpu.pc, MemoryAccess::write);
    for (size_t index = 0; index < chars_to_copy; ++index) {
        memory.write8(output + static_cast<uint32_t>(index),
                      static_cast<uint8_t>(path[index]), cpu.pc);
    }
    memory.write8(output + static_cast<uint32_t>(chars_to_copy), 0, cpu.pc);
    return path.size() < capacity ? kStatusOk : kStatusFatal;
}
} // namespace nwii::runtime
