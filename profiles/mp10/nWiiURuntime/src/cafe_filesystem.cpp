#include "runtime/cafe_shared_path.h"
#include "runtime/cafe_filesystem.h"
#include "runtime/env_cache.h"

#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"
#include "runtime/machine.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <limits>
#include <iterator>
#include <stdexcept>
#include <system_error>

namespace nwii::runtime {
namespace {
constexpr int32_t kStatusOk = 0;
constexpr int32_t kStatusEnd = -2;
constexpr int32_t kStatusAlreadyOpen = -4;
constexpr int32_t kStatusExists = -5;
constexpr int32_t kStatusNotFound = -6;
constexpr int32_t kStatusNotFile = -7;
constexpr int32_t kStatusNotDir = -8;
constexpr int32_t kStatusAccess = -9;
constexpr int32_t kStatusPermission = -10;
constexpr int32_t kStatusTooBig = -11;
constexpr int32_t kStatusFull = -12;
constexpr int32_t kStatusUnsupported = -14;
constexpr int32_t kStatusFatal = -0x400;

constexpr int32_t kErrorOk = 0;
constexpr int32_t kErrorNotInit = -0x30001;
constexpr int32_t kErrorEndDir = -0x30004;
constexpr int32_t kErrorEndFile = -0x30005;
constexpr int32_t kErrorAlreadyOpen = -0x30015;
constexpr int32_t kErrorExists = -0x30016;
constexpr int32_t kErrorNotFound = -0x30017;
constexpr int32_t kErrorAccess = -0x30019;
constexpr int32_t kErrorPermission = -0x3001A;
constexpr int32_t kErrorFull = -0x3001C;
constexpr int32_t kErrorUnsupported = -0x30020;
constexpr int32_t kErrorInvalidParam = -0x30021;
constexpr int32_t kErrorInvalidPath = -0x30022;
constexpr int32_t kErrorInvalidBuffer = -0x30023;
constexpr int32_t kErrorInvalidClient = -0x30025;
constexpr int32_t kErrorInvalidFile = -0x30026;
constexpr int32_t kErrorInvalidDir = -0x30027;
constexpr int32_t kErrorNotFile = -0x30028;
constexpr int32_t kErrorNotDir = -0x30029;
constexpr int32_t kErrorTooBig = -0x3002A;
constexpr int32_t kErrorOutOfRange = -0x3002B;
constexpr int32_t kErrorOutOfResources = -0x3002C;

static bool g_stat_raw_lz = false;  // raw .lz stat unless alias
std::optional<uint32_t> pmcs_bfres_lz_size(std::istream& input) {
    std::array<uint8_t, 16> header{};
    input.read(reinterpret_cast<char*>(header.data()), header.size());
    if (input.gcount() != static_cast<std::streamsize>(header.size())) {
        return std::nullopt;
    }
    const auto le32 = [&header](size_t offset) {
        return static_cast<uint32_t>(header[offset]) |
               (static_cast<uint32_t>(header[offset + 1]) << 8) |
               (static_cast<uint32_t>(header[offset + 2]) << 16) |
               (static_cast<uint32_t>(header[offset + 3]) << 24);
    };
    const uint32_t size = le32(4);
    if (size == 0 || size > 256u * 1024u * 1024u || le32(0) != size ||
        header[8] != 0x13 || header[12] != 0x11 ||
        header[9] != static_cast<uint8_t>(size) ||
        header[10] != static_cast<uint8_t>(size >> 8) ||
        header[11] != static_cast<uint8_t>(size >> 16) ||
        header[13] != static_cast<uint8_t>(size) ||
        header[14] != static_cast<uint8_t>(size >> 8) ||
        header[15] != static_cast<uint8_t>(size >> 16)) {
        return std::nullopt;
    }
    return size;
}

std::optional<uint32_t> pmcs_bfres_lz_size(const std::filesystem::path& path) {
    if (!path.filename().string().ends_with(".bfres.lz")) {
        return std::nullopt;
    }
    std::ifstream input(path, std::ios::binary);
    return pmcs_bfres_lz_size(input);
}

std::optional<std::vector<uint8_t>> decode_pmcs_bfres_lz(std::istream& input) {
    const auto decoded_size = pmcs_bfres_lz_size(input);
    if (!decoded_size) {
        return std::nullopt;
    }
    input.clear();
    input.seekg(0);
    std::vector<uint8_t> encoded{std::istreambuf_iterator<char>{input},
                                 std::istreambuf_iterator<char>{}};
    std::vector<uint8_t> decoded;
    decoded.reserve(*decoded_size);
    size_t source = 16;
    while (decoded.size() < *decoded_size) {
        if (source >= encoded.size()) {
            return std::nullopt;
        }
        const uint8_t flags = encoded[source++];
        for (uint32_t bit = 0; bit < 8 && decoded.size() < *decoded_size;
             ++bit) {
            if ((flags & (0x80u >> bit)) == 0) {
                if (source >= encoded.size()) {
                    return std::nullopt;
                }
                decoded.push_back(encoded[source++]);
                continue;
            }
            if (source >= encoded.size()) {
                return std::nullopt;
            }
            const uint8_t first = encoded[source++];
            uint32_t length{};
            uint32_t distance{};
            switch (first >> 4) {
            case 0: {
                if (encoded.size() - source < 2) {
                    return std::nullopt;
                }
                const uint8_t second = encoded[source++];
                const uint8_t third = encoded[source++];
                length = (((first & 0x0Fu) << 4) | (second >> 4)) + 0x11u;
                distance = (((second & 0x0Fu) << 8) | third) + 1u;
                break;
            }
            case 1: {
                if (encoded.size() - source < 3) {
                    return std::nullopt;
                }
                const uint8_t second = encoded[source++];
                const uint8_t third = encoded[source++];
                const uint8_t fourth = encoded[source++];
                length = (((first & 0x0Fu) << 12) | (second << 4) |
                          (third >> 4)) + 0x111u;
                distance = (((third & 0x0Fu) << 8) | fourth) + 1u;
                break;
            }
            default: {
                if (source >= encoded.size()) {
                    return std::nullopt;
                }
                const uint8_t second = encoded[source++];
                length = (first >> 4) + 1u;
                distance = (((first & 0x0Fu) << 8) | second) + 1u;
                break;
            }
            }
            if (distance > decoded.size()) {
                return std::nullopt;
            }
            const size_t count = std::min<size_t>(
                length, static_cast<size_t>(*decoded_size) - decoded.size());
            for (size_t index = 0; index < count; ++index) {
                decoded.push_back(decoded[decoded.size() - distance]);
            }
        }
    }
    if (decoded.size() < 4 || decoded[0] != 'F' || decoded[1] != 'R' ||
        decoded[2] != 'E' || decoded[3] != 'S') {
        return std::nullopt;
    }
    return decoded;
}

std::optional<std::vector<uint8_t>> decode_pmcs_bfres_lz(
    const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return decode_pmcs_bfres_lz(input);
}

constexpr uint32_t kFlagAlreadyOpen = 0x2;
constexpr uint32_t kFlagExists = 0x4;
constexpr uint32_t kFlagNotFound = 0x8;
constexpr uint32_t kFlagNotFile = 0x10;
constexpr uint32_t kFlagNotDir = 0x20;
constexpr uint32_t kFlagAccess = 0x40;
constexpr uint32_t kFlagPermission = 0x80;
constexpr uint32_t kFlagTooBig = 0x100;
constexpr uint32_t kFlagFull = 0x200;
constexpr uint32_t kFlagUnsupported = 0x400;

constexpr uint32_t kStatDirectory = 0x80000000;
constexpr uint32_t kStatFile = 0x01000000;
constexpr uint32_t kStatLink = 0x00010000;
constexpr uint32_t kPathLimit = 0x27F;
constexpr uint32_t kModeLimit = 0x10;
constexpr uint32_t kStatSize = 0x64;
constexpr uint32_t kDirectoryEntrySize = 0x164;
constexpr uint32_t kFsAsyncResultOffset = 0x96C;
constexpr uint32_t kFsAsyncResultSize = 0x28;
constexpr uint32_t kFsAsyncMessageType = 8;

uint32_t as_guest(int32_t value) { return static_cast<uint32_t>(value); }

bool is_drive_path(std::string_view path) {
    return path.size() >= 2 &&
           ((path[0] >= 'A' && path[0] <= 'Z') ||
            (path[0] >= 'a' && path[0] <= 'z')) &&
           path[1] == ':';
}

} // namespace

CafeFilesystem::CafeFilesystem(
    ExecutionImage& image, std::filesystem::path title_root,
    std::optional<std::filesystem::path> save_root)
    : image_(image), memory_(image.memory),
      content_root_(canonical_root(title_root / "content")) {
    if (wua::is_wua_file(title_root)) {
        const char* title = std::getenv("NWIIU_WUA_TITLE");
        std::string error;
        wua_ = wua::Archive::open(title_root, title ? title : "", &error);
        if (!wua_) {
            throw std::runtime_error("cannot open .wua: " + error);
        }
        content_root_ = canonical_root(title_root) / "content";
    }
    if (save_root) {
        save_root_ = canonical_root(*save_root);
        // Transactional saves are opt-in so older user roots keep their
        // existing directory layout unless selected by the launcher.
        if (SaveJournal::enabled_by_environment()) {
            save_journal_ = std::make_unique<SaveJournal>(*save_root_);
        }
    }
}

std::filesystem::path CafeFilesystem::canonical_root(
    const std::filesystem::path& path) noexcept {
    try {
        std::error_code error;
        auto canonical = std::filesystem::weakly_canonical(path, error);
        if (!error) {
            return canonical;
        }
        canonical = std::filesystem::absolute(path, error);
        return error ? std::filesystem::path{} : canonical.lexically_normal();
    } catch (...) {
        return {};
    }
}

bool CafeFilesystem::contains(const std::filesystem::path& root,
                              const std::filesystem::path& candidate) {
    auto root_part = root.begin();
    auto candidate_part = candidate.begin();
    for (; root_part != root.end(); ++root_part, ++candidate_part) {
        if (candidate_part == candidate.end() || *root_part != *candidate_part) {
            return false;
        }
    }
    return true;
}

bool CafeFilesystem::invalid_relative(std::string_view path) {
    if (path.find('\0') != std::string_view::npos ||
        (!path.empty() && (path.front() == '/' || path.front() == '\\')) ||
        is_drive_path(path)) {
        return true;
    }
    try {
        const std::filesystem::path host_path{std::string{path}};
        if (host_path.is_absolute() || host_path.has_root_name() ||
            host_path.has_root_directory()) {
            return true;
        }
        return std::any_of(host_path.begin(), host_path.end(),
                           [](const auto& component) {
                               return component == "..";
                           });
    } catch (...) {
        return true;
    }
}

std::optional<CafeFilesystem::OpenMode>
CafeFilesystem::parse_mode(std::string_view mode) {
    if (mode.ends_with('b')) {
        mode.remove_suffix(1);
    }
    if (mode == "r") {
        return OpenMode{true, false, false, false, false};
    }
    if (mode == "r+") {
        return OpenMode{true, true, false, false, false};
    }
    if (mode == "w") {
        return OpenMode{false, true, true, false, true};
    }
    if (mode == "w+") {
        return OpenMode{true, true, true, false, true};
    }
    if (mode == "a") {
        return OpenMode{false, true, false, true, true};
    }
    if (mode == "a+") {
        return OpenMode{true, true, false, true, true};
    }
    return std::nullopt;
}

int32_t CafeFilesystem::error_from_code(const std::error_code& error) {
    if (!error) {
        return kErrorOk;
    }
    if (error == std::errc::no_such_file_or_directory) {
        return kErrorNotFound;
    }
    if (error == std::errc::not_a_directory) {
        return kErrorNotDir;
    }
    if (error == std::errc::file_exists) {
        return kErrorExists;
    }
    if (error == std::errc::permission_denied ||
        error == std::errc::read_only_file_system) {
        return kErrorPermission;
    }
    if (error == std::errc::no_space_on_device) {
        return kErrorFull;
    }
    if (error == std::errc::file_too_large) {
        return kErrorTooBig;
    }
    return kErrorAccess;
}

std::optional<std::filesystem::path> CafeFilesystem::resolve_under(
    const std::filesystem::path& root, std::string_view relative,
    bool allow_missing, int32_t& detail) const noexcept {
    detail = kErrorInvalidPath;
    if (root.empty() || invalid_relative(relative)) {
        return std::nullopt;
    }
    try {
        const std::filesystem::path lexical_relative{std::string{relative}};
        std::error_code error;
        auto resolved = root;
        for (const auto& component : lexical_relative) {
            if (component.empty() || component == ".") {
                continue;
            }
            auto next = resolved / component;
            if (!std::filesystem::exists(next, error)) {
                error.clear();
                const auto requested = component.string();
                for (std::filesystem::directory_iterator entry{resolved, error},
                     end;
                     !error && entry != end; entry.increment(error)) {
                    const auto actual = entry->path().filename().string();
                    if (requested.size() == actual.size() &&
                        std::equal(
                            requested.begin(), requested.end(), actual.begin(),
                            [](unsigned char lhs, unsigned char rhs) {
                                return std::tolower(lhs) == std::tolower(rhs);
                            })) {
                        next = entry->path();
                        break;
                    }
                }
                if (error == std::errc::no_such_file_or_directory) {
                    error.clear();
                } else if (error) {
                    detail = error_from_code(error);
                    return std::nullopt;
                }
            }
            resolved = std::move(next);
            const auto link_status =
                std::filesystem::symlink_status(resolved, error);
            if (error == std::errc::no_such_file_or_directory) {
                error.clear();
                continue;
            }
            if (error) {
                detail = error_from_code(error);
                return std::nullopt;
            }
            if (std::filesystem::is_symlink(link_status)) {
                const auto target_status =
                    std::filesystem::status(resolved, error);
                if (error) {
                    detail = error_from_code(error);
                    return std::nullopt;
                }
                if (std::filesystem::is_directory(target_status)) {
                    return std::nullopt;
                }
            }
        }

        const auto candidate =
            std::filesystem::weakly_canonical(resolved, error);
        if (error) {
            detail = error_from_code(error);
            return std::nullopt;
        }
        if (!contains(root, candidate)) {
            return std::nullopt;
        }
        if (!allow_missing && !std::filesystem::exists(candidate, error)) {
            detail = error ? error_from_code(error) : kErrorNotFound;
            return std::nullopt;
        }
        if (error) {
            detail = error_from_code(error);
            return std::nullopt;
        }
        detail = kErrorOk;
        return candidate;
    } catch (...) {
        detail = kErrorInvalidPath;
        return std::nullopt;
    }
}

std::optional<CafeFilesystem::ResolvedPath> CafeFilesystem::resolve_content(
    std::string_view guest_path, bool allow_missing,
    int32_t& detail) const noexcept {
    if (guest_path.starts_with(kSharedSavePrefix) && save_root_ &&
        private_shared_files_enabled()) {
        const auto resource = guest_path.substr(kSharedSavePrefix.size());
        if (auto file = title_resource_file(*save_root_, resource, true, allow_missing)) {
            detail = kErrorOk;
            return ResolvedPath{*file, true};
        }
        detail = kErrorNotFound;
        return std::nullopt;
    }
    if (guest_path.starts_with(kSystemTitlePrefix)) {
        if (auto file = system_content_file(guest_path.substr(kSystemTitlePrefix.size()))) {
            detail = kErrorOk;
            return ResolvedPath{*file, false};
        }
    }
    const auto is_hex_word = [](std::string_view word) {
        return word.size() == 8 &&
               std::all_of(word.begin(), word.end(), [](unsigned char c) {
                   return std::isxdigit(c) != 0;
               });
    };
    const auto mark_unmounted_title_path =
        [this, guest_path, &detail, &is_hex_word](
            std::string_view root, std::string_view suffix) {
            if (!guest_path.starts_with(root)) {
                return false;
            }
            const auto title_path = guest_path.substr(root.size());
            const size_t resource_offset = 17 + suffix.size();
            if (title_path.size() >= resource_offset &&
                title_path[8] == '/' &&
                title_path.substr(17, suffix.size()) == suffix &&
                is_hex_word(title_path.substr(0, 8)) &&
                is_hex_word(title_path.substr(9, 8))) {
                const auto resource = title_path.substr(resource_offset);
                if (!invalid_relative(resource) &&
                    resource.find('\\') == std::string_view::npos) {
                    // An unavailable system file or shared save must not
                    // fall back to the normal game content directory.
                    detail = kErrorNotFound;
                    return true;
                }
            }
            detail = kErrorInvalidPath;
            return true;
        };
    if (mark_unmounted_title_path("/vol/storage_mlc01/sys/title/",
                                  "/content/") ||
        mark_unmounted_title_path("/vol/storage_mlc01/usr/save/",
                                  "/user/common/")) {
        return std::nullopt;
    }

    constexpr std::string_view prefix = "/vol/content";
    if (guest_path != prefix &&
        !(guest_path.size() > prefix.size() &&
          guest_path.substr(0, prefix.size()) == prefix &&
          guest_path[prefix.size()] == '/')) {
        detail = kErrorInvalidPath;
        return std::nullopt;
    }
    auto relative = guest_path.substr(prefix.size());
    while (!relative.empty() && relative.front() == '/') {
        relative.remove_prefix(1);
    }
    const auto resolve = [&](std::string_view name, int32_t& result) -> std::optional<ResolvedPath> {
        if (wua_) {
            return resolve_wua(name, result);
        }
        if (auto path = resolve_under(content_root_, name, allow_missing, result)) {
            return ResolvedPath{std::move(*path), false};
        }
        return std::nullopt;
    };
    // Color Splash's EU boot loader opens its language-prefixed BootBg path
    // before adding the language and BFRES suffix. The runtime's configured
    // UC language is English, so resolve that incomplete key to the matching
    // English asset when the exact path is absent.
    try {
        auto path = resolve(relative, detail);
        if (!path && !allow_missing && detail == kErrorNotFound &&
            relative.ends_with("EUR_")) {
            std::string localized{relative};
            localized += "en.bfres.lz";
            path = resolve(localized, detail);
            if (path && NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "FSLOCALIZED_FALLBACK source=%.*s target=%s\n",
                             static_cast<int>(relative.size()),
                             relative.data(), path->path.string().c_str());
            }
        }
        return path;
    } catch (...) {
        detail = kErrorInvalidPath;
        return std::nullopt;
    }
}

std::optional<std::string> CafeFilesystem::wua_relative(
    const std::filesystem::path& path) const {
    if (!wua_) {
        return std::nullopt;
    }
    const auto relative = path.lexically_relative(content_root_);
    if (relative.empty() || *relative.begin() == "..") {
        return std::nullopt;
    }
    return relative == "." ? std::string{"content"}
                           : "content/" + relative.generic_string();
}

std::optional<CafeFilesystem::ResolvedPath> CafeFilesystem::resolve_wua(
    std::string_view relative, int32_t& detail) const {
    detail = kErrorInvalidPath;
    if (invalid_relative(relative)) {
        return std::nullopt;
    }
    std::string normalized{relative};
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    if (invalid_relative(normalized)) {
        return std::nullopt;
    }
    std::string canonical;
    const std::string member = normalized.empty() ? "content" : "content/" + normalized;
    if (!wua_->find(member, &canonical)) {
        detail = kErrorNotFound;
        // Report NotDir when the lookup walks through a file, as the folder
        // backend does. The archive reader only reports an unresolved path.
        const auto path = std::filesystem::path{normalized};
        std::string prefix = "content";
        for (const auto& part : path) {
            if (part.empty() || part == ".") {
                continue;
            }
            prefix += "/" + part.generic_string();
            const auto ancestor = wua_->find(prefix);
            if (!ancestor) {
                break;
            }
            if (!ancestor->is_dir) {
                detail = kErrorNotDir;
                break;
            }
        }
        return std::nullopt;
    }
    detail = kErrorOk;
    auto path = content_root_;
    if (canonical.size() > 8) {
        path /= canonical.substr(8);
    }
    return ResolvedPath{std::move(path), false};
}

std::optional<std::filesystem::path> CafeFilesystem::resolve_content_path(
    std::string_view guest_path) const noexcept {
    int32_t detail{};
    const auto resolved = resolve_content(guest_path, false, detail);
    return resolved ? std::optional{resolved->path} : std::nullopt;
}

std::optional<std::filesystem::path> CafeFilesystem::save_slot(
    uint8_t slot, int32_t& detail) const {
    if (!save_root_) {
        detail = kErrorNotFound;
        return std::nullopt;
    }
    if (save_journal_) {
        const auto workspace = save_journal_->workspace(save_quota_name(slot));
        if (!workspace) {
            detail = kErrorNotFound;
            return std::nullopt;
        }
        if (!contains(*save_root_, *workspace)) {
            detail = kErrorInvalidPath;
            return std::nullopt;
        }
        detail = kErrorOk;
        return workspace;
    }
    std::error_code error;
    const auto lexical =
        *save_root_ / ("slot-" + std::to_string(slot));
    const auto link_status = std::filesystem::symlink_status(lexical, error);
    if (!error && std::filesystem::is_symlink(link_status)) {
        detail = kErrorInvalidPath;
        return std::nullopt;
    }
    if (error == std::errc::no_such_file_or_directory) {
        error.clear();
    }
    const auto candidate =
        std::filesystem::weakly_canonical(lexical, error);
    if (error) {
        detail = error_from_code(error);
        return std::nullopt;
    }
    if (!contains(*save_root_, candidate)) {
        detail = kErrorInvalidPath;
        return std::nullopt;
    }
    detail = kErrorOk;
    return candidate;
}

std::string CafeFilesystem::save_quota_name(uint8_t slot) {
    return "account-" + std::to_string(slot);
}

std::optional<CafeFilesystem::ResolvedPath> CafeFilesystem::resolve_save(
    uint8_t slot, std::string_view guest_path, bool allow_missing,
    int32_t& detail) const noexcept {
    if (!save_initialized_) {
        detail = save_root_ ? kErrorNotInit : kErrorNotFound;
        return std::nullopt;
    }
    try {
        const auto root = save_slot(slot, detail);
        if (!root) {
            return std::nullopt;
        }
        std::error_code error;
        if (!std::filesystem::is_directory(*root, error)) {
            detail = error ? error_from_code(error) : kErrorNotFound;
            return std::nullopt;
        }
        const auto path = resolve_under(*root, guest_path, allow_missing,
                                        detail);
        if (!path) {
            return std::nullopt;
        }
        return ResolvedPath{*path, true};
    } catch (...) {
        detail = kErrorInvalidPath;
        return std::nullopt;
    }
}

std::optional<std::string> CafeFilesystem::guest_string(
    uint32_t address, uint32_t limit, uint32_t pc) const {
    if (address == 0) {
        return std::nullopt;
    }
    std::string value;
    value.reserve(limit);
    for (uint32_t index = 0; index < limit; ++index) {
        const auto byte = memory_.read8(address + index, pc);
        if (byte == 0) {
            return value;
        }
        value.push_back(static_cast<char>(byte));
    }
    return std::nullopt;
}

void CafeFilesystem::write_stat(uint32_t address,
                                const std::filesystem::path& path,
                                bool writable, uint32_t pc) {
    if (!writable) {
        if (const auto member = wua_relative(path)) {
            DirectoryEntry entry;
            const auto node = wua_->find(*member);
            entry.mode = node && node->is_dir ? 0555U : 0444U;
            if (node) {
                entry.flags = node->is_dir ? kStatDirectory : kStatFile;
                entry.size = static_cast<uint32_t>(std::min<uint64_t>(
                    node->size, std::numeric_limits<uint32_t>::max()));
                if (!node->is_dir && !g_stat_raw_lz &&
                    path.filename().string().ends_with(".bfres.lz")) {
                    if (auto buffer = wua_->open_file(*member)) {
                        std::istream input(buffer.get());
                        if (const auto decoded = pmcs_bfres_lz_size(input)) {
                            entry.size = *decoded;
                        }
                    }
                }
            }
            write_stat(address, entry, pc);
            return;
        }
    }
    for (uint32_t offset = 0; offset < kStatSize; ++offset) {
        abi::write_u8(memory_, address, offset, 0, pc);
    }
    std::error_code error;
    const auto link_status = std::filesystem::symlink_status(path, error);
    const bool link = !error && std::filesystem::is_symlink(link_status);
    const auto status = std::filesystem::status(path, error);
    const bool directory = !error && std::filesystem::is_directory(status);
    const bool file = !error && std::filesystem::is_regular_file(status);
    uint32_t flags = directory ? kStatDirectory : (file ? kStatFile : 0);
    if (link) {
        flags |= kStatLink;
    }
    uint32_t size{};
    if (file) {
        if (const auto decoded_size = g_stat_raw_lz ? std::nullopt : pmcs_bfres_lz_size(path)) {
            size = *decoded_size;
        } else {
            const auto host_size = std::filesystem::file_size(path, error);
            if (!error) {
                size = static_cast<uint32_t>(std::min<uintmax_t>(
                    host_size, std::numeric_limits<uint32_t>::max()));
            }
        }
    }
    abi::write_u32(memory_, address, 0x00, flags, pc);
    abi::write_u32(memory_, address, 0x04,
                   directory ? (writable ? 0777U : 0555U)
                             : (writable ? 0666U : 0444U),
                   pc);
    abi::write_u32(memory_, address, 0x10, size, pc);
    abi::write_u32(memory_, address, 0x14, size, pc);
}

void CafeFilesystem::write_stat(uint32_t address,
                                const DirectoryEntry& entry, uint32_t pc) {
    for (uint32_t offset = 0; offset < kStatSize; ++offset) {
        abi::write_u8(memory_, address, offset, 0, pc);
    }
    abi::write_u32(memory_, address, 0x00, entry.flags, pc);
    abi::write_u32(memory_, address, 0x04, entry.mode, pc);
    abi::write_u32(memory_, address, 0x10, entry.size, pc);
    abi::write_u32(memory_, address, 0x14, entry.size, pc);
}

void CafeFilesystem::write_directory_entry(uint32_t address,
                                           const DirectoryEntry& entry,
                                           uint32_t pc) {
    for (uint32_t offset = 0; offset < kDirectoryEntrySize; ++offset) {
        abi::write_u8(memory_, address, offset, 0, pc);
    }
    write_stat(address, entry, pc);
    const auto length = std::min<size_t>(entry.name.size(), 255);
    for (size_t index = 0; index < length; ++index) {
        abi::write_u8(memory_, address, 0x64 + static_cast<uint32_t>(index),
                      static_cast<uint8_t>(entry.name[index]), pc);
    }
}

std::optional<std::vector<CafeFilesystem::DirectoryEntry>>
CafeFilesystem::snapshot_directory(const std::filesystem::path& path,
                                   bool writable, int32_t& detail) const {
    if (!writable) {
        if (const auto member = wua_relative(path)) {
            const auto node = wua_->find(*member);
            const auto listing = node && node->is_dir ? wua_->list(*member) : std::nullopt;
            if (!listing) {
                detail = kErrorNotDir;
                return std::nullopt;
            }
            std::vector<DirectoryEntry> entries;
            entries.reserve(listing->size());
            for (const auto& item : *listing) {
                entries.push_back({
                    item.name.substr(0, 255),
                    item.is_dir ? kStatDirectory : kStatFile,
                    item.is_dir ? 0555U : 0444U,
                    static_cast<uint32_t>(std::min<uint64_t>(
                        item.size, std::numeric_limits<uint32_t>::max())),
                });
            }
            detail = kErrorOk;
            return entries;
        }
    }
    std::error_code error;
    if (!std::filesystem::is_directory(path, error)) {
        detail = error ? error_from_code(error) : kErrorNotDir;
        return std::nullopt;
    }
    std::vector<DirectoryEntry> entries;
    std::filesystem::directory_iterator iterator(path, error);
    const std::filesystem::directory_iterator end;
    while (!error && iterator != end) {
        const auto entry_path = iterator->path();
        const auto link_status = iterator->symlink_status(error);
        if (error) {
            break;
        }
        const bool link = std::filesystem::is_symlink(link_status);
        const auto status = iterator->status(error);
        if (error) {
            break;
        }
        if (link && std::filesystem::is_directory(status)) {
            iterator.increment(error);
            continue;
        }
        const auto canonical = std::filesystem::weakly_canonical(entry_path,
                                                                  error);
        const auto& namespace_root = writable ? *save_root_ : content_root_;
        if (error || !contains(namespace_root, canonical)) {
            error.clear();
            iterator.increment(error);
            continue;
        }
        DirectoryEntry entry;
        entry.name = entry_path.filename().string();
        if (entry.name.size() > 255) {
            entry.name.resize(255);
        }
        if (std::filesystem::is_directory(status)) {
            entry.flags = kStatDirectory;
            entry.mode = writable ? 0777U : 0555U;
        } else if (std::filesystem::is_regular_file(status)) {
            entry.flags = kStatFile;
            entry.mode = writable ? 0666U : 0444U;
            const auto host_size = iterator->file_size(error);
            if (error) {
                break;
            }
            entry.size = static_cast<uint32_t>(std::min<uintmax_t>(
                host_size, std::numeric_limits<uint32_t>::max()));
        } else {
            iterator.increment(error);
            continue;
        }
        if (link) {
            entry.flags |= kStatLink;
        }
        entries.push_back(std::move(entry));
        iterator.increment(error);
    }
    if (error) {
        detail = error_from_code(error);
        return std::nullopt;
    }
    std::sort(entries.begin(), entries.end(),
              [](const auto& left, const auto& right) {
                  return left.name < right.name;
              });
    detail = kErrorOk;
    return entries;
}

int32_t CafeFilesystem::finish(uint32_t client, int32_t detail,
                               uint32_t error_mask) {
    if (clients_.contains(client)) {
        last_errors_[client] = detail;
    }
    if (detail == kErrorOk) {
        return kStatusOk;
    }
    if (detail == kErrorEndDir) {
        return kStatusEnd;
    }
    if (detail == kErrorEndFile) {
        return kStatusOk;
    }
    struct Mapping {
        int32_t detail;
        uint32_t flag;
        int32_t status;
    };
    constexpr std::array mappings{
        Mapping{kErrorAlreadyOpen, kFlagAlreadyOpen, kStatusAlreadyOpen},
        Mapping{kErrorExists, kFlagExists, kStatusExists},
        Mapping{kErrorNotFound, kFlagNotFound, kStatusNotFound},
        Mapping{kErrorNotFile, kFlagNotFile, kStatusNotFile},
        Mapping{kErrorNotDir, kFlagNotDir, kStatusNotDir},
        Mapping{kErrorAccess, kFlagAccess, kStatusAccess},
        Mapping{kErrorPermission, kFlagPermission, kStatusPermission},
        Mapping{kErrorTooBig, kFlagTooBig, kStatusTooBig},
        Mapping{kErrorFull, kFlagFull, kStatusFull},
        Mapping{kErrorUnsupported, kFlagUnsupported, kStatusUnsupported},
    };
    const auto mapping = std::find_if(
        mappings.begin(), mappings.end(),
        [detail](const auto& candidate) { return candidate.detail == detail; });
    if (mapping != mappings.end() && (error_mask & mapping->flag) != 0) {
        return mapping->status;
    }
    return kStatusFatal;
}

int32_t CafeFilesystem::success(uint32_t client, int32_t result) {
    if (clients_.contains(client)) {
        last_errors_[client] = kErrorOk;
    }
    return result;
}

std::optional<int32_t> CafeFilesystem::command_failure(
    uint32_t client, uint32_t command, uint32_t error_mask) {
    if (!fs_initialized_) {
        return finish(client, kErrorNotInit, error_mask);
    }
    if (client == 0 || !clients_.contains(client)) {
        return kStatusFatal;
    }
    if (command == 0 || !commands_.contains(command)) {
        return finish(client, kErrorInvalidParam, error_mask);
    }
    return std::nullopt;
}

uint32_t CafeFilesystem::allocate_handle() {
    if (next_handle_ == 0) {
        return 0;
    }
    return next_handle_++;
}

void CafeFilesystem::close_client_handles(uint32_t client) {
    std::erase_if(files_, [client](const auto& item) {
        return item.second.client == client;
    });
    std::erase_if(directories_, [client](const auto& item) {
        return item.second.client == client;
    });
}

bool CafeFilesystem::has_open_save_handles(std::string_view quota) const {
    if (std::any_of(files_.begin(), files_.end(), [quota](const auto& item) {
            return item.second.save_quota == quota;
        })) {
        return true;
    }
    return std::any_of(directories_.begin(), directories_.end(),
                       [quota](const auto& item) {
                           return item.second.save_quota == quota;
                       });
}

int32_t CafeFilesystem::flush_save_quota(uint32_t client, uint8_t slot,
                                         uint32_t error_mask) {
    int32_t detail{};
    if (!resolve_save(slot, "", false, detail)) {
        return finish(client, detail, error_mask);
    }
    if (!save_journal_) {
        return success(client);
    }

    const auto quota = save_quota_name(slot);
    std::vector<std::filesystem::path> open_writable_files;
    for (auto& [handle, file] : files_) {
        (void)handle;
        if (file.save_quota != quota || !file.write) {
            continue;
        }
        errno = 0;
        file.stream.clear();
        file.stream.flush();
        if (file.stream.fail()) {
            return finish(client,
                          errno == ENOSPC ? kErrorFull : kErrorAccess,
                          error_mask);
        }
        open_writable_files.push_back(file.path);
    }
    const auto error = save_journal_->commit(quota, open_writable_files);
    return error ? finish(client, error_from_code(error), error_mask)
                 : success(client);
}

int32_t CafeFilesystem::open_file(
    uint32_t client, uint32_t command, std::string_view guest_path,
    std::string_view mode, uint32_t output_handle, uint32_t error_mask,
    bool save, uint8_t slot, uint32_t pc) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    if (output_handle == 0) {
        return finish(client, kErrorInvalidBuffer, error_mask);
    }
    const auto parsed = parse_mode(mode);
    if (!parsed) {
        return finish(client, kErrorInvalidParam, error_mask);
    }
    const bool shared = !save && guest_path.starts_with(kSharedSavePrefix) &&
                        save_root_ && private_shared_files_enabled();
    if (!save && parsed->write && !shared) {
        return finish(client, kErrorPermission, error_mask);
    }
    int32_t detail{};
    const auto resolved = save
                              ? resolve_save(slot, guest_path, parsed->create,
                                             detail)
                              : resolve_content(guest_path, shared && parsed->create, detail);
    if (!resolved) {
        return finish(client, detail, error_mask);
    }
    if (parsed->write && !resolved->writable) {
        return finish(client, kErrorPermission, error_mask);
    }
    if (!save && !shared) {
        if (const auto member = wua_relative(resolved->path)) {
            const auto node = wua_->find(*member);
            if (!node) {
                return finish(client, kErrorNotFound, error_mask);
            }
            if (node->is_dir) {
                return finish(client, kErrorNotFile, error_mask);
            }
            File file;
            file.client = client;
            file.path = resolved->path;
            file.read = true;
            file.wua_buf = wua_->open_file(*member);
            if (!file.wua_buf) {
                return finish(client, kErrorNotFound, error_mask);
            }
            if (!guest_path.ends_with(".lz") &&
                file.path.filename().string().ends_with(".bfres.lz")) {
                std::istream input(file.wua_buf.get());
                if (auto decoded = decode_pmcs_bfres_lz(input)) {
                    file.decoded_contents = std::move(*decoded);
                }
            }
            const auto handle = allocate_handle();
            if (handle == 0) {
                return finish(client, kErrorOutOfResources, error_mask);
            }
            abi::write_u32(memory_, output_handle, 0, handle, pc);
            auto& stored = files_.emplace(handle, std::move(file)).first->second;
            static_cast<std::ios&>(stored.stream).rdbuf(stored.wua_buf.get());
            return success(client);
        }
    }
    std::error_code error;
    const auto status = std::filesystem::status(resolved->path, error);
    if (error && error != std::errc::no_such_file_or_directory) {
        return finish(client, error_from_code(error), error_mask);
    }
    if (!error && std::filesystem::is_directory(status)) {
        return finish(client, kErrorNotFile, error_mask);
    }
    if (!parsed->create && (error || !std::filesystem::exists(status))) {
        return finish(client, kErrorNotFound, error_mask);
    }
    if (parsed->create) {
        const auto parent = resolved->path.parent_path();
        if (!std::filesystem::is_directory(parent, error)) {
            return finish(client, error ? error_from_code(error) : kErrorNotDir,
                          error_mask);
        }
        const auto canonical_parent = std::filesystem::weakly_canonical(
            parent, error);
        const auto& root = (save || shared) ? *save_root_ : content_root_;
        if (error || !contains(root, canonical_parent)) {
            return finish(client, kErrorInvalidPath, error_mask);
        }
    }
    abi::write_u32(memory_, output_handle, 0, 0, pc);

    auto flags = std::ios::binary;
    if (parsed->read) {
        flags |= std::ios::in;
    }
    if (parsed->write) {
        flags |= std::ios::out;
    }
    if (parsed->truncate) {
        flags |= std::ios::trunc;
    }
    if (parsed->append) {
        flags |= std::ios::app;
    }
    File file;
    file.client = client;
    file.path = resolved->path;
    file.read = parsed->read;
    file.write = parsed->write;
    file.append = parsed->append;
    file.namespace_writable = resolved->writable;
    if (save) {
        file.save_quota = save_quota_name(slot);
    }
    file.stream.open(file.path, flags);
    if (!file.stream.is_open()) {
        return finish(client, errno == EACCES ? kErrorPermission
                                              : kErrorNotFound,
                      error_mask);
    }
    if (parsed->read && !guest_path.ends_with(".lz") &&
        file.path.filename().string().ends_with(".bfres.lz")) {
        if (auto decoded = decode_pmcs_bfres_lz(file.path)) {
            file.decoded_contents = std::move(*decoded);
            if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
                std::fprintf(stderr,
                             "FSDECODE_ALIAS guest=%.*s physical=%s size=%zu\n",
                             static_cast<int>(guest_path.size()),
                             guest_path.data(), file.path.string().c_str(),
                             file.decoded_contents.size());
            }
        }
    }
    if (parsed->append && !parsed->read) {
        file.stream.seekp(0, std::ios::end);
        const auto end = file.stream.tellp();
        file.position = end < 0 ? 0 : static_cast<uint64_t>(end);
    }
    const auto handle = allocate_handle();
    if (handle == 0) {
        return finish(client, kErrorOutOfResources, error_mask);
    }
    abi::write_u32(memory_, output_handle, 0, handle, pc);
    files_.emplace(handle, std::move(file));
    return success(client);
}

int32_t CafeFilesystem::open_directory(
    uint32_t client, uint32_t command, std::string_view guest_path,
    uint32_t output_handle, uint32_t error_mask, bool save, uint8_t slot,
    uint32_t pc) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    if (output_handle == 0) {
        return finish(client, kErrorInvalidBuffer, error_mask);
    }
    int32_t detail{};
    const auto resolved = save ? resolve_save(slot, guest_path, false, detail)
                               : resolve_content(guest_path, false, detail);
    if (!resolved) {
        return finish(client, detail, error_mask);
    }
    auto entries = snapshot_directory(resolved->path, resolved->writable,
                                      detail);
    if (!entries) {
        return finish(client, detail, error_mask);
    }
    const auto handle = allocate_handle();
    if (handle == 0) {
        return finish(client, kErrorOutOfResources, error_mask);
    }
    abi::write_u32(memory_, output_handle, 0, handle, pc);
    directories_.emplace(
        handle, Directory{client, std::move(*entries), 0,
                          save ? save_quota_name(slot) : std::string{}});
    return success(client);
}

int32_t CafeFilesystem::stat_file(uint32_t client, uint32_t command,
                                  uint32_t handle, uint32_t output,
                                  uint32_t error_mask, uint32_t pc) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    const auto file = files_.find(handle);
    if (file == files_.end() || file->second.client != client) {
        return finish(client, kErrorInvalidFile, error_mask);
    }
    if (output == 0) {
        return finish(client, kErrorInvalidBuffer, error_mask);
    }
    g_stat_raw_lz = file->second.decoded_contents.empty();
    write_stat(output, file->second.path,
               file->second.namespace_writable, pc);
    g_stat_raw_lz = false;
    return success(client);
}

int32_t CafeFilesystem::stat_path(uint32_t client, uint32_t command,
                                  uint32_t path_address, uint32_t output,
                                  uint32_t error_mask, uint32_t pc) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    const auto path = guest_string(path_address, kPathLimit, pc);
    if (!path || output == 0) {
        return finish(client, path ? kErrorInvalidBuffer : kErrorInvalidPath,
                      error_mask);
    }
    int32_t detail{};
    const auto resolved = resolve_content(*path, false, detail);
    if (!resolved) {
        return finish(client, detail, error_mask);
    }
    g_stat_raw_lz = path->ends_with(".lz");
    write_stat(output, resolved->path, resolved->writable, pc);
    g_stat_raw_lz = false;
    return success(client);
}

int32_t CafeFilesystem::read_file(uint32_t client, uint32_t command,
                                  uint32_t destination,
                                  uint32_t element_size,
                                  uint32_t element_count, uint32_t handle,
                                  uint32_t error_mask, uint32_t pc) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    const auto found = files_.find(handle);
    if (found == files_.end() || found->second.client != client) {
        return finish(client, kErrorInvalidFile, error_mask);
    }
    auto& file = found->second;
    if (!file.read) {
        return finish(client, kErrorPermission, error_mask);
    }
    const uint64_t total =
        static_cast<uint64_t>(element_size) * element_count;
    if (element_size == 0 || total == 0) {
        return success(client);
    }
    if (destination == 0 || total > std::numeric_limits<uint32_t>::max()) {
        return finish(client, kErrorInvalidBuffer, error_mask);
    }
    memory_.validate_range(destination, static_cast<uint32_t>(total), pc,
                           MemoryAccess::write);

    static uint32_t trace_count = 0;
    const bool trace_read = NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr &&
                            trace_count++ < 128;
    const uint64_t trace_position = file.position;
    uint64_t transferred{};
    if (!file.decoded_contents.empty()) {
        const uint64_t available =
            file.position < file.decoded_contents.size()
                ? file.decoded_contents.size() - file.position
                : 0;
        transferred = std::min(total, available);
        for (uint64_t index = 0; index < transferred; ++index) {
            memory_.write8(
                destination + static_cast<uint32_t>(index),
                file.decoded_contents[static_cast<size_t>(file.position +
                                                           index)],
                pc);
        }
    } else {
        file.stream.clear();
        file.stream.seekg(static_cast<std::streamoff>(file.position),
                          std::ios::beg);
        if (file.stream.fail()) {
            return finish(client, kErrorOutOfRange, error_mask);
        }
        std::array<char, 4096> bytes{};
        while (transferred < total) {
            const auto amount = static_cast<std::streamsize>(
                std::min<uint64_t>(bytes.size(), total - transferred));
            file.stream.read(bytes.data(), amount);
            const auto read = file.stream.gcount();
            for (std::streamsize index = 0; index < read; ++index) {
                memory_.write8(
                    destination +
                        static_cast<uint32_t>(transferred + index),
                    static_cast<uint8_t>(bytes[index]), pc);
            }
            transferred += static_cast<uint64_t>(read);
            if (read != amount) {
                break;
            }
        }
    }
    file.position += transferred;
    file.stream.clear();
    if (trace_read || file.path.filename() == "Mask_HP.bfres.lz") {
        std::fprintf(stderr,
                     "FSREAD path=%s pos=%llu requested=%llu "
                     "transferred=%llu buffer=%08X\n",
                     file.path.string().c_str(),
                     static_cast<unsigned long long>(trace_position),
                     static_cast<unsigned long long>(total),
                     static_cast<unsigned long long>(transferred),
                     destination);
        if (file.path.filename() == "Mask_HP.bfres.lz") {
            std::fprintf(stderr,
                         "FSREAD_MASK_HP_DETAIL api=FSReadFile src=%s "
                         "pos=%llu bytes=%llu dest=%08X first=%08X\n",
                         file.decoded_contents.empty() ? "raw" : "decoded",
                         static_cast<unsigned long long>(trace_position),
                         static_cast<unsigned long long>(transferred),
                         destination, memory_.read32(destination, pc));
        }
    }
    if (transferred == 0) {
        finish(client, kErrorEndFile, error_mask);
        return kStatusOk;
    }
    return success(client,
                   static_cast<int32_t>(transferred / element_size));
}

int32_t CafeFilesystem::read_file_with_pos(
    uint32_t client, uint32_t command, uint32_t destination,
    uint32_t element_size, uint32_t element_count, uint32_t position,
    uint32_t handle, uint32_t error_mask, uint32_t pc) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    const auto found = files_.find(handle);
    if (found == files_.end() || found->second.client != client) {
        return finish(client, kErrorInvalidFile, error_mask);
    }
    auto& file = found->second;
    if (!file.read) {
        return finish(client, kErrorPermission, error_mask);
    }
    const uint64_t total =
        static_cast<uint64_t>(element_size) * element_count;
    if (element_size == 0 || total == 0) {
        return success(client);
    }
    if (destination == 0 || total > std::numeric_limits<uint32_t>::max() ||
        total - 1 > std::numeric_limits<uint32_t>::max() - destination) {
        return finish(client, kErrorInvalidBuffer, error_mask);
    }
    memory_.validate_range(destination, static_cast<uint32_t>(total), pc,
                           MemoryAccess::write);

    static uint32_t trace_count = 0;
    const bool trace_read = NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr &&
                            trace_count++ < 128;
    uint64_t transferred{};
    file.stream.clear();
    file.stream.seekg(static_cast<std::streamoff>(position), std::ios::beg);
    if (file.stream.fail()) {
        return finish(client, kErrorOutOfRange, error_mask);
    }
    std::array<char, 4096> bytes{};
    while (transferred < total) {
        const auto amount = static_cast<std::streamsize>(
            std::min<uint64_t>(bytes.size(), total - transferred));
        file.stream.read(bytes.data(), amount);
        const auto read = file.stream.gcount();
        for (std::streamsize index = 0; index < read; ++index) {
            memory_.write8(destination + static_cast<uint32_t>(transferred +
                                                               index),
                           static_cast<uint8_t>(bytes[index]), pc);
        }
        transferred += static_cast<uint64_t>(read);
        if (read != amount) {
            break;
        }
    }
    file.position = static_cast<uint64_t>(position) + transferred;
    file.stream.clear();
    if (trace_read || file.path.filename() == "Mask_HP.bfres.lz") {
        std::fprintf(stderr,
                     "FSREAD path=%s pos=%u requested=%llu "
                     "transferred=%llu buffer=%08X\n",
                     file.path.string().c_str(), position,
                     static_cast<unsigned long long>(total),
                     static_cast<unsigned long long>(transferred),
                     destination);
        if (file.path.filename() == "Mask_HP.bfres.lz") {
            std::fprintf(stderr,
                         "FSREAD_MASK_HP_DETAIL api=FSReadFileWithPos "
                         "src=raw pos=%u bytes=%llu dest=%08X first=%08X\n",
                         position, static_cast<unsigned long long>(transferred),
                         destination, memory_.read32(destination, pc));
            if (transferred >= 0x20) {
                std::fprintf(stderr, "FSREAD_MASK_HP_SAMPLE");
                for (uint32_t offset = 0; offset < 0x20; offset += 4) {
                    std::fprintf(stderr, " %08X:%08X", destination + offset,
                                 memory_.read32(destination + offset, pc));
                }
                std::fputc('\n', stderr);
            }
        }
    }
    if (transferred == 0) {
        finish(client, kErrorEndFile, error_mask);
        return kStatusOk;
    }
    return success(client,
                   static_cast<int32_t>(transferred / element_size));
}

int32_t CafeFilesystem::close_file(uint32_t client, uint32_t command,
                                   uint32_t handle,
                                   uint32_t error_mask) {
    if (const auto failure = command_failure(client, command, error_mask)) {
        return *failure;
    }
    const auto file = files_.find(handle);
    if (file == files_.end() || file->second.client != client) {
        return finish(client, kErrorInvalidFile, error_mask);
    }
    files_.erase(file);
    return success(client);
}

std::optional<CafeFilesystem::AsyncDispatch> CafeFilesystem::prepare_async(
    CPUContext& cpu, uint32_t client, uint32_t command,
    uint32_t error_mask, uint32_t async_data) {
    const auto fail = [this, &cpu, client, error_mask](int32_t detail) {
        cpu.gpr[3] = as_guest(finish(client, detail, error_mask));
        return std::optional<AsyncDispatch>{};
    };
    if (const auto failure = command_failure(client, command, error_mask)) {
        cpu.gpr[3] = as_guest(*failure);
        return std::nullopt;
    }
    if (async_data == 0) {
        return fail(kErrorInvalidParam);
    }
    memory_.validate_range(async_data, 12, cpu.pc, MemoryAccess::read);
    const uint32_t callback = memory_.read32(async_data, cpu.pc);
    const uint32_t parameter = memory_.read32(async_data + 4, cpu.pc);
    const uint32_t message_queue = memory_.read32(async_data + 8, cpu.pc);
    if ((callback == 0) == (message_queue == 0)) {
        return fail(kErrorInvalidParam);
    }
    if (callback == 0) {
        // The callback path is used first by Mario Party 10. Queue delivery
        // needs OSMessageQueue support and must fail before doing file I/O.
        return fail(kErrorUnsupported);
    }
    if (machine_ == nullptr) {
        return fail(kErrorUnsupported);
    }
    if ((callback & 3u) != 0) {
        throw GuestFault("invalid FS async callback", callback, 4, cpu.pc,
                         MemoryAccess::execute);
    }
    if (!image_.imports.contains(callback)) {
        memory_.validate(callback, 4, cpu.pc, MemoryAccess::execute);
    }

    const uint32_t caller_stack = cpu.gpr[1];
    if (caller_stack < 0x40u) {
        return fail(kErrorInvalidBuffer);
    }
    const uint32_t callback_stack =
        (caller_stack - 0x40u) & ~uint32_t{0xFu};
    memory_.validate_range(callback_stack, caller_stack - callback_stack,
                           cpu.pc, MemoryAccess::write);

    const uint64_t command_body =
        (static_cast<uint64_t>(command) + 0x3Fu) & ~uint64_t{0x3F};
    const uint64_t result_address = command_body + kFsAsyncResultOffset;
    if (result_address + kFsAsyncResultSize > (uint64_t{1} << 32)) {
        return fail(kErrorInvalidBuffer);
    }
    memory_.validate_range(static_cast<uint32_t>(result_address),
                           kFsAsyncResultSize, cpu.pc, MemoryAccess::write);
    return AsyncDispatch{callback, parameter, message_queue,
                         static_cast<uint32_t>(result_address)};
}

HleAction CafeFilesystem::complete_async(
    CPUContext& cpu, uint32_t client, uint32_t command, int32_t status,
    const AsyncDispatch& dispatch) {
    const uint32_t result = dispatch.result_address;
    memory_.write32(result, dispatch.callback, cpu.pc);
    memory_.write32(result + 4, dispatch.parameter, cpu.pc);
    memory_.write32(result + 8, dispatch.message_queue, cpu.pc);
    memory_.write32(result + 0x0C, result, cpu.pc);
    memory_.write32(result + 0x10, client, cpu.pc);
    memory_.write32(result + 0x14, command, cpu.pc);
    memory_.write32(result + 0x18, kFsAsyncMessageType, cpu.pc);
    memory_.write32(result + 0x1C, client, cpu.pc);
    memory_.write32(result + 0x20, command, cpu.pc);
    memory_.write32(result + 0x24, static_cast<uint32_t>(status), cpu.pc);

    const std::array<uint32_t, 4> callback_arguments{
        client, command, static_cast<uint32_t>(status), dispatch.parameter};
    return machine_->invoke_guest_callback(
        cpu, dispatch.callback, callback_arguments,
        [](CPUContext& caller, GuestMemory&, const CPUContext&) {
            // FS*Async reports acceptance directly; the command status is
            // delivered in the callback and FSAsyncResult.
            caller.gpr[3] = static_cast<uint32_t>(kStatusOk);
            return HleAction::return_to_lr;
        });
}

void CafeFilesystem::register_handlers(CafeRuntime& runtime) {
    machine_ = runtime.machine();
    auto bind = [this, &runtime](std::string module, std::string symbol,
                                 auto operation) {
        runtime.register_handler(
            std::move(module), std::move(symbol),
            [this, operation = std::move(operation)](CPUContext& cpu,
                                                     GuestMemory&) {
                try {
                    cpu.gpr[3] = as_guest(operation(cpu));
                } catch (const GuestFault&) {
                    throw;
                } catch (...) {
                    const auto client = cpu.gpr[3];
                    if (clients_.contains(client)) {
                        last_errors_[client] = kErrorAccess;
                    }
                    cpu.gpr[3] = as_guest(kStatusFatal);
                }
                return HleAction::return_to_lr;
            });
    };

    bind("coreinit", "FSInit", [this](CPUContext&) {
        fs_initialized_ = true;
        return kStatusOk;
    });
    bind("coreinit", "FSShutdown", [this](CPUContext&) {
        files_.clear();
        directories_.clear();
        clients_.clear();
        current_directories_.clear();
        commands_.clear();
        command_priorities_.clear();
        last_errors_.clear();
        notifications_.clear();
        fs_initialized_ = false;
        save_initialized_ = false;
        return kStatusOk;
    });
    bind("coreinit", "FSAddClient", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[4];
        if (!fs_initialized_) {
            return kStatusFatal;
        }
        if (client == 0) {
            return kStatusFatal;
        }
        if (clients_.contains(client)) {
            return finish(client, kErrorAlreadyOpen, mask);
        }
        clients_.insert(client);
        current_directories_[client] = "/vol/content";
        last_errors_[client] = kErrorOk;
        return kStatusOk;
    });
    bind("coreinit", "FSDelClient", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        if (!fs_initialized_ || !clients_.contains(client)) {
            return kStatusFatal;
        }
        close_client_handles(client);
        clients_.erase(client);
        current_directories_.erase(client);
        last_errors_.erase(client);
        notifications_.erase(client);
        return kStatusOk;
    });
    bind("coreinit", "FSInitCmdBlock", [this](CPUContext& cpu) {
        if (fs_initialized_ && cpu.gpr[3] != 0) {
            commands_.insert(cpu.gpr[3]);
            command_priorities_[cpu.gpr[3]] = 16;
        }
        return kStatusOk;
    });
    bind("coreinit", "FSSetCmdPriority", [this](CPUContext& cpu) {
        if (!fs_initialized_ || !commands_.contains(cpu.gpr[3])) {
            return kStatusFatal;
        }
        command_priorities_[cpu.gpr[3]] = cpu.gpr[4];
        return kStatusOk;
    });
    bind("coreinit", "FSSetStateChangeNotification",
         [this](CPUContext& cpu) {
             const auto client = cpu.gpr[3];
             const auto address = cpu.gpr[4];
             if (fs_initialized_ && clients_.contains(client) && address != 0) {
                 notifications_[client] = {
                     abi::read_u32(memory_, address, 0, cpu.pc),
                     abi::read_u32(memory_, address, 4, cpu.pc),
                     abi::read_u32(memory_, address, 8, cpu.pc)};
             }
             return kStatusOk;
         });
    bind("coreinit", "FSChangeDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!path) {
            return finish(client, kErrorInvalidPath, mask);
        }
        int32_t detail{};
        const auto resolved = resolve_content(*path, false, detail);
        if (!resolved) {
            return finish(client, detail, mask);
        }
        std::error_code error;
        if (const auto member = wua_relative(resolved->path)) {
            const auto node = wua_->find(*member);
            if (!node || !node->is_dir) {
                return finish(client, kErrorNotDir, mask);
            }
        } else if (!std::filesystem::is_directory(resolved->path, error)) {
            return finish(client, error ? error_from_code(error)
                                        : kErrorNotDir,
                          mask);
        }
        current_directories_[client] = *path;
        return success(client);
    });
    bind("coreinit", "FSGetCwd", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto found = current_directories_.find(client);
        const std::string_view cwd = found == current_directories_.end()
                                         ? std::string_view{"/vol/content"}
                                         : std::string_view{found->second};
        if (cpu.gpr[5] == 0 || cpu.gpr[6] <= cwd.size()) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        for (size_t index = 0; index < cwd.size(); ++index) {
            memory_.write8(cpu.gpr[5] + static_cast<uint32_t>(index),
                           static_cast<uint8_t>(cwd[index]), cpu.pc);
        }
        memory_.write8(cpu.gpr[5] + static_cast<uint32_t>(cwd.size()), 0,
                       cpu.pc);
        return success(client);
    });
    bind("coreinit", "FSGetLastError", [this](CPUContext& cpu) {
        if (!fs_initialized_) {
            return kErrorNotInit;
        }
        const auto error = last_errors_.find(cpu.gpr[3]);
        return error == last_errors_.end() ? kErrorInvalidClient
                                           : error->second;
    });
    bind("coreinit", "FSGetLastErrorCodeForViewer",
         [this](CPUContext& cpu) {
             if (!fs_initialized_) {
                 return kErrorNotInit;
             }
             const auto error = last_errors_.find(cpu.gpr[3]);
             return error == last_errors_.end() ? kErrorInvalidClient
                                                : error->second;
         });
    bind("coreinit", "FSGetVolumeState", [this](CPUContext& cpu) {
        return fs_initialized_ && clients_.contains(cpu.gpr[3]) ? 1 : 11;
    });
    bind("coreinit", "FSGetStat", [this](CPUContext& cpu) {
        return stat_path(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6],
                         cpu.gpr[7], cpu.pc);
    });
    runtime.register_handler(
        "coreinit", "FSGetStatAsync",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t client = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint32_t error_mask = cpu.gpr[7];
            try {
                const auto dispatch = prepare_async(
                    cpu, client, command, error_mask, cpu.gpr[8]);
                if (!dispatch) {
                    return HleAction::return_to_lr;
                }
                const int32_t status = stat_path(
                    client, command, cpu.gpr[5], cpu.gpr[6], error_mask,
                    cpu.pc);
                return complete_async(cpu, client, command, status,
                                      *dispatch);
            } catch (const GuestFault&) {
                throw;
            } catch (...) {
                if (clients_.contains(client)) {
                    last_errors_[client] = kErrorAccess;
                }
                cpu.gpr[3] = as_guest(kStatusFatal);
                return HleAction::return_to_lr;
            }
        });
    bind("coreinit", "FSOpenFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[8];
        const auto path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        const auto mode = guest_string(cpu.gpr[6], kModeLimit, cpu.pc);
        if (!path || !mode) {
            return finish(client, kErrorInvalidPath, mask);
        }
        const auto result =
            open_file(client, cpu.gpr[4], *path, *mode, cpu.gpr[7], mask,
                      false, 0, cpu.pc);
        if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
            std::fprintf(stderr,
                         "FSOPEN result=%d path=%s caller=%08X\n", result,
                         path->c_str(), cpu.lr);
            if (path->find("/dbg/scenes/A_Boot.txt") !=
                std::string::npos) {
                uint32_t frame = cpu.gpr[1];
                std::fprintf(stderr, "FSOPEN_DEBUG_STACK sp=%08X", frame);
                for (uint32_t depth = 0; depth < 4 && frame != 0; ++depth) {
                    try {
                        const uint32_t previous = memory_.read32(frame, cpu.pc);
                        const uint32_t saved_lr = memory_.read32(frame + 4,
                                                                 cpu.pc);
                        std::fprintf(stderr, " frame%u=%08X:%08X", depth,
                                     frame, saved_lr);
                        frame = previous;
                    } catch (const GuestFault&) {
                        break;
                    }
                }
                std::fprintf(stderr, "\n");
            }
        }
        return result;
    });
    runtime.register_handler(
        "coreinit", "FSOpenFileAsync",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t client = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint32_t error_mask = cpu.gpr[8];

            try {
                const auto dispatch = prepare_async(
                    cpu, client, command, error_mask, cpu.gpr[9]);
                if (!dispatch) {
                    return HleAction::return_to_lr;
                }
                const auto path =
                    guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
                const auto mode =
                    guest_string(cpu.gpr[6], kModeLimit, cpu.pc);
                if (!path || !mode) {
                    cpu.gpr[3] = as_guest(
                        finish(client, kErrorInvalidPath, error_mask));
                    return HleAction::return_to_lr;
                }
                // The synchronous host operation is the completion of this
                // asynchronous command. Save the exact FSAsyncResult layout
                // before tail-calling guest completion code.
                const int32_t status = open_file(
                    client, command, *path, *mode, cpu.gpr[7], error_mask,
                    false, 0, cpu.pc);
                return complete_async(cpu, client, command, status,
                                      *dispatch);
            } catch (const GuestFault&) {
                throw;
            } catch (...) {
                if (clients_.contains(client)) {
                    last_errors_[client] = kErrorAccess;
                }
                cpu.gpr[3] = as_guest(kStatusFatal);
                return HleAction::return_to_lr;
            }
        });
    bind("coreinit", "FSCloseFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        return close_file(client, cpu.gpr[4], cpu.gpr[5], mask);
    });
    runtime.register_handler(
        "coreinit", "FSCloseFileAsync",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t client = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint32_t error_mask = cpu.gpr[6];
            try {
                const auto dispatch = prepare_async(
                    cpu, client, command, error_mask, cpu.gpr[7]);
                if (!dispatch) {
                    return HleAction::return_to_lr;
                }
                const int32_t status = close_file(
                    client, command, cpu.gpr[5], error_mask);
                return complete_async(cpu, client, command, status,
                                      *dispatch);
            } catch (const GuestFault&) {
                throw;
            } catch (...) {
                if (clients_.contains(client)) {
                    last_errors_[client] = kErrorAccess;
                }
                cpu.gpr[3] = as_guest(kStatusFatal);
                return HleAction::return_to_lr;
            }
        });
    bind("coreinit", "FSGetStatFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        return stat_file(client, cpu.gpr[4], cpu.gpr[5], cpu.gpr[6], mask,
                         cpu.pc);
    });
    runtime.register_handler(
        "coreinit", "FSGetStatFileAsync",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t client = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint32_t error_mask = cpu.gpr[7];
            try {
                const auto dispatch = prepare_async(
                    cpu, client, command, error_mask, cpu.gpr[8]);
                if (!dispatch) {
                    return HleAction::return_to_lr;
                }
                const int32_t status = stat_file(
                    client, command, cpu.gpr[5], cpu.gpr[6], error_mask,
                    cpu.pc);
                return complete_async(cpu, client, command, status,
                                      *dispatch);
            } catch (const GuestFault&) {
                throw;
            } catch (...) {
                if (clients_.contains(client)) {
                    last_errors_[client] = kErrorAccess;
                }
                cpu.gpr[3] = as_guest(kStatusFatal);
                return HleAction::return_to_lr;
            }
        });
    bind("coreinit", "FSReadFile", [this](CPUContext& cpu) {
        return read_file(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5], cpu.gpr[6],
                         cpu.gpr[7], cpu.gpr[8], cpu.gpr[10], cpu.pc);
    });
    runtime.register_handler(
        "coreinit", "FSReadFileAsync",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t client = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint32_t error_mask = cpu.gpr[10];
            const uint64_t async_data_slot =
                static_cast<uint64_t>(cpu.gpr[1]) + 8;
            try {
                if (async_data_slot > std::numeric_limits<uint32_t>::max()) {
                    cpu.gpr[3] = as_guest(
                        finish(client, kErrorInvalidBuffer, error_mask));
                    return HleAction::return_to_lr;
                }
                const uint32_t async_data = memory_.read32(
                    static_cast<uint32_t>(async_data_slot), cpu.pc);
                const auto dispatch = prepare_async(
                    cpu, client, command, error_mask, async_data);
                if (!dispatch) {
                    return HleAction::return_to_lr;
                }
                const int32_t status =
                    cpu.gpr[9] == 0
                        ? read_file(client, command, cpu.gpr[5], cpu.gpr[6],
                                    cpu.gpr[7], cpu.gpr[8], error_mask,
                                    cpu.pc)
                        : finish(client, kErrorUnsupported, error_mask);
                return complete_async(cpu, client, command, status,
                                      *dispatch);
            } catch (const GuestFault&) {
                throw;
            } catch (...) {
                if (clients_.contains(client)) {
                    last_errors_[client] = kErrorAccess;
                }
                cpu.gpr[3] = as_guest(kStatusFatal);
                return HleAction::return_to_lr;
            }
        });
    runtime.register_handler(
        "coreinit", "FSReadFileWithPosAsync",
        [this](CPUContext& cpu, GuestMemory&) {
            const uint32_t client = cpu.gpr[3];
            const uint32_t command = cpu.gpr[4];
            const uint64_t stack_base = cpu.gpr[1];
            const uint64_t error_mask_slot = stack_base + 8;
            const uint64_t async_data_slot = stack_base + 12;
            if (error_mask_slot >
                std::numeric_limits<uint32_t>::max() - 3) {
                cpu.gpr[3] = as_guest(
                    finish(client, kErrorInvalidBuffer, 0));
                return HleAction::return_to_lr;
            }
            const uint32_t error_mask = memory_.read32(
                static_cast<uint32_t>(error_mask_slot), cpu.pc);
            try {
                if (async_data_slot >
                    std::numeric_limits<uint32_t>::max() - 3) {
                    cpu.gpr[3] = as_guest(finish(
                        client, kErrorInvalidBuffer, error_mask));
                    return HleAction::return_to_lr;
                }
                const uint32_t async_data = memory_.read32(
                    static_cast<uint32_t>(async_data_slot), cpu.pc);
                const auto dispatch = prepare_async(
                    cpu, client, command, error_mask, async_data);
                if (!dispatch) {
                    return HleAction::return_to_lr;
                }
                const int32_t status = read_file_with_pos(
                    client, command, cpu.gpr[5], cpu.gpr[6], cpu.gpr[7],
                    cpu.gpr[8], cpu.gpr[9], error_mask, cpu.pc);
                return complete_async(cpu, client, command, status,
                                      *dispatch);
            } catch (const GuestFault&) {
                throw;
            } catch (...) {
                if (clients_.contains(client)) {
                    last_errors_[client] = kErrorAccess;
                }
                cpu.gpr[3] = as_guest(kStatusFatal);
                return HleAction::return_to_lr;
            }
        });
    bind("coreinit", "FSReadFileWithPos", [this](CPUContext& cpu) {
        const uint64_t mask_address =
            static_cast<uint64_t>(cpu.gpr[1]) + 8;
        if (mask_address > std::numeric_limits<uint32_t>::max()) {
            return finish(cpu.gpr[3], kErrorInvalidBuffer, 0);
        }
        const auto mask = memory_.read32(static_cast<uint32_t>(mask_address),
                                         cpu.pc);
        return read_file_with_pos(cpu.gpr[3], cpu.gpr[4], cpu.gpr[5],
                                  cpu.gpr[6], cpu.gpr[7], cpu.gpr[8],
                                  cpu.gpr[9], mask, cpu.pc);
    });
    bind("coreinit", "FSWriteFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[10];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto found = files_.find(cpu.gpr[8]);
        if (found == files_.end() || found->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        auto& file = found->second;
        if (!file.write || !file.namespace_writable) {
            return finish(client, kErrorPermission, mask);
        }
        const uint64_t total = static_cast<uint64_t>(cpu.gpr[6]) * cpu.gpr[7];
        if (cpu.gpr[6] == 0 || total == 0) {
            return success(client);
        }
        if (cpu.gpr[5] == 0 ||
            total > std::numeric_limits<uint32_t>::max() ||
            total - 1 >
                std::numeric_limits<uint32_t>::max() - cpu.gpr[5]) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        for (uint64_t offset = 0; offset < total; ++offset) {
            memory_.read8(cpu.gpr[5] + static_cast<uint32_t>(offset), cpu.pc);
        }
        file.stream.clear();
        if (file.append) {
            file.stream.seekp(0, std::ios::end);
        } else {
            file.stream.seekp(static_cast<std::streamoff>(file.position),
                              std::ios::beg);
        }
        if (file.stream.fail()) {
            return finish(client, kErrorOutOfRange, mask);
        }
        std::array<char, 4096> bytes{};
        uint64_t transferred{};
        while (transferred < total) {
            const auto amount = static_cast<size_t>(
                std::min<uint64_t>(bytes.size(), total - transferred));
            for (size_t index = 0; index < amount; ++index) {
                bytes[index] = static_cast<char>(memory_.read8(
                    cpu.gpr[5] + static_cast<uint32_t>(transferred + index),
                    cpu.pc));
            }
            file.stream.write(bytes.data(),
                              static_cast<std::streamsize>(amount));
            if (file.stream.fail()) {
                return finish(client, kErrorAccess, mask);
            }
            transferred += amount;
        }
        errno = 0;
        file.stream.flush();
        if (file.stream.fail()) {
            return finish(client, errno == ENOSPC ? kErrorFull : kErrorAccess,
                          mask);
        }
        const auto position = file.stream.tellp();
        file.position = position < 0 ? file.position + transferred
                                     : static_cast<uint64_t>(position);
        return success(client,
                       static_cast<int32_t>(transferred / cpu.gpr[6]));
    });
    // Cemu's FSFlushQuota(client, command, path, errorMask) sends a
    // quota-journal flush for the supplied volume path. This runtime has no
    // shared MLC mount, so only paths in the configured private save tree can
    // flush writable streams. Read-only content paths are rejected, and
    // unmounted system-title/save paths retain resolve_content's NOT_FOUND.
    bind("coreinit", "FSFlushQuota", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto guest_path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!guest_path) {
            return finish(client, kErrorInvalidPath, mask);
        }

        constexpr std::string_view save_prefix = "/vol/save";
        if (guest_path->compare(0, save_prefix.size(), save_prefix) != 0 ||
            (guest_path->size() > save_prefix.size() &&
             (*guest_path)[save_prefix.size()] != '/')) {
            int32_t detail{};
            const auto resolved = resolve_content(*guest_path, false, detail);
            if (!resolved) {
                return finish(client, detail, mask);
            }
            return finish(client, kErrorPermission, mask);
        }

        std::string_view relative{*guest_path};
        relative.remove_prefix(save_prefix.size());
        while (!relative.empty() && relative.front() == '/') {
            relative.remove_prefix(1);
        }
        uint8_t slot{};
        if (relative.starts_with("slot-")) {
            const auto separator = relative.find('/');
            const auto slot_text = relative.substr(
                5, separator == std::string_view::npos
                       ? std::string_view::npos
                       : separator - 5);
            if (slot_text.empty()) {
                return finish(client, kErrorInvalidPath, mask);
            }
            uint32_t parsed_slot{};
            for (const char character : slot_text) {
                if (character < '0' || character > '9') {
                    return finish(client, kErrorInvalidPath, mask);
                }
                parsed_slot = parsed_slot * 10 +
                              static_cast<uint32_t>(character - '0');
                if (parsed_slot > std::numeric_limits<uint8_t>::max()) {
                    return finish(client, kErrorInvalidPath, mask);
                }
            }
            slot = static_cast<uint8_t>(parsed_slot);
            relative = separator == std::string_view::npos
                           ? std::string_view{}
                           : relative.substr(separator + 1);
        }

        int32_t detail{};
        const auto resolved = resolve_save(slot, relative, false, detail);
        if (!resolved) {
            return finish(client, detail, mask);
        }
        std::error_code error;
        const auto status = std::filesystem::status(resolved->path, error);
        if (error) {
            return finish(client, error_from_code(error), mask);
        }
        const bool directory = std::filesystem::is_directory(status);
        if (!directory && !std::filesystem::is_regular_file(status)) {
            return finish(client, kErrorUnsupported, mask);
        }

        const auto private_root = canonical_root(*save_root_);
        for (auto& [handle, file] : files_) {
            (void)handle;
            if (!file.write || !file.namespace_writable) {
                continue;
            }
            const auto file_path = canonical_root(file.path);
            if (!contains(private_root, file_path)) {
                continue;
            }
            const bool matches = directory
                                     ? contains(resolved->path, file_path)
                                     : resolved->path == file_path;
            if (!matches) {
                continue;
            }
            errno = 0;
            file.stream.flush();
            if (file.stream.fail()) {
                return finish(client,
                              errno == ENOSPC ? kErrorFull : kErrorAccess,
                              mask);
            }
        }
        if (save_journal_) {
            return flush_save_quota(client, slot, mask);
        }
        return success(client);
    });
    bind("coreinit", "FSSetPosFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto file = files_.find(cpu.gpr[5]);
        if (file == files_.end() || file->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        file->second.position = cpu.gpr[6];
        file->second.stream.clear();
        return success(client);
    });
    bind("coreinit", "FSGetPosFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto file = files_.find(cpu.gpr[5]);
        if (file == files_.end() || file->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        if (cpu.gpr[6] == 0) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        memory_.write32(cpu.gpr[6], static_cast<uint32_t>(file->second.position),
                        cpu.pc);
        return success(client);
    });
    // FSMakeDir (Cemu coreinit_FS.cpp FSMakeDirAsync/FSMakeDir creates a
    // directory in the volume). Only the writable save namespace can be
    // written; /vol/content is read-only (permission error), like the console.
    bind("coreinit", "FSMakeDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!path) {
            return finish(client, kErrorInvalidPath, mask);
        }
        constexpr std::string_view save_prefix = "/vol/save";
        if (path->compare(0, save_prefix.size(), save_prefix) != 0 ||
            (path->size() > save_prefix.size() &&
             (*path)[save_prefix.size()] != '/')) {
            return finish(client, kErrorPermission, mask);
        }
        std::string relative = path->substr(save_prefix.size());
        while (!relative.empty() && relative.front() == '/') {
            relative.erase(relative.begin());
        }
        int32_t detail{};
        const auto resolved = resolve_save(0, relative, true, detail);
        if (!resolved) {
            return finish(client, detail, mask);
        }
        std::error_code error;
        if (std::filesystem::exists(resolved->path, error)) {
            return finish(client, kErrorExists, mask);
        }
        std::filesystem::create_directories(resolved->path, error);
        if (error) {
            return finish(client, error_from_code(error), mask);
        }
        return success(client);
    });
    // FSUnmount has no Cemu implementation; the volume is always
    // mounted in this runtime, so a valid command succeeds.
    bind("coreinit", "FSUnmount", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[5];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        return success(client);
    });
    bind("coreinit", "FSOpenDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        const auto path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!path) {
            return finish(client, kErrorInvalidPath, mask);
        }
        return open_directory(client, cpu.gpr[4], *path, cpu.gpr[6], mask,
                              false, 0, cpu.pc);
    });
    bind("coreinit", "FSReadDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto directory = directories_.find(cpu.gpr[5]);
        if (directory == directories_.end() ||
            directory->second.client != client) {
            return finish(client, kErrorInvalidDir, mask);
        }
        if (cpu.gpr[6] == 0) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        if (directory->second.position >= directory->second.entries.size()) {
            return finish(client, kErrorEndDir, mask);
        }
        write_directory_entry(
            cpu.gpr[6],
            directory->second.entries[directory->second.position++], cpu.pc);
        return success(client);
    });
    bind("coreinit", "FSRewindDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto directory = directories_.find(cpu.gpr[5]);
        if (directory == directories_.end() ||
            directory->second.client != client) {
            return finish(client, kErrorInvalidDir, mask);
        }
        directory->second.position = 0;
        return success(client);
    });
    bind("coreinit", "FSCloseDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto directory = directories_.find(cpu.gpr[5]);
        if (directory == directories_.end() ||
            directory->second.client != client) {
            return finish(client, kErrorInvalidDir, mask);
        }
        directories_.erase(directory);
        return success(client);
    });

    bind("nn_save", "SAVEInit", [this](CPUContext&) {
        if (!save_root_) {
            return kStatusNotFound;
        }
        save_initialized_ = true;
        return kStatusOk;
    });
    bind("nn_save", "SAVEShutdown", [this](CPUContext&) {
        save_initialized_ = false;
        return kStatusOk;
    });
    bind("nn_save", "SAVEInitSaveDir", [this](CPUContext& cpu) {
        if (!save_root_) {
            return kStatusNotFound;
        }
        if (!save_initialized_) {
            return kStatusNotFound;
        }
        std::error_code error;
        if (std::filesystem::exists(*save_root_, error) &&
            !std::filesystem::is_directory(*save_root_, error)) {
            return kStatusFull;
        }
        std::filesystem::create_directories(*save_root_, error);
        if (error) {
            return kStatusFull;
        }
        const auto account_slot = static_cast<uint8_t>(cpu.gpr[3]);
        if (save_journal_) {
            const auto legacy =
                *save_root_ / ("slot-" + std::to_string(account_slot));
            const auto opened = save_journal_->open_quota(
                save_quota_name(account_slot), legacy);
            return opened ? kStatusOk : kStatusFull;
        }
        int32_t detail{};
        const auto slot = save_slot(account_slot, detail);
        if (!slot) {
            return kStatusFull;
        }
        std::filesystem::create_directories(*slot, error);
        if (error) {
            return kStatusFull;
        }
        const auto checked = std::filesystem::weakly_canonical(*slot, error);
        if (error || !contains(*save_root_, checked)) {
            return kStatusFull;
        }
        return kStatusOk;
    });
    bind("nn_save", "SAVEFlushQuota", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        return flush_save_quota(client, static_cast<uint8_t>(cpu.gpr[5]),
                                mask);
    });
    bind("nn_save", "SAVEGetStat", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        if (cpu.gpr[6] == 0) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        int32_t detail{};
        const auto root = resolve_save(static_cast<uint8_t>(cpu.gpr[5]), "",
                                       false, detail);
        if (!root) {
            return finish(client, detail, mask);
        }
        write_stat(cpu.gpr[6], root->path, true, cpu.pc);
        return success(client);
    });
    bind("nn_save", "SAVEOpenFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[9];
        const auto path = guest_string(cpu.gpr[6], kPathLimit, cpu.pc);
        const auto mode = guest_string(cpu.gpr[7], kModeLimit, cpu.pc);
        if (!path || !mode) {
            return finish(client, kErrorInvalidPath, mask);
        }
        return open_file(client, cpu.gpr[4], *path, *mode, cpu.gpr[8], mask,
                         true, static_cast<uint8_t>(cpu.gpr[5]), cpu.pc);
    });
    bind("nn_save", "SAVEOpenDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[8];
        const auto path = guest_string(cpu.gpr[6], kPathLimit, cpu.pc);
        if (!path) {
            return finish(client, kErrorInvalidPath, mask);
        }
        return open_directory(client, cpu.gpr[4], *path, cpu.gpr[7], mask,
                              true, static_cast<uint8_t>(cpu.gpr[5]), cpu.pc);
    });
    bind("nn_save", "SAVERollbackQuota", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        if (!save_journal_) {
            return finish(client, kErrorUnsupported, mask);
        }
        const auto account_slot = static_cast<uint8_t>(cpu.gpr[5]);
        int32_t detail{};
        const auto root = resolve_save(account_slot, "", false, detail);
        if (!root) {
            return finish(client, detail, mask);
        }
        const auto quota = save_quota_name(account_slot);
        if (has_open_save_handles(quota)) {
            return finish(client, kErrorAlreadyOpen, mask);
        }
        const auto error = save_journal_->rollback(quota);
        return error ? finish(client, error_from_code(error), mask)
                     : success(client);
    });
    bind("nn_save", "SAVEGetSharedDataTitlePath", [this](CPUContext& cpu) {
        const auto resource = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!resource) {
            return kStatusFatal;
        }
        return write_title_resource_path(
            memory_, cpu, "/vol/storage_mlc01/sys/title/", "/content/",
            *resource);
    });
    bind("nn_save", "SAVEGetSharedSaveDataPath", [this](CPUContext& cpu) {
        const auto resource = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!resource) {
            return kStatusFatal;
        }
        return write_title_resource_path(
            memory_, cpu, "/vol/storage_mlc01/usr/save/",
            "/user/common/", *resource);
    });
}
} // namespace nwii::runtime
