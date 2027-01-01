#include "runtime/pad_script.h"
#include "runtime/cafe_shared_path.h"
#include "runtime/title_config.h"
#include "runtime/frame_cost.h"
#include "runtime/fs_read_bulk.h"
#include "runtime/movie_skip.h"
#include "runtime/fs_read_ahead.h"
#include "runtime/load_block.h"
#include "runtime/cafe_filesystem.h"
#include "runtime/content_pack.h"
#include "runtime/cafe_title_locale.h"
#include "runtime/env_cache.h"
#include "runtime/startup_trace.h"

#include "runtime/cafe_abi.h"
#include "runtime/cafe_runtime.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cctype>
#include <limits>
#include <stdexcept>
#include <iterator>
#include <system_error>

namespace nwii::runtime {
namespace {

// pmnx3 NWIIU_MOVIE_SKIP: find the top-level moov through the stream (a .wua member has no host path), build the shortened
// moov + free padding once per open file. Declines (leaves the file untouched) on anything unexpected.
template <class F>
void movie_prepare(F& file) {
    if (file.movie_tail_tried) return;
    file.movie_tail_tried = true;
    auto& in = file.stream;
    in.clear();
    in.seekg(0, std::ios::end);
    const auto end_pos = in.tellg();
    if (end_pos <= 16) { in.clear(); return; }
    const uint64_t size = static_cast<uint64_t>(end_pos);
    uint64_t off = 0;
    while (off + 8 <= size) {
        uint8_t h[8];
        in.clear();
        in.seekg(static_cast<std::streamoff>(off), std::ios::beg);
        in.read(reinterpret_cast<char*>(h), 8);
        if (in.gcount() != 8) break;
        const uint64_t box = (uint64_t(h[0]) << 24) | (uint64_t(h[1]) << 16) | (uint64_t(h[2]) << 8) | h[3];
        if (box < 8 || off + box > size) break;
        if (h[4] == 'm' && h[5] == 'o' && h[6] == 'o' && h[7] == 'v') {
            if (box > (64u << 20)) break;
            std::vector<uint8_t> moov(box);
            in.clear();
            in.seekg(static_cast<std::streamoff>(off), std::ios::beg);
            in.read(reinterpret_cast<char*>(moov.data()), static_cast<std::streamsize>(box));
            if (static_cast<uint64_t>(in.gcount()) != box) break;
            file.movie_tail = movie_skip::build_tail(moov.data(), moov.size(), size, off, movie_skip::keep_seconds());
            file.movie_tail_off = off;
            std::fprintf(stderr, "MOVIE-SKIP path=%s keep=%us moov@%llu %s tail=%zu bytes\n", file.path.string().c_str(),
                         movie_skip::keep_seconds(), static_cast<unsigned long long>(off),
                         file.movie_tail.empty() ? "DECLINED" : "shortened", file.movie_tail.size());
            break;
        }
        off += box;
    }
    in.clear();
}

// Overwrite the part of a just-read range [position, position + transferred) that lies in the shortened tail.
template <class F>
void movie_patch(F& file, GuestMemory& memory, uint64_t position, uint32_t dest, uint64_t transferred, uint32_t pc) {
    const uint64_t lo = std::max<uint64_t>(position, file.movie_tail_off);
    const uint64_t hi = std::min<uint64_t>(position + transferred, file.movie_tail_off + file.movie_tail.size());
    if (lo >= hi) return;
    fsbulk::copy_to_guest(memory, dest + static_cast<uint32_t>(lo - position),
                          file.movie_tail.data() + (lo - file.movie_tail_off), static_cast<size_t>(hi - lo), pc,
                          fsbulk::on());
}
// FSCmdBlock is 0xA80 opaque bytes (the SDK zeroes it in FSInitCmdBlock; titles
// only reach it through the FS API). The runtime keeps FSSetUserData's word in
// its last word.
constexpr uint32_t kCmdBlockUserData = 0xA7C;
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

// The SDK uses this system resource to turn cafe.language into a two-letter
// code, including when it selects the localized mesh on the Save Block.
constexpr std::string_view kLanguageDirectory =
    "/vol/storage_mlc01/sys/title/0005001b/1005c000/content";
constexpr std::string_view kLanguageFile =
    "/vol/storage_mlc01/sys/title/0005001b/1005c000/content/language.txt";

size_t copy_buffered_read(GuestMemory& memory, uint32_t destination,
                          const std::vector<uint8_t>& contents, uint64_t position,
                          uint64_t requested, uint32_t pc, bool bulk) {
    if (position >= contents.size()) {
        return 0;
    }
    const auto start = static_cast<size_t>(position);
    const auto count = static_cast<size_t>(
        std::min<uint64_t>(requested, contents.size() - start));
    fsbulk::copy_to_guest(memory, destination, contents.data() + start, count, pc, bulk);
    return count;
}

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
    if (path.extension() != ".lz" ||
        !path.filename().string().ends_with(".bfres.lz")) {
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

uint32_t as_guest(int32_t value) { return static_cast<uint32_t>(value); }

// nxcpak: content served from a content pack (runtime/content_pack.h) instead of loose files. The pack is keyed by
// the filesystem's content root; nullptr = loose files. cpak_relative: the pack path of a host path under the root.
cpak::Pack* content_pack(const std::filesystem::path& content_root) {
    return cpak::for_root(content_root.native());
}
std::optional<std::string> cpak_relative(const std::filesystem::path& content_root,
                                         const std::filesystem::path& path) {
    const auto relative = path.lexically_relative(content_root);
    if (relative.empty() || *relative.begin() == "..") {
        return std::nullopt;
    }
    return relative == "." ? std::string{} : relative.generic_string();
}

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
    // A .wua game path is served in place (decrypted Loadiine titles inside a
    // ZArchive); a folder works as before. content_root_ is then a virtual
    // path "<file>.wua/content" that nothing on disk backs.
    if (wua::is_wua_file(title_root)) {
        const char* override_title = std::getenv("NWIIU_WUA_TITLE");
        std::string error;
        wua_ = wua::Archive::open(title_root, override_title ? override_title : "", &error);
        if (!wua_) {
            throw std::runtime_error("cannot open .wua: " + error);
        }
        content_root_ = canonical_root(title_root) / "content";
    }
    // nxcpak: <title>/content.cpak (+ .000 parts) serves content/ from a few big files (NWIIU_FS_CPAK=0 off).
    if (!wua_ && !title_root.empty()) {
        cpak::attach(content_root_.native(), content_root_.parent_path());
    }
    // csshaderlist S2: the renderer's first-launch scan reads the dump's shaders.
    if (!title_root.empty()) {
        titlecfg::set_title_root(content_root_.parent_path());
    }
    const auto metadata = cafe_title_metadata(title_root, wua_.get());
    locale_ = cafe_title_locale(metadata);
    title_id_ = cafe_base_title_id(metadata);
    if (save_root) {
        save_root_ = canonical_root(*save_root);
        // Transactional saves are deliberately opt-in. Existing user roots
        // keep their historical layout unless the launcher selects a private
        // journaled root explicitly.
        if (SaveJournal::enabled_by_environment()) {
            save_journal_ = std::make_unique<SaveJournal>(*save_root_);
        }
    }
    // NWIIU_FS_EARLY_INIT: initialised from the start (Cemu); FSShutdown still
    // resets it and FSInit sets it again.
    fs_initialized_ = early_init_enabled(std::getenv("NWIIU_FS_EARLY_INIT"));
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
    bool allow_missing, int32_t& detail, bool* regular) const noexcept {
    detail = kErrorInvalidPath;
    if (regular) {
        *regular = false;
    }
    if (root.empty() || invalid_relative(relative)) {
        return std::nullopt;
    }
    try {
        const std::filesystem::path lexical_relative{std::string{relative}};
        std::error_code error;
        auto resolved = root;
        // nxload: one lstat per component (was exists + symlink_status), and
        // when every component exists and none is a link the lexical path IS
        // the canonical one (root is canonical, ".." is rejected above), so
        // weakly_canonical + the final exists() are skipped. On the Switch SD
        // each of those calls is a ~0.5 ms FAT directory walk.
        bool missing = false;
        bool linked = false;
        bool last_regular = false;
        for (const auto& component : lexical_relative) {
            if (component.empty() || component == ".") {
                continue;
            }
            auto next = resolved / component;
            std::filesystem::file_status link_status;
            if (!missing) {
                ++stats_.probes;
                link_status = std::filesystem::symlink_status(next, error);
                if (error || link_status.type() == std::filesystem::file_type::not_found) {
                    error.clear();
                    const auto requested = component.string();
                    bool cached_dir = dir_cache_on() && root == content_root_;
                    if (cached_dir) {
                        const auto before = content_dirs_.stats().listings;
                        const auto actual = content_dirs_.find_ci(
                            resolved.string(), requested,
                            [](const std::string& dir) -> std::optional<std::vector<std::string>> {
                                std::error_code list_error;
                                std::vector<std::string> names;
                                for (std::filesystem::directory_iterator it{dir, list_error}, end;
                                     !list_error && it != end; it.increment(list_error)) {
                                    names.push_back(it->path().filename().string());
                                }
                                if (list_error) return std::nullopt;
                                return names;
                            });
                        if (content_dirs_.stats().listings != before) {
                            ++stats_.dir_listings;
                        } else {
                            ++stats_.dir_hits;
                        }
                        if (!actual && !content_dirs_.listable(resolved.string())) {
                            cached_dir = false;  // parent not a listable directory: the uncached path reports why
                        } else if (!actual) {
                            // nothing under any case: the component (and the rest of the path) is missing
                            missing = true;
                            resolved = std::move(next);
                            continue;
                        } else {
                            next = resolved / *actual;
                        }
                    }
                    if (!cached_dir)  // nxboot3: the cached path must not even open the directory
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
                    ++stats_.probes;
                    if (error == std::errc::no_such_file_or_directory) {
                        error.clear();
                    } else if (error) {
                        detail = error_from_code(error);
                        return std::nullopt;
                    }
                    link_status = std::filesystem::symlink_status(next, error);
                    ++stats_.probes;
                    if (error == std::errc::no_such_file_or_directory) {
                        error.clear();
                        missing = true;
                    } else if (error) {
                        detail = error_from_code(error);
                        return std::nullopt;
                    } else if (link_status.type() == std::filesystem::file_type::not_found) {
                        missing = true;
                    }
                }
            }
            resolved = std::move(next);
            if (missing) {
                continue;
            }
            last_regular = link_status.type() == std::filesystem::file_type::regular;
            if (std::filesystem::is_symlink(link_status)) {
                linked = true;
                last_regular = false;
                ++stats_.probes;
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

        if (!missing && !linked) {
            if (!contains(root, resolved)) {
                return std::nullopt;
            }
            ++stats_.fast;
            if (regular) {
                *regular = last_regular;
            }
            detail = kErrorOk;
            return resolved;
        }
        if (missing && !linked && !allow_missing) {
            // nxload: a probe for a file that is not there (locale aliases,
            // optional assets) needs no canonicalisation to say so.
            ++stats_.fast;
            detail = kErrorNotFound;
            return std::nullopt;
        }
        ++stats_.slow;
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
    int32_t& detail, uint32_t client) const noexcept {
    // Cemu iosu_fsa.cpp __FSATranslatePath resolves relative paths against
    // the client's working directory (the sound archive uses this form).
    std::string absolute;
    if (!guest_path.empty() && guest_path.front() != '/') {
        const auto cwd = current_directories_.find(client);
        if (cwd == current_directories_.end()) {
            detail = kErrorInvalidPath;
            return std::nullopt;
        }
        absolute = cwd->second;
        if (absolute.empty() || absolute.back() != '/') {
            absolute += '/';
        }
        absolute += guest_path;
        guest_path = absolute;
    }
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
        // Preserve the original unsupported-path status without a mount.
        const char* root = std::getenv("NWIIU_SYSTEM_TITLES");
        detail = root && *root ? kErrorNotFound : kErrorInvalidPath;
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
    const auto resolve = [&](std::string_view name) -> std::optional<ResolvedPath> {
        if (wua_) {
            return resolve_wua(name, detail);
        }
        if (auto* pack = content_pack(content_root_)) {
            if (invalid_relative(name)) {
                detail = kErrorInvalidPath;
                return std::nullopt;
            }
            std::string canonical;
            const auto node = pack->find(name, &canonical);
            if (!node) {
                detail = pack->miss_reason(name) == cpak::Miss::NotDir ? kErrorNotDir : kErrorNotFound;
                return std::nullopt;
            }
            detail = kErrorOk;
            return ResolvedPath{canonical.empty() ? content_root_ : content_root_ / canonical, false,
                                !node->is_dir};
        }
        bool regular = false;
        if (auto path = resolve_under(content_root_, name, allow_missing, detail, &regular)) {
            return ResolvedPath{std::move(*path), false, regular};
        }
        return std::nullopt;
    };
    try {
        // nxload: second and later opens/stats of the same content path.
        static const bool cache_on = []() {
            const char* v = NWII_CACHED_GETENV("NWIIU_FS_RESOLVE_CACHE");
            return !(v && v[0] == '0');
        }();
        const bool cacheable = cache_on && !wua_ && !allow_missing;
        std::string cache_key;
        if (cacheable) {
            cache_key.assign(relative);
            const auto hit = resolve_cache_.find(cache_key);
            if (hit != resolve_cache_.end()) {
                ++stats_.cache_hits;
                detail = hit->second.detail;
                if (hit->second.ok) {
                    return hit->second.resolved;
                }
                return std::nullopt;
            }
        }
        const auto remember = [&](const std::optional<ResolvedPath>& value) {
            if (!cacheable || (!value && detail != kErrorNotFound)) {
                return;
            }
            if (resolve_cache_.size() >= kResolveCacheMax) {
                resolve_cache_.clear();
            }
            ResolveEntry entry;
            entry.detail = detail;
            entry.ok = value.has_value();
            if (value) {
                entry.resolved = *value;
            }
            resolve_cache_.emplace(std::move(cache_key), std::move(entry));
        };
        auto path = resolve(relative);
        if (!path && !allow_missing && detail == kErrorNotFound) {
            const auto alias = cafe_localized_alias(title_id_, relative, locale_);
            if (!alias.empty()) {
                path = resolve(alias);
                if (path && NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
                    std::fprintf(stderr,
                                 "FSLOCALIZED_FALLBACK source=%.*s target=%s\n",
                                 static_cast<int>(relative.size()),
                                 relative.data(), path->path.string().c_str());
                }
            }
        }
        remember(path);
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
    const auto text = relative == "." ? std::string{} : relative.generic_string();
    return text.empty() ? std::string("content") : "content/" + text;
}

std::optional<CafeFilesystem::ResolvedPath> CafeFilesystem::resolve_wua(
    std::string_view relative, int32_t& detail) const {
    detail = kErrorInvalidPath;
    if (invalid_relative(relative)) {
        return std::nullopt;
    }
    std::string canonical;
    const auto node = wua_->find(relative.empty() ? std::string("content")
                                                  : "content/" + std::string(relative),
                                 &canonical);
    if (!node) {
        // Like the host filesystem: a path that walks through a file is NotDir.
        detail = kErrorNotFound;
        std::string prefix = "content";
        std::string_view rest = relative;
        while (!rest.empty()) {
            const auto cut = rest.find('/');
            const auto part = rest.substr(0, cut);
            rest = cut == std::string_view::npos ? std::string_view{} : rest.substr(cut + 1);
            if (part.empty() || part == ".") {
                continue;
            }
            prefix += "/" + std::string(part);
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
        path /= canonical.substr(8);   // drop "content/"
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
        // A save path is relative to the slot: the console (and Cemu) append it to
        // /vol/save/<id>, so leading '/' stay inside the slot (Unity opens
        // "/playerPrefs.dat"). Only here: ".." and '\\' are still refused.
        guest_path.remove_prefix(
            std::min(guest_path.find_first_not_of('/'), guest_path.size()));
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
    for (uint32_t offset = 0; offset < kStatSize; ++offset) {
        abi::write_u8(memory_, address, offset, 0, pc);
    }
    if (!writable) {
        if (const auto relative = wua_relative(path)) {
            const auto node = wua_->find(*relative);
            uint32_t wua_flags = 0;
            uint32_t wua_size = 0;
            if (node) {
                wua_flags = node->is_dir ? kStatDirectory : kStatFile;
                wua_size = static_cast<uint32_t>(std::min<uint64_t>(
                    node->size, std::numeric_limits<uint32_t>::max()));
                if (!node->is_dir && !g_stat_raw_lz && path.extension() == ".lz" &&
                    path.filename().string().ends_with(".bfres.lz")) {
                    if (auto buf = wua_->open_file(*relative)) {
                        std::istream in(buf.get());
                        if (const auto decoded = pmcs_bfres_lz_size(in)) {
                            wua_size = *decoded;
                        }
                    }
                }
            }
            abi::write_u32(memory_, address, 0x00, wua_flags, pc);
            abi::write_u32(memory_, address, 0x04, node && node->is_dir ? 0555U : 0444U, pc);
            abi::write_u32(memory_, address, 0x10, wua_size, pc);
            abi::write_u32(memory_, address, 0x14, wua_size, pc);
            return;
        }
        if (auto* pack = content_pack(content_root_)) {
            if (const auto relative = cpak_relative(content_root_, path)) {
                const auto node = pack->find(*relative);
                uint32_t flags = 0;
                uint32_t size = 0;
                if (node) {
                    flags = node->is_dir ? kStatDirectory : kStatFile;
                    size = static_cast<uint32_t>(std::min<uint64_t>(
                        node->size, std::numeric_limits<uint32_t>::max()));
                    if (!node->is_dir && !g_stat_raw_lz && path.extension() == ".lz" &&
                        path.filename().string().ends_with(".bfres.lz")) {
                        if (auto buf = pack->open_stream(node->file)) {
                            std::istream in(buf.get());
                            if (const auto decoded = pmcs_bfres_lz_size(in)) {
                                size = *decoded;
                            }
                        }
                    }
                }
                abi::write_u32(memory_, address, 0x00, flags, pc);
                abi::write_u32(memory_, address, 0x04, node && node->is_dir ? 0555U : 0444U, pc);
                abi::write_u32(memory_, address, 0x10, size, pc);
                abi::write_u32(memory_, address, 0x14, size, pc);
                return;
            }
        }
    }
    std::error_code error;
    // nxload: read-only content stats repeat (FSGetStat then FSGetStatFile,
    // reopen); each is up to four FAT lookups plus a header read on the SD.
    std::string stat_key;
    const bool stat_cacheable = !writable && !wua_;
    if (stat_cacheable) {
        stat_key.reserve(path.native().size() + 2);
        stat_key += g_stat_raw_lz ? 'r' : 'd';
        stat_key += path.native();
        const auto hit = stat_cache_.find(stat_key);
        if (hit != stat_cache_.end()) {
            ++stats_.stat_hits;
            abi::write_u32(memory_, address, 0x00, hit->second.flags, pc);
            abi::write_u32(memory_, address, 0x04,
                           (hit->second.flags & kStatDirectory) ? 0555U : 0444U, pc);
            abi::write_u32(memory_, address, 0x10, hit->second.size, pc);
            abi::write_u32(memory_, address, 0x14, hit->second.size, pc);
            return;
        }
    }
    ++stats_.probes;
    const auto link_status = std::filesystem::symlink_status(path, error);
    const bool link = !error && std::filesystem::is_symlink(link_status);
    // not a link: status() would return the same answer, skip the second lookup
    const auto status = (!error && !link) ? link_status
                                          : std::filesystem::status(path, error);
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
    if (stat_cacheable && (directory || file)) {
        if (stat_cache_.size() >= kResolveCacheMax) {
            stat_cache_.clear();
        }
        stat_cache_.emplace(std::move(stat_key), StatEntry{flags, size});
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

bool CafeFilesystem::dir_cache_on() {
    static const bool on = []() {
        const char* v = std::getenv("NWIIU_FS_DIR_CACHE");
        return !(v && v[0] == '0');
    }();
    return on;
}

std::optional<std::vector<CafeFilesystem::DirectoryEntry>>
CafeFilesystem::snapshot_directory(const std::filesystem::path& path,
                                   bool writable, int32_t& detail) const {
    if (!writable && !wua_ && dir_cache_on()) {
        const auto key = path.string();
        if (const auto hit = content_snapshots_.find(key); hit != content_snapshots_.end()) {
            ++stats_.snapshot_hits;
            detail = kErrorOk;
            return hit->second;
        }
        auto fresh = snapshot_directory_uncached(path, writable, detail);
        if (fresh) {
            if (content_snapshots_.size() >= kSnapshotCacheMax) content_snapshots_.clear();
            content_snapshots_.emplace(key, *fresh);
        }
        return fresh;
    }
    return snapshot_directory_uncached(path, writable, detail);
}

std::optional<std::vector<CafeFilesystem::DirectoryEntry>>
CafeFilesystem::snapshot_directory_uncached(const std::filesystem::path& path,
                                            bool writable, int32_t& detail) const {
    if (!writable) {
        if (const auto relative = wua_relative(path)) {
            const auto listing = wua_->list(*relative);
            if (!listing) {
                detail = kErrorNotDir;
                return std::nullopt;
            }
            std::vector<DirectoryEntry> entries;
            for (const auto& item : *listing) {
                DirectoryEntry entry;
                entry.name = item.name.substr(0, 255);
                entry.flags = item.is_dir ? kStatDirectory : kStatFile;
                entry.mode = item.is_dir ? 0555U : 0444U;
                entry.size = static_cast<uint32_t>(std::min<uint64_t>(
                    item.size, std::numeric_limits<uint32_t>::max()));
                entries.push_back(std::move(entry));
            }
            detail = kErrorOk;
            return entries;
        }
        if (auto* pack = content_pack(content_root_)) {
            if (const auto relative = cpak_relative(content_root_, path)) {
                const auto* listing = pack->list(*relative);
                if (!listing) {
                    detail = pack->find(*relative) ? kErrorNotDir : kErrorNotFound;
                    return std::nullopt;
                }
                std::vector<DirectoryEntry> entries;
                entries.reserve(listing->size());
                for (const auto& item : *listing) {
                    DirectoryEntry entry;
                    entry.name = item.name.substr(0, 255);
                    entry.flags = item.is_dir ? kStatDirectory : kStatFile;
                    entry.mode = item.is_dir ? 0555U : 0444U;
                    entry.size = static_cast<uint32_t>(std::min<uint64_t>(
                        item.size, std::numeric_limits<uint32_t>::max()));
                    entries.push_back(std::move(entry));
                }
                detail = kErrorOk;
                return entries;
            }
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
    if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
        std::fprintf(stderr, "FSERROR client=%08X detail=%d mask=%08X\n",
                     client, detail, error_mask);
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
    const auto has_file = std::any_of(
        files_.begin(), files_.end(), [quota](const auto& item) {
            return item.second.save_quota == quota;
        });
    if (has_file) {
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
    const auto register_file = [&](File file) {
        const auto handle = allocate_handle();
        if (handle == 0) {
            return finish(client, kErrorOutOfResources, error_mask);
        }
        abi::write_u32(memory_, output_handle, 0, handle, pc);
        files_.emplace(handle, std::move(file));
        return success(client);
    };
    if (!save && guest_path == kLanguageFile) {
        File file;
        file.client = client;
        file.path = kLanguageFile;
        file.read = true;
        file.system_language = true;
        file.decoded_contents.assign(kLanguageCodes.begin(), kLanguageCodes.end());
        return register_file(std::move(file));
    }
    int32_t detail{};
    const auto resolved = save
                              ? resolve_save(slot, guest_path, parsed->create,
                                             detail)
                              : resolve_content(guest_path, shared && parsed->create, detail, client);
    if (!resolved) {
        return finish(client, detail, error_mask);
    }
    if (parsed->write && !resolved->writable) {
        return finish(client, kErrorPermission, error_mask);
    }
    if (!save && !shared) {
        if (const auto relative = wua_relative(resolved->path)) {
            const auto node = wua_->find(*relative);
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
            file.wua_buf = wua_->open_file(*relative);
            if (!file.wua_buf) {
                return finish(client, kErrorNotFound, error_mask);
            }
            if (!guest_path.ends_with(".lz") &&
                file.path.filename().string().ends_with(".bfres.lz")) {
                std::istream in(file.wua_buf.get());
                if (auto decoded = decode_pmcs_bfres_lz(in)) {
                    file.decoded_contents = std::move(*decoded);
                }
                in.clear();
                in.seekg(0);
            }
            const auto wua_handle = allocate_handle();
            if (wua_handle == 0) {
                return finish(client, kErrorOutOfResources, error_mask);
            }
            abi::write_u32(memory_, output_handle, 0, wua_handle, pc);
            const auto stored = files_.emplace(wua_handle, std::move(file)).first;
            // rdbuf(sb) also clears the stream state; a moved fstream keeps
            // its own buffer, so it is attached after the move.
            static_cast<std::ios&>(stored->second.stream).rdbuf(stored->second.wua_buf.get());
            return success(client);
        }
        if (auto* pack = content_pack(content_root_)) {
            if (const auto relative = cpak_relative(content_root_, resolved->path)) {
                const auto node = pack->find(*relative);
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
                file.wua_buf = pack->open_stream(node->file);  // the pack's buffer rides in the .wua slot
                if (!file.wua_buf) {
                    return finish(client, kErrorNotFound, error_mask);
                }
                if (!guest_path.ends_with(".lz") &&
                    file.path.filename().string().ends_with(".bfres.lz")) {
                    std::istream in(file.wua_buf.get());
                    if (auto decoded = decode_pmcs_bfres_lz(in)) {
                        file.decoded_contents = std::move(*decoded);
                    }
                    in.clear();
                    in.seekg(0);
                }
                const auto pack_handle = allocate_handle();
                if (pack_handle == 0) {
                    return finish(client, kErrorOutOfResources, error_mask);
                }
                abi::write_u32(memory_, output_handle, 0, pack_handle, pc);
                const auto stored = files_.emplace(pack_handle, std::move(file)).first;
                static_cast<std::ios&>(stored->second.stream).rdbuf(stored->second.wua_buf.get());
                return success(client);
            }
        }
    }
    std::error_code error;
    // nxload: resolve_under already lstat'ed the final component (plain file,
    // not a link): no second status() per open.
    if (!resolved->regular) {
        ++stats_.probes;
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
    return register_file(std::move(file));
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
    std::optional<std::vector<DirectoryEntry>> entries;
    if (!save && guest_path == kLanguageDirectory) {
        entries.emplace();
        entries->push_back({"language.txt", kStatFile, 0444u,
                            static_cast<uint32_t>(kLanguageCodes.size())});
    } else {
        int32_t detail{};
        const auto resolved = save ? resolve_save(slot, guest_path, false, detail)
                                   : resolve_content(guest_path, false, detail, client);
        if (!resolved) {
            return finish(client, detail, error_mask);
        }
        entries = snapshot_directory(resolved->path, resolved->writable, detail);
        if (!entries) {
            return finish(client, detail, error_mask);
        }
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

CafeFilesystem::Completion CafeFilesystem::prepare_async(
    CPUContext& cpu, uint32_t block, uint32_t async_data) {
    // Snapshot the caller's descriptors before any output pointer or
    // filesystem mutation can change them.
    memory_.validate_range(async_data, 12, cpu.pc, MemoryAccess::read);
    const uint32_t callback = memory_.read32(async_data, cpu.pc);
    const uint32_t param = memory_.read32(async_data + 4, cpu.pc);
    const uint32_t queue = memory_.read32(async_data + 8, cpu.pc);
    if (queue == 0) {
        if (!callback || !async_callback_ || (callback & 3u)) {
            // say what the guest passed (asa-mac-swhdcpu: the first async open of the SWHD tier stopped here)
            std::fprintf(stderr, "FS async refused: data %08X callback %08X param %08X queue %08X block %08X lr %08X r1 %08X"
                                 " r3-r9 %08X %08X %08X %08X %08X %08X %08X hook %d\n",
                         async_data, callback, param, queue, block, cpu.lr, cpu.gpr[1], cpu.gpr[3], cpu.gpr[4],
                         cpu.gpr[5], cpu.gpr[6], cpu.gpr[7], cpu.gpr[8], cpu.gpr[9], async_callback_ ? 1 : 0);
            {
                // the arena as linear from 0x02000000 (what the SWHD tier's generated code uses) vs this address
                uint8_t* lin = memory_.checked_span(0x02000000u, 4, cpu.pc, MemoryAccess::read);
                uint8_t* at = memory_.checked_span(async_data, 12, cpu.pc, MemoryAccess::read);
                const uint8_t* via = lin != nullptr ? lin - 0x02000000u + async_data : nullptr;
                std::fprintf(stderr, "FS async refused: span %p linear %p raw", static_cast<void*>(at),
                             static_cast<const void*>(via));
                for (int i = 0; via != nullptr && i < 12; ++i) std::fprintf(stderr, " %02X", via[i]);
                std::fprintf(stderr, "\n");
            }
            throw GuestFault("invalid FS async callback", callback, 4,
                             cpu.pc, MemoryAccess::execute);
        }
        if (!image_.imports.contains(callback)) {
            memory_.validate(callback, 4, cpu.pc, MemoryAccess::execute);
        }
    }
    if (block > UINT32_MAX - kAsyncResultOffset) {
        throw GuestFault("wrapped async result", block, kAsyncResultSize, cpu.pc, MemoryAccess::write);
    }
    const uint32_t record = block + kAsyncResultOffset;
    memory_.validate_range(record, kAsyncResultSize, cpu.pc,
                           MemoryAccess::write);
    return {callback, param, queue, record};
}

int32_t CafeFilesystem::complete_async(CPUContext& cpu, uint32_t client,
                                       uint32_t block, Completion dispatch,
                                       int32_t result) {
    const auto [callback, param, queue, record] = dispatch;
    abi::write_u32(memory_, record, 0x00, callback, cpu.pc);
    abi::write_u32(memory_, record, 0x04, param, cpu.pc);
    abi::write_u32(memory_, record, 0x08, queue, cpu.pc);
    // ioMsg: {message = result record, 0, 0, type}.
    abi::write_u32(memory_, record, 0x0C, record, cpu.pc);
    abi::write_u32(memory_, record, 0x10, 0, cpu.pc);
    abi::write_u32(memory_, record, 0x14, 0, cpu.pc);
    abi::write_u32(memory_, record, 0x18, kAsyncMessageType, cpu.pc);
    abi::write_u32(memory_, record, 0x1C, client, cpu.pc);
    abi::write_u32(memory_, record, 0x20, block, cpu.pc);
    abi::write_u32(memory_, record, 0x24, as_guest(result), cpu.pc);
    if (queue == 0) {
        async_callback_(callback, client, block, as_guest(result), param);
    } else if (async_post_) {
        async_post_(queue, record + 0x0C, cpu.pc);
    }
    return kStatusOk;
}

void CafeFilesystem::register_handlers(CafeRuntime& runtime) {
    auto bind = [this, &runtime](std::string module, std::string symbol,
                                 auto operation) {
        sync_ops_[symbol] = operation;
        runtime.register_handler(
            std::move(module), symbol,
            [this, name = symbol, operation = std::move(operation)](CPUContext& cpu,
                                                     GuestMemory&) {
                startup_trace::Operation timing(name);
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
        // Cemu iosu_fsa.cpp FSAClient: a new client's working directory is
        // "/", so "vol/content/..." opens content without FSChangeDir.
        current_directories_[client] = "/";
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
        if (cpu.gpr[3] != 0) {
            abi::write_u32(memory_, cpu.gpr[3], kCmdBlockUserData, 0, cpu.pc);
        }
        return kStatusOk;
    });
    // pushmo 12-31: FSSetUserData(block, data) / FSGetUserData(block): one
    // word stored inside the guest command block (so it lives in guest memory
    // and savestates), 0 after FSInitCmdBlock. Not FS commands: no client, no
    // status.
    runtime.register_handler(
        "coreinit", "FSSetUserData", [this](CPUContext& cpu, GuestMemory&) {
            if (cpu.gpr[3] != 0) {
                abi::write_u32(memory_, cpu.gpr[3], kCmdBlockUserData, cpu.gpr[4], cpu.pc);
            }
            return HleAction::return_to_lr;
        });
    runtime.register_handler(
        "coreinit", "FSGetUserData", [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = cpu.gpr[3] == 0
                             ? 0
                             : abi::read_u32(memory_, cpu.gpr[3], kCmdBlockUserData, cpu.pc);
            return HleAction::return_to_lr;
        });
    // pushmo 12-31: FSGetFreeSpaceSize(client, block, path, u64* out, mask):
    // a fixed 512 MiB for any path the volume knows (the host disk is not
    // reported; a save that checks for room before writing proceeds).
    bind("coreinit", "FSGetFreeSpaceSize", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!path || cpu.gpr[6] == 0) {
            return finish(client, path ? kErrorInvalidBuffer : kErrorInvalidPath, mask);
        }
        abi::write_u64(memory_, cpu.gpr[6], 0, uint64_t{512} << 20, cpu.pc);
        return success(client);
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
        const auto resolved = resolve_content(*path, false, detail, client);
        if (!resolved) {
            return finish(client, detail, mask);
        }
        std::error_code error;
        if (const auto wua_rel = wua_relative(resolved->path)) {
            const auto node = wua_->find(*wua_rel);
            if (!node || !node->is_dir) {
                return finish(client, kErrorNotDir, mask);
            }
        } else if (auto* pack = content_pack(content_root_);
                   pack && cpak_relative(content_root_, resolved->path)) {
            const auto node = pack->find(*cpak_relative(content_root_, resolved->path));
            if (!node || !node->is_dir) {
                return finish(client, kErrorNotDir, mask);
            }
        } else if (!std::filesystem::is_directory(resolved->path, error)) {
            return finish(client, error ? error_from_code(error)
                                        : kErrorNotDir,
                          mask);
        }
        // Cemu's FSA changeDir stores a normalized directory ending in '/'.
        // lexically_relative(root, root) is ".": storing "/vol/content/."
        // lets callers append "sound/..." into the nonexistent ".sound/...".
        const auto relative = resolved->path.lexically_relative(content_root_);
        std::string cwd = "/vol/content/";
        if (relative != "." && !relative.empty()) {
            cwd += relative.generic_string();
            if (cwd.back() != '/') {
                cwd += '/';
            }
        }
        current_directories_[client] = std::move(cwd);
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
                                         ? std::string_view{"/"}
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
             // Cemu coreinit_FS.cpp returns no viewer error. Ordinary command
             // failures (including absent saves) remain in FSGetLastError;
             // they are not system error-viewer codes.
             const int32_t result = clients_.contains(cpu.gpr[3]) ? kErrorOk : kErrorInvalidClient;
             if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
                 static unsigned traces = 0;
                 if (traces++ < 32) {
                     std::fprintf(stderr, "FSVIEW client=%08X result=%d caller=%08X\n",
                                  cpu.gpr[3], result, cpu.lr);
                 }
             }
             return result;
         });
    bind("coreinit", "FSGetVolumeState", [this](CPUContext& cpu) {
        return fs_initialized_ && clients_.contains(cpu.gpr[3]) ? 1 : 11;
    });
    bind("coreinit", "FSGetStat", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto path = guest_string(cpu.gpr[5], kPathLimit, cpu.pc);
        if (!path || cpu.gpr[6] == 0) {
            return finish(client, path ? kErrorInvalidBuffer
                                       : kErrorInvalidPath,
                          mask);
        }
        if (*path == kLanguageDirectory || *path == kLanguageFile) {
            const bool directory = *path == kLanguageDirectory;
            write_stat(cpu.gpr[6],
                       DirectoryEntry{{}, directory ? kStatDirectory : kStatFile,
                                      directory ? 0555u : 0444u,
                                      directory ? 0u : static_cast<uint32_t>(kLanguageCodes.size())},
                       cpu.pc);
            return success(client);
        }
        int32_t detail{};
        const auto resolved = resolve_content(*path, false, detail, client);
        if (!resolved) {
            return finish(client, detail, mask);
        }
        g_stat_raw_lz = path->ends_with(".lz");
        write_stat(cpu.gpr[6], resolved->path, resolved->writable, cpu.pc);
        g_stat_raw_lz = false;
        return success(client);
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
        if (NWII_CACHED_GETENV("NWIIU_FS_STATS") != nullptr) {
            static uint64_t opens = 0;
            if ((++opens & 63) == 0) {
                std::fprintf(stderr,
                             "FS-RESOLVE-STATS opens=%llu probes=%llu fast=%llu slow=%llu cache_hits=%llu stat_hits=%llu dir_listings=%llu dir_hits=%llu snapshot_hits=%llu\n",
                             static_cast<unsigned long long>(opens),
                             static_cast<unsigned long long>(stats_.probes),
                             static_cast<unsigned long long>(stats_.fast),
                             static_cast<unsigned long long>(stats_.slow),
                             static_cast<unsigned long long>(stats_.cache_hits),
                             static_cast<unsigned long long>(stats_.stat_hits),
                             static_cast<unsigned long long>(stats_.dir_listings),
                             static_cast<unsigned long long>(stats_.dir_hits),
                             static_cast<unsigned long long>(stats_.snapshot_hits));
            }
        }
        pad_script_marker("file", path->c_str());  // nxspeed2 progress markers (no-op without @ lines)
        loadblock::note_fs_open(*path, *mode, result);  // yoshiload load signal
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
    bind("coreinit", "FSCloseFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto file = files_.find(cpu.gpr[5]);
        if (file == files_.end() || file->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        files_.erase(file);
        return success(client);
    });
    bind("coreinit", "FSGetStatFile", [this](CPUContext& cpu) {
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
        if (file->second.system_language) {
            write_stat(cpu.gpr[6],
                       DirectoryEntry{{}, kStatFile, 0444u,
                                      static_cast<uint32_t>(kLanguageCodes.size())},
                       cpu.pc);
            return success(client);
        }
        g_stat_raw_lz = file->second.decoded_contents.empty();
        write_stat(cpu.gpr[6], file->second.path,
                   file->second.namespace_writable, cpu.pc);
        g_stat_raw_lz = false;
        return success(client);
    });
    bind("coreinit", "FSReadFile", [this](CPUContext& cpu) {
        framecost::Scope fs_cost(framecost::FsRead);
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
        if (!file.read) {
            return finish(client, kErrorPermission, mask);
        }
        static uint32_t trace_count = 0;
        const bool movie_read = file.path.extension() == ".mp4";
        const bool trace_read = NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr &&
                                (trace_count++ < 128 || movie_read);
        const uint64_t trace_position = file.position;
        const uint64_t total = static_cast<uint64_t>(cpu.gpr[6]) * cpu.gpr[7];
        if (cpu.gpr[6] == 0 || total == 0) {
            return success(client);
        }
        if (cpu.gpr[5] == 0 || total > std::numeric_limits<uint32_t>::max()) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        if (movie_read && movie_skip::keep_seconds() != 0) movie_prepare(file);  // pmnx3 NWIIU_MOVIE_SKIP
        uint64_t transferred{};
        // hitches NWIIU_FS_READ_BULK: one validated memcpy per chunk
        const bool bulk = fsbulk::on();
        if (!file.decoded_contents.empty()) {
            transferred = copy_buffered_read(memory_, cpu.gpr[5], file.decoded_contents,
                                             file.position, total, cpu.pc, bulk);
        } else {
            file.stream.clear();
            file.stream.seekg(static_cast<std::streamoff>(file.position),
                              std::ios::beg);
            if (file.stream.fail()) {
                return finish(client, kErrorOutOfRange, mask);
            }
            if (!fsbulk::read_direct(memory_, file.stream, cpu.gpr[5], total, cpu.pc, transferred)) {
                transferred = fsbulk::read_stream(
                    file.stream, total, bulk ? fsbulk::kBulkChunk : fsbulk::kLegacyChunk,
                    [&](const uint8_t* data, size_t n, uint64_t offset) {
                        fsbulk::copy_to_guest(memory_,
                                              cpu.gpr[5] + static_cast<uint32_t>(offset),
                                              data, n, cpu.pc, bulk);
                    });
            }
        }
        if (!file.movie_tail.empty()) movie_patch(file, memory_, file.position, cpu.gpr[5], transferred, cpu.pc);
        file.position += transferred;
        file.stream.clear();
        if (transferred >= 65536 && transferred == total && fsbulk::read_ahead_enabled() &&
            !file.write && !file.namespace_writable && !file.wua_buf && !file.system_language &&
            file.save_quota.empty() && file.decoded_contents.empty() && contains(content_root_, file.path)) {
            fsbulk::advise_next(file.path, file.position, transferred);
        }
        if (trace_read || file.path.filename() == "Mask_HP.bfres.lz") {
            std::fprintf(stderr,
                         "FSREAD path=%s pos=%llu requested=%llu "
                         "transferred=%llu buffer=%08X\n",
                         file.path.string().c_str(),
                         static_cast<unsigned long long>(trace_position),
                         static_cast<unsigned long long>(total),
                         static_cast<unsigned long long>(transferred),
                         cpu.gpr[5]);
            if (file.path.filename() == "Mask_HP.bfres.lz") {
                std::fprintf(stderr,
                             "FSREAD_MASK_HP_DETAIL api=FSReadFile src=%s "
                             "pos=%llu bytes=%llu dest=%08X first=%08X\n",
                             file.decoded_contents.empty() ? "raw"
                                                           : "decoded",
                             static_cast<unsigned long long>(trace_position),
                             static_cast<unsigned long long>(transferred),
                             cpu.gpr[5], memory_.read32(cpu.gpr[5], cpu.pc));
            }
        }
        if (transferred == 0) {
            finish(client, kErrorEndFile, mask);
            return kStatusOk;
        }
        return success(client,
                       static_cast<int32_t>(transferred / cpu.gpr[6]));
    });
    bind("coreinit", "FSReadFileWithPos", [this](CPUContext& cpu) {
        framecost::Scope fs_cost(framecost::FsRead);
        const auto client = cpu.gpr[3];
        const uint64_t mask_address =
            static_cast<uint64_t>(cpu.gpr[1]) + 8;
        if (mask_address > std::numeric_limits<uint32_t>::max()) {
            return finish(client, kErrorInvalidBuffer, 0);
        }
        const auto mask = memory_.read32(static_cast<uint32_t>(mask_address),
                                         cpu.pc);
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto found = files_.find(cpu.gpr[9]);
        if (found == files_.end() || found->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        auto& file = found->second;
        if (!file.read) {
            return finish(client, kErrorPermission, mask);
        }
        static uint32_t trace_count = 0;
        const bool movie_read = file.path.extension() == ".mp4";
        const bool trace_read = NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr &&
                                (trace_count++ < 128 || movie_read);
        const uint64_t total = static_cast<uint64_t>(cpu.gpr[6]) * cpu.gpr[7];
        if (cpu.gpr[6] == 0 || total == 0) {
            return success(client);
        }
        if (cpu.gpr[5] == 0 || total > std::numeric_limits<uint32_t>::max()) {
            return finish(client, kErrorInvalidBuffer, mask);
        }
        const uint64_t position = cpu.gpr[8];
        if (movie_read && movie_skip::keep_seconds() != 0) movie_prepare(file);  // pmnx3 NWIIU_MOVIE_SKIP
        const bool bulk = fsbulk::on();  // hitches NWIIU_FS_READ_BULK
        if (file.system_language) {
            const auto count = copy_buffered_read(memory_, cpu.gpr[5], file.decoded_contents,
                                                  position, total, cpu.pc, bulk);
            file.position = position + count;
            if (count == 0) {
                return finish(client, kErrorEndFile, mask);
            }
            return success(client, static_cast<int32_t>(count / cpu.gpr[6]));
        }
        uint64_t transferred{};
        file.stream.clear();
        file.stream.seekg(static_cast<std::streamoff>(position),
                          std::ios::beg);
        if (file.stream.fail()) {
            return finish(client, kErrorOutOfRange, mask);
        }
        if (!fsbulk::read_direct(memory_, file.stream, cpu.gpr[5], total, cpu.pc, transferred)) {
            transferred = fsbulk::read_stream(
                file.stream, total, bulk ? fsbulk::kBulkChunk : fsbulk::kLegacyChunk,
                [&](const uint8_t* data, size_t n, uint64_t offset) {
                    fsbulk::copy_to_guest(memory_, cpu.gpr[5] + static_cast<uint32_t>(offset),
                                          data, n, cpu.pc, bulk);
                });
        }
        if (!file.movie_tail.empty()) movie_patch(file, memory_, position, cpu.gpr[5], transferred, cpu.pc);
        file.position = position + transferred;
        file.stream.clear();
        if (trace_read || file.path.filename() == "Mask_HP.bfres.lz") {
            std::fprintf(stderr,
                         "FSREAD path=%s pos=%u requested=%llu "
                         "transferred=%llu buffer=%08X\n",
                         file.path.string().c_str(), cpu.gpr[8],
                         static_cast<unsigned long long>(total),
                         static_cast<unsigned long long>(transferred),
                         cpu.gpr[5]);
            if (file.path.filename() == "Mask_HP.bfres.lz") {
                std::fprintf(stderr,
                             "FSREAD_MASK_HP_DETAIL api=FSReadFileWithPos "
                             "src=%s pos=%llu bytes=%llu dest=%08X first=%08X\n",
                             "raw",
                             static_cast<unsigned long long>(position),
                             static_cast<unsigned long long>(transferred),
                             cpu.gpr[5], memory_.read32(cpu.gpr[5], cpu.pc));
            }
            if (file.path.filename() == "Mask_HP.bfres.lz" &&
                transferred >= 0x20) {
                std::fprintf(stderr, "FSREAD_MASK_HP_SAMPLE");
                for (uint32_t offset = 0; offset < 0x20; offset += 4) {
                    std::fprintf(stderr, " %08X:%08X", cpu.gpr[5] + offset,
                                 memory_.read32(cpu.gpr[5] + offset, cpu.pc));
                }
                std::fputc('\n', stderr);
            }
        }
        if (transferred == 0) {
            finish(client, kErrorEndFile, mask);
            return kStatusOk;
        }
        return success(client,
                       static_cast<int32_t>(transferred / cpu.gpr[6]));
    });
    // FSWriteFileWithPos adds position in r8 and moves the mask to sp+8.
    // An explicit offset only affects the cursor once the write succeeds.
    auto write_file = [this](CPUContext& cpu, bool positioned) {
        const auto client = cpu.gpr[3];
        uint32_t mask = cpu.gpr[10];
        if (positioned) {
            if (cpu.gpr[1] > std::numeric_limits<uint32_t>::max() - 8) {
                return finish(client, kErrorInvalidBuffer, 0);
            }
            mask = memory_.read32(cpu.gpr[1] + 8, cpu.pc);
        }
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto found = files_.find(cpu.gpr[positioned ? 9 : 8]);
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
        const uint64_t offset = positioned && !file.append ? cpu.gpr[8] : file.position;
        file.stream.clear();
        if (file.append) {
            file.stream.seekp(0, std::ios::end);
        } else {
            file.stream.seekp(static_cast<std::streamoff>(offset),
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
        file.position = position < 0 ? offset + transferred
                                     : static_cast<uint64_t>(position);
        return success(client,
                       static_cast<int32_t>(transferred / cpu.gpr[6]));
    };
    bind("coreinit", "FSWriteFile", [write_file](CPUContext& cpu) {
        return write_file(cpu, false);
    });
    bind("coreinit", "FSWriteFileWithPos", [write_file](CPUContext& cpu) {
        return write_file(cpu, true);
    });
    // pushmo 12-31: FSAppendFile(client, block, size, count, handle, mask)
    // reserves space past the end of a file. Cemu (iosu_fsa appendFile) only
    // returns `count` and leaves the file as it is; the writes that follow grow it.
    bind("coreinit", "FSAppendFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[8];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto found = files_.find(cpu.gpr[7]);
        if (found == files_.end() || found->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        if (!found->second.write || !found->second.namespace_writable) {
            return finish(client, kErrorPermission, mask);
        }
        return success(client, static_cast<int32_t>(cpu.gpr[6]));
    });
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
    // asa: FSFlushFile(client, block, file, mask). Writes reach the host stream
    // directly; flushing it is the whole command.
    bind("coreinit", "FSFlushFile", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto file = files_.find(cpu.gpr[5]);
        if (file == files_.end() || file->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        if (file->second.write) file->second.stream.flush();
        return success(client);
    });
    // asa: FSIsEof(client, block, file, mask): FS_STATUS_END (-2) at or past the end,
    // 0 before it (Cemu FSIsEof). The size is the guest-visible one: decoded
    // contents, the system language list, else the host stream's end.
    bind("coreinit", "FSIsEof", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto found = files_.find(cpu.gpr[5]);
        if (found == files_.end() || found->second.client != client) {
            return finish(client, kErrorInvalidFile, mask);
        }
        auto& file = found->second;
        uint64_t size = 0;
        if (file.system_language) {
            size = kLanguageCodes.size();
        } else if (!file.decoded_contents.empty()) {
            size = file.decoded_contents.size();
        } else if (!file.write && !file.wua_buf) {
            // Read-only host file: its size, without moving the stream (a seek drops the
            // read buffer; a while(!FSIsEof) read loop would refill it on every call).
            std::error_code error;
            size = std::filesystem::file_size(file.path, error);
            if (error) size = 0;
        } else {
            file.stream.clear();
            const auto saved = file.stream.tellg();
            file.stream.seekg(0, std::ios::end);
            const auto end = file.stream.tellg();
            file.stream.clear();
            if (saved >= 0) file.stream.seekg(saved);
            if (end >= 0) {
                size = static_cast<uint64_t>(end);
            } else {
                std::error_code error;
                size = std::filesystem::file_size(file.path, error);
                if (error) size = 0;
            }
        }
        if (file.position >= size) {
            finish(client, kErrorEndFile, mask);  // last error; reads map END_OF_FILE to OK
            return kStatusEnd;
        }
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
    // pushmo 12-31: FSRemove(client, block, path, mask) and
    // FSRename(client, block, from, to, mask) on /vol/save paths (the same
    // resolution as FSMakeDir: slot 0, never the slot root); anything else is
    // read-only (permission error).
    const auto save_path = [this](uint32_t address, uint32_t pc, bool create,
                                  int32_t& detail) -> std::optional<std::filesystem::path> {
        const auto path = guest_string(address, kPathLimit, pc);
        if (!path) {
            detail = kErrorInvalidPath;
            return std::nullopt;
        }
        constexpr std::string_view save_prefix = "/vol/save";
        if (path->compare(0, save_prefix.size(), save_prefix) != 0 ||
            (path->size() > save_prefix.size() && (*path)[save_prefix.size()] != '/')) {
            detail = kErrorPermission;
            return std::nullopt;
        }
        std::string relative = path->substr(save_prefix.size());
        while (!relative.empty() && relative.front() == '/') relative.erase(relative.begin());
        const auto resolved = resolve_save(0, relative, create, detail);
        if (!resolved) return std::nullopt;
        std::error_code error;
        const auto root = save_slot(0, detail).value_or(std::filesystem::path{});
        if (root.empty() || std::filesystem::equivalent(resolved->path, root, error)) {
            detail = kErrorPermission;  // never the slot root
            return std::nullopt;
        }
        return resolved->path;
    };
    // An open handle keeps its path (savestates reopen by path), so an entry
    // that is open, or holds an open file, is not removed or renamed.
    const auto in_use = [this](const std::filesystem::path& target) {
        const auto root = canonical_root(target);
        for (const auto& [handle, file] : files_) {
            const auto path = canonical_root(file.path);
            if (path == root || contains(root, path)) return true;
        }
        return false;
    };
    bind("coreinit", "FSRemove", [this, save_path, in_use](CPUContext& cpu) {
        const auto client = cpu.gpr[3], mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) return *failure;
        int32_t detail{};
        const auto target = save_path(cpu.gpr[5], cpu.pc, false, detail);
        if (!target) return finish(client, detail, mask);
        if (in_use(*target)) return finish(client, kErrorAlreadyOpen, mask);
        std::error_code error;
        const bool removed = std::filesystem::remove(*target, error);
        if (error) return finish(client, error_from_code(error), mask);
        return removed ? success(client) : finish(client, kErrorNotFound, mask);
    });
    bind("coreinit", "FSRename", [this, save_path, in_use](CPUContext& cpu) {
        const auto client = cpu.gpr[3], mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) return *failure;
        int32_t detail{};
        const auto from = save_path(cpu.gpr[5], cpu.pc, false, detail);
        if (!from) return finish(client, detail, mask);
        const auto to = save_path(cpu.gpr[6], cpu.pc, true, detail);
        if (!to) return finish(client, detail, mask);
        if (in_use(*from)) return finish(client, kErrorAlreadyOpen, mask);
        std::error_code error;
        if (!std::filesystem::exists(*from, error)) return finish(client, kErrorNotFound, mask);
        if (std::filesystem::exists(*to, error)) return finish(client, kErrorExists, mask);
        std::filesystem::rename(*from, *to, error);
        if (error) return finish(client, error_from_code(error), mask);
        return success(client);
    });
    // FSCancelAllCommands(client): commands complete synchronously (see
    // FSCancelCommand), so there is never anything left to cancel.
    runtime.register_handler("coreinit", "FSCancelAllCommands",
                             [](CPUContext&, GuestMemory&) { return HleAction::return_to_lr; });
    // No removable volumes are exposed to the guest. Keep the existing
    // content and save roots private even if a title asks to mount an SD card.
    bind("coreinit", "FSGetMountSource", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3], mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) return *failure;
        return finish(client, kErrorEndDir, mask);
    });
    bind("coreinit", "FSMount", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3], mask = cpu.gpr[8];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) return *failure;
        return finish(client, kErrorNotFound, mask);
    });
    // Commands execute synchronously before async notifications. Once
    // completed the command is no longer eligible for cancellation.
    runtime.register_handler("coreinit", "FSCancelCommand", [](CPUContext&, GuestMemory&) {
        return HleAction::return_to_lr;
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
        // r6 points to the input pathname. FSStat is a distinct output in
        // r7, followed by the error mask in r8.
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[8];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto path = guest_string(cpu.gpr[6], kPathLimit, cpu.pc);
        if (!path) return finish(client, kErrorInvalidPath, mask);
        const auto output = cpu.gpr[7];
        if (!output) return finish(client, kErrorInvalidBuffer, mask);
        int32_t detail{};
        const auto item = resolve_save(static_cast<uint8_t>(cpu.gpr[5]),
                                       *path, false, detail);
        if (!item) return finish(client, detail, mask);
        memory_.validate_range(output, kStatSize, cpu.pc, MemoryAccess::write);
        write_stat(output, item->path, item->writable, cpu.pc);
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
        const auto result =
            open_file(client, cpu.gpr[4], *path, *mode, cpu.gpr[8], mask,
                      true, static_cast<uint8_t>(cpu.gpr[5]), cpu.pc);
        if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
            std::fprintf(stderr,
                         "SAVEOPEN result=%d slot=%u path=%s mode=%s "
                         "caller=%08X\n",
                         result, cpu.gpr[5], path->c_str(), mode->c_str(),
                         cpu.lr);
        }
        return result;
    });
    bind("nn_save", "SAVEOpenDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[8];
        const auto path = guest_string(cpu.gpr[6], kPathLimit, cpu.pc);
        if (!path) {
            return finish(client, kErrorInvalidPath, mask);
        }
        const auto result =
            open_directory(client, cpu.gpr[4], *path, cpu.gpr[7], mask, true,
                           static_cast<uint8_t>(cpu.gpr[5]), cpu.pc);
        if (NWII_CACHED_GETENV("NWIIU_FS_TRACE") != nullptr) {
            std::fprintf(stderr,
                         "SAVEOPENDIR result=%d slot=%u path=%s caller=%08X\n",
                         result, cpu.gpr[5], path->c_str(), cpu.lr);
        }
        return result;
    });

    bind("nn_save", "SAVEMakeDir", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask))
            return *failure;
        const auto path = guest_string(cpu.gpr[6], kPathLimit, cpu.pc);
        if (!path) return finish(client, kErrorInvalidPath, mask);
        int32_t detail{};
        const auto resolved = resolve_save(static_cast<uint8_t>(cpu.gpr[5]), *path, true, detail);
        if (!resolved) return finish(client, detail, mask);
        std::error_code error;
        if (!std::filesystem::create_directory(resolved->path, error))
            return finish(client, error ? error_from_code(error) : kErrorExists, mask);
        return success(client);
    });

    // tphd-hle: SAVERemove (nn_save): delete a file or empty directory in the
    // writable save slot (client r3, block r4, slot r5, path r6, mask r7).
    bind("nn_save", "SAVERemove", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[7];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto path = guest_string(cpu.gpr[6], kPathLimit, cpu.pc);
        if (!path) {
            return finish(client, kErrorInvalidPath, mask);
        }
        int32_t detail{};
        const auto resolved = resolve_save(static_cast<uint8_t>(cpu.gpr[5]),
                                           *path, false, detail);
        if (!resolved) {
            return finish(client, detail, mask);
        }
        std::error_code error;
        if (std::filesystem::equivalent(resolved->path,
                                        save_slot(static_cast<uint8_t>(cpu.gpr[5]),
                                                  detail).value_or(std::filesystem::path{}),
                                        error)) {
            return finish(client, kErrorPermission, mask);  // never the slot root
        }
        const auto removed = std::filesystem::remove(resolved->path, error);
        if (error) {
            return finish(client, error_from_code(error), mask);
        }
        if (!removed) {
            return finish(client, kErrorNotFound, mask);
        }
        return success(client);
    });
    // SAVERollbackQuota: supported only for explicitly journaled private save
    // roots. A legacy folder is a PCFS-like mount and correctly reports the
    // SDK's unsupported-command result rather than pretending to roll back.
    bind("nn_save", "SAVERollbackQuota", [this](CPUContext& cpu) {
        const auto client = cpu.gpr[3];
        const auto mask = cpu.gpr[6];
        if (const auto failure = command_failure(client, cpu.gpr[4], mask)) {
            return *failure;
        }
        const auto account_slot = static_cast<uint8_t>(cpu.gpr[5]);
        if (!save_journal_) {
            return finish(client, kErrorUnsupported, mask);
        }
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

    // tphd-hle: FS*Async. Each async command is its synchronous twin with one
    // more argument (FSAsyncData* in the next register / stack slot, after
    // the error mask). The command completes immediately; the result goes to
    // the message queue or scheduler callback selected in FSAsyncData.
    // data_register: the GPR that holds FSAsyncData*, or -1 / -2 when it is
    // the second / first stack argument (sp+0xC / sp+8).
    auto bind_async = [this, &runtime](const char* name, const char* twin,
                                       int data_register,
                                       const char* module = "coreinit") {
        runtime.register_handler(
            module, name,
            [this, twin, data_register](CPUContext& cpu, GuestMemory&) {
                const uint32_t client = cpu.gpr[3];
                const uint32_t block = cpu.gpr[4];
                uint32_t async_data = 0;
                if (data_register >= 0) {
                    async_data = cpu.gpr[data_register];
                } else {
                    const uint32_t slot = data_register == -2 ? 0x8 : 0xC;
                    async_data = memory_.read32(cpu.gpr[1] + slot, cpu.pc);
                }
                if (!fs_initialized_ || !block || !async_data) {
                    cpu.gpr[3] = as_guest(kStatusFatal);
                    return HleAction::return_to_lr;
                }
                const auto dispatch = prepare_async(cpu, block, async_data);
                int32_t result{};
                try {
                    result = sync_ops_.at(twin)(cpu);
                } catch (const GuestFault&) {
                    throw;
                } catch (...) {
                    result = kStatusFatal;
                }
                cpu.gpr[3] = as_guest(complete_async(cpu, client, block,
                                                     dispatch, result));
                return HleAction::return_to_lr;
            });
    };
    bind_async("FSOpenFileAsync", "FSOpenFile", 9);
    bind_async("FSCloseFileAsync", "FSCloseFile", 7);
    bind_async("FSReadFileWithPosAsync", "FSReadFileWithPos", -1);
    // Further async twins (Cemu: each is its synchronous command plus the
    // FSAsyncData* after the error mask).
    bind_async("FSCloseDirAsync", "FSCloseDir", 7);
    bind_async("FSGetStatFileAsync", "FSGetStatFile", 8);
    bind_async("FSSetPosFileAsync", "FSSetPosFile", 8);
    bind_async("FSReadFileAsync", "FSReadFile", -2);
    bind_async("FSWriteFileAsync", "FSWriteFile", -2);
    bind_async("FSWriteFileWithPosAsync", "FSWriteFileWithPos", -1);
    // asa (Unity): path / directory / position twins (Cemu argument order: the
    // FSAsyncData* follows the error mask).
    bind_async("FSGetStatAsync", "FSGetStat", 8);
    bind_async("FSChangeDirAsync", "FSChangeDir", 7);
    bind_async("FSGetPosFileAsync", "FSGetPosFile", 8);
    bind_async("FSMakeDirAsync", "FSMakeDir", 7);
    bind_async("FSOpenDirAsync", "FSOpenDir", 8);
    bind_async("FSReadDirAsync", "FSReadDir", 8);
    bind_async("FSRewindDirAsync", "FSRewindDir", 7);
    bind_async("FSFlushFileAsync", "FSFlushFile", 7);
    bind_async("FSIsEofAsync", "FSIsEof", 7);
    // nn_save async twins: same FSAsyncData completion as the FS commands.
    bind_async("SAVEFlushQuotaAsync", "SAVEFlushQuota", 7, "nn_save");
    bind_async("SAVERollbackQuotaAsync", "SAVERollbackQuota", 7, "nn_save");
    bind_async("SAVEMakeDirAsync", "SAVEMakeDir", 8, "nn_save");
    bind_async("SAVERemoveAsync", "SAVERemove", 8, "nn_save");
    bind_async("SAVEGetStatAsync", "SAVEGetStat", 9, "nn_save");
    bind_async("SAVEOpenDirAsync", "SAVEOpenDir", 9, "nn_save");
    bind_async("SAVEOpenFileAsync", "SAVEOpenFile", 10, "nn_save");
    // FSGetAsyncResult(OSMessage*) -> FSAsyncResult* (the message payload).
    runtime.register_handler(
        "coreinit", "FSGetAsyncResult",
        [this](CPUContext& cpu, GuestMemory&) {
            cpu.gpr[3] = memory_.read32(cpu.gpr[3], cpu.pc);
            return HleAction::return_to_lr;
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
    // FSGetErrorCodeForViewer: like FSGetLastErrorCodeForViewer, no viewer
    // error code (Cemu returns none for ordinary command failures).
    bind("coreinit", "FSGetErrorCodeForViewer", [this](CPUContext& cpu) {
        if (!fs_initialized_) {
            return kErrorNotInit;
        }
        return clients_.contains(cpu.gpr[3]) ? kErrorOk : kErrorInvalidClient;
    });
}
// nustate (savestate.h). Open files are stored by kind + root-relative path
// (0 content, 1 save, 2 absolute, 3 the system language file) and re-opened on
// load against this process's roots (a state taken on one Mac loads on another).
void CafeFilesystem::state_io(state::Archive& ar) {
    ar.fields(fs_initialized_, save_initialized_, next_handle_, clients_,
              current_directories_, commands_, command_priorities_, last_errors_,
              notifications_, directories_);
    const auto under = [](const std::filesystem::path& root,
                          const std::filesystem::path& path) -> std::optional<std::string> {
        if (root.empty()) return std::nullopt;
        const auto rel = path.lexically_relative(root);
        if (rel.empty() || *rel.begin() == "..") return std::nullopt;
        return rel.generic_string();
    };
    uint64_t n = ar.count(files_.size());
    if (ar.schema()) {
        // nustate2: one open-file record stands for the list.
        uint32_t h{};
        uint8_t kind{};
        std::string where;
        File file;
        ar.fields(h, kind, where, file.client, file.decoded_contents, file.position, file.read,
                  file.write, file.append, file.namespace_writable, file.system_language,
                  file.save_quota);
        return;
    }
    if (ar.saving()) {
        for (auto& [handle, file] : files_) {
            if (file.write) file.stream.flush();
            uint32_t h = handle;
            uint8_t kind = 2;
            std::string where = file.path.generic_string();
            if (file.system_language) {
                kind = 3;
            } else if (auto c = under(content_root_, file.path)) {
                kind = 0;
                where = *c;
            } else if (auto sv = save_root_ ? under(*save_root_, file.path) : std::nullopt) {
                kind = 1;
                where = *sv;
            }
            ar.fields(h, kind, where, file.client, file.decoded_contents, file.position, file.read,
                      file.write, file.append, file.namespace_writable, file.system_language,
                      file.save_quota);
        }
        return;
    }
    files_.clear();
    for (uint64_t i = 0; i < n; ++i) {
        uint32_t h{};
        uint8_t kind{};
        std::string where;
        File file;
        ar.fields(h, kind, where, file.client, file.decoded_contents, file.position, file.read,
                  file.write, file.append, file.namespace_writable, file.system_language,
                  file.save_quota);
        if (kind == 3) {
            file.path = where;
            files_.emplace(h, std::move(file));
            continue;
        }
        if (kind == 0) file.path = content_root_ / where;
        else if (kind == 1 && save_root_) file.path = *save_root_ / where;
        else file.path = where;
        if (kind == 0 && !file.write) {
            if (const auto relative = wua_relative(file.path)) {
                file.wua_buf = wua_->open_file(*relative);
                if (!file.wua_buf)
                    throw state::StateError("save state: cannot re-open " + *relative +
                                            " in the title archive (another title?)");
                auto stored = files_.emplace(h, std::move(file)).first;
                static_cast<std::ios&>(stored->second.stream).rdbuf(stored->second.wua_buf.get());
                continue;
            }
            if (auto* pack = content_pack(content_root_)) {
                const auto node = pack->find(where);
                if (!node || node->is_dir || !(file.wua_buf = pack->open_stream(node->file)))
                    throw state::StateError("save state: cannot re-open " + where + " in the content pack");
                auto stored = files_.emplace(h, std::move(file)).first;
                static_cast<std::ios&>(stored->second.stream).rdbuf(stored->second.wua_buf.get());
                continue;
            }
        }
        auto flags = std::ios::binary;
        if (file.read) flags |= std::ios::in;
        if (file.write) flags |= std::ios::out;
        if (file.append) flags |= std::ios::app;
        file.stream.open(file.path, flags);
        if (!file.stream.is_open() && file.write) {
            // A save file the state's machine had created: create it here.
            file.stream.open(file.path, (flags & ~std::ios::in) | std::ios::out);
        }
        if (!file.stream.is_open() && file.decoded_contents.empty()) {
            throw state::StateError("save state: cannot re-open " + file.path.string());
        }
        files_.emplace(h, std::move(file));
    }
}
} // namespace nwii::runtime
