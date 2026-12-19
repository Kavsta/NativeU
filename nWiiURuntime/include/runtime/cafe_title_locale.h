#pragma once

#include "runtime/cafe_locale.h"
#include "runtime/wua_vfs.h"

#include <fstream>
#include <string>

namespace nwii::runtime {

// Packaged titles supply validated settings through the launcher. Direct
// runtime users can also launch an extracted folder or the mounted WUA view.
inline std::string cafe_title_metadata(const std::filesystem::path& root,
                                       wua::Archive* archive) {
    constexpr size_t limit = 512 * 1024;
    constexpr auto name = "meta/meta.xml";
    if (archive) {
        const auto node = archive->find(name);
        if (!node || node->is_dir || !node->size || node->size > limit) return {};
        std::string xml(node->size, '\0');
        if (archive->read(*node, 0, node->size, xml.data()) != node->size) return {};
        return xml;
    }
    if (root.empty()) return {};
    std::ifstream in(root / name, std::ios::binary | std::ios::ate);
    const auto size = in.tellg();
    if (size <= 0 || size > limit) return {};
    std::string xml(static_cast<size_t>(size), '\0');
    in.seekg(0);
    if (!in.read(xml.data(), static_cast<std::streamsize>(xml.size()))) return {};
    return xml;
}

inline std::string_view cafe_meta_field(std::string_view xml, std::string_view key) {
    const std::string tag = "<" + std::string(key);
    auto pos = xml.find(tag);
    if (pos == xml.npos) return {};
    pos += tag.size();
    if (pos == xml.size() || std::string_view(" \r\n\t>").find(xml[pos]) == xml.npos) return {};
    pos = xml.find('>', pos);
    if (pos == xml.npos) return {};
    pos = xml.find_first_not_of(" \r\n\t", pos + 1);
    if (pos == xml.npos) return {};
    const auto end = xml.find("</" + std::string(key) + ">", pos);
    if (end == xml.npos || end == pos) return {};
    const auto value = xml.substr(pos, end - pos);
    return value.substr(0, value.find_last_not_of(" \r\n\t") + 1);
}

inline uint64_t cafe_meta_hex(std::string_view digits) {
    if (digits.empty()) return 0;
    uint64_t value{};
    const auto end = digits.data() + digits.size();
    const auto [ptr, error] = std::from_chars(digits.data(), end, value, 16);
    return error == std::errc{} && ptr == end ? value : 0;
}

inline uint64_t cafe_base_title_id(std::string_view xml) {
    const auto digits = cafe_meta_field(xml, "title_id");
    if (digits.size() != 16) return 0;
    const auto id = cafe_meta_hex(digits);
    // An update overlay can supply its own meta.xml. Keep DLC distinct.
    return (id >> 32) == 0x0005000E ? 0x0005000000000000ULL | (id & 0xFFFFFFFF) : id;
}

inline CafeLocale cafe_title_locale(std::string_view xml) {
    auto mask = cafe_meta_hex(cafe_meta_field(xml, "region"));
    if (mask == 0) {
        // Keep the builder's product hint limited to console settings. It
        // never identifies an executable or enables a title-specific fix.
        const auto code = cafe_meta_field(xml, "product_code");
        if (code.size() == 10 && code.starts_with("WUP-P-") &&
            code.substr(6, 3).find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == code.npos) {
            if (code.back() == 'J') mask = 1;
            if (code.back() == 'E') mask = 2;
        }
    }
    return cafe_locale(mask <= UINT32_MAX ? static_cast<uint32_t>(mask) : 0,
                       std::getenv("NWIIU_SYSTEM_REGION"),
                       std::getenv("NWIIU_SYSTEM_LANGUAGE"),
                       std::getenv("NWIIU_COUNTRY_ID"));
}

// Older Color Splash boots without language.txt request truncated keys
// for the title, panel and battle assets. Never alias a different game's
// missing file or rewrite a complete, already-localized path.
inline std::string cafe_localized_alias(uint64_t title, std::string_view path,
                                        const CafeLocale& locale) {
    const bool matching_prefix =
        (title == 0x000500001F600B00ULL && path.ends_with(".EUR_")) ||
        (title == 0x000500001F600A00ULL && path.ends_with(".USA_"));
    if (!matching_prefix || !path.starts_with("Graphics/")) return {};
    std::string result{path};
    result += locale.language_code();
    result += ".bfres.lz";
    return result;
}

} // namespace nwii::runtime
