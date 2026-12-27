#pragma once
// bootimg: load the boot picture from a mounted title (folder or .wua). Split from boot_image.h (pure, host-tested)
// because the .wua reader needs the runtime library.
#include "runtime/boot_image.h"
#include "runtime/wua_vfs.h"

namespace nwii::runtime::bootimg {

inline bool load_title(const std::filesystem::path& root, Image& out, const char* file_override = nullptr,
                       const char* wua_title = nullptr) {
    if (file_override == nullptr || file_override[0] == '\0') {
        if (wua::is_wua_file(root)) {
            std::string error;
            auto ar = wua::Archive::open(root, wua_title ? wua_title : "", &error);
            if (!ar) return false;
            const auto node = ar->find("meta/bootTvTex.tga");
            if (!node || node->is_dir || node->size == 0 || node->size > kMaxFileBytes) return false;
            std::vector<uint8_t> bytes(static_cast<size_t>(node->size));
            return ar->read(*node, 0, node->size, bytes.data()) == node->size &&
                   decode_tga(bytes.data(), bytes.size(), out);
        }
    }
    return load_from_folder(root, out, file_override);
}

}  // namespace nwii::runtime::bootimg
