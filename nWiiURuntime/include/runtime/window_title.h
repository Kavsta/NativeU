#pragma once
// Window titles read "NativeU - <Game>". The launcher exports the full title in
// NWIIU_WINDOW_TITLE; a bare game name (older launchers, profile defaults) gets
// the prefix here, and an unset title is just "NativeU".
#include <cstdio>
#include <string>

namespace nwii::runtime::wintitle {

inline constexpr const char* kPrefix = "NativeU";

inline std::string base(const char* env) {
    const std::string name = env != nullptr ? env : "";
    if (name.empty()) return kPrefix;
    const std::string prefix = kPrefix;
    if (name == prefix || name.compare(0, prefix.size() + 3, prefix + " - ") == 0) return name;
    return prefix + " - " + name;
}

// "NativeU - Game | 60.0 fps | 16.7 ms | swap N" (fps suffix is the title
// updater's existing format; show_fps=false returns the plain base title).
inline std::string with_fps(const std::string& base_title, double fps, unsigned swap,
                            bool show_fps = true) {
    if (!show_fps) return base_title;
    char buf[64];
    std::snprintf(buf, sizeof buf, " | %.1f fps | %.1f ms | swap %u", fps,
                  fps > 0 ? 1000.0 / fps : 0.0, swap);
    return base_title + buf;
}

}  // namespace nwii::runtime::wintitle
