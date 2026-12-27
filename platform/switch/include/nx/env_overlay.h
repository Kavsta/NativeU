#pragma once
// nxbest4 (2026-12-23): per-entry env overlay. hbmenu shows one entry per folder, so a test variant lives in its own
// folder (/switch/<variant>/<x>.nro + env.txt) and still reads the title folder (content, shaders, env.txt). The early
// env loader reads the title's env.txt first, then <folder of argv[0]>/env.txt when that folder differs (overlay keys win).
#include <string>
#include <string_view>

namespace nwii::nx::envov {

// "sdmc:/switch/a/b.nro" -> "/switch/a" (device prefix and trailing slashes dropped; "" when there is no folder).
inline std::string folder_of(std::string_view path) {
    if (const auto colon = path.find(":/"); colon != std::string_view::npos && path.find('/') > colon) path.remove_prefix(colon + 1);
    const auto slash = path.rfind('/');
    if (slash == std::string_view::npos) return {};
    std::string dir(path.substr(0, slash));
    while (dir.size() > 1 && dir.back() == '/') dir.pop_back();
    return dir;
}

inline std::string normal_dir(std::string_view dir) {
    if (const auto colon = dir.find(":/"); colon != std::string_view::npos && dir.find('/') > colon) dir.remove_prefix(colon + 1);
    std::string d(dir);
    while (d.size() > 1 && d.back() == '/') d.pop_back();
    return d;
}

// Overlay env file for this launch, or "" (no argv[0], no folder, or the NRO sits in the title folder itself).
inline std::string overlay_path(const char* argv0, std::string_view title_dir) {
    if (argv0 == nullptr || argv0[0] == '\0') return {};
    const std::string dir = folder_of(argv0);
    if (dir.empty() || dir == "/") return {};
    if (dir == normal_dir(title_dir)) return {};
    return dir + "/env.txt";
}

// One env.txt line: KEY=VALUE. '#' at the start, or after a space/tab, begins a comment (an inline comment left in the
// value turned "WORD=0  # why" into ON, 2026-12-24). False = blank, comment or no KEY=.
inline bool parse_line(std::string_view line, std::string& key, std::string& value) {
    for (size_t i = 1; i < line.size(); ++i)
        if (line[i] == '#' && (line[i - 1] == ' ' || line[i - 1] == '\t')) {
            line = line.substr(0, i);
            break;
        }
    while (!line.empty() && (line.back() == '\n' || line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
        line.remove_suffix(1);
    if (line.empty() || line[0] == '#') return false;
    const auto eq = line.find('=');
    if (eq == std::string_view::npos || eq == 0) return false;
    key = line.substr(0, eq);
    value = line.substr(eq + 1);
    return true;
}

}  // namespace nwii::nx::envov
