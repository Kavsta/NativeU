#pragma once
// nxpicker (2026-12-24): one NRO, many settings files. <NRO folder>/profiles/<name>.txt are env files; one is picked
// at start (menu: nx_profile_menu.cpp) and applied over the title env.txt and the folder env.txt. No profiles folder =
// plain env.txt. NWIIU_NX_PROFILE=<name> (from either env.txt) skips the menu. Everything but the console is here.
#include "nwiiu/analyzer/hash.h"
#include "nx/entry_logs.h"
#include "nx/env_overlay.h"

#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace nwii::nx::profiles {

struct Profile {
    std::string name;         // file name without .txt
    std::string path;
    std::string description;  // first "# " comment line
    std::string sha;          // first 8 hex digits of the file's SHA-256
};

inline std::string description_of(std::string_view text) {
    while (!text.empty()) {
        const auto eol = text.find('\n');
        std::string_view line = text.substr(0, eol);
        text.remove_prefix(eol == std::string_view::npos ? text.size() : eol + 1);
        if (line.substr(0, 2) != "# ") continue;
        const auto first = line.find_first_not_of(" \t\r", 1);
        if (first == std::string_view::npos) continue;
        const auto last = line.find_last_not_of(" \t\r");
        return std::string(line.substr(first, last - first + 1));
    }
    return {};
}

inline bool name_less(const std::string& a, const std::string& b) {
    const auto low = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    const size_t n = std::min(a.size(), b.size());
    for (size_t i = 0; i < n; ++i)
        if (low(a[i]) != low(b[i])) return low(a[i]) < low(b[i]);
    return a.size() != b.size() ? a.size() < b.size() : a < b;
}

inline std::string read_text(const std::string& path) {
    std::string text;
    if (FILE* f = std::fopen(path.c_str(), "rb")) {
        char buf[1024];
        for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) != 0;) text.append(buf, n);
        std::fclose(f);
    }
    return text;
}

// *.txt files of the folder, sorted by name; dot files (macOS "._x.txt") left out.
inline std::vector<Profile> scan(const std::string& dir) {
    std::vector<Profile> out;
    DIR* d = opendir(dir.c_str());
    if (d == nullptr) return out;
    while (const dirent* e = readdir(d)) {
        const std::string_view file = e->d_name;
        if (file.size() <= 4 || file[0] == '.' || file.substr(file.size() - 4) != ".txt") continue;
        Profile p;
        p.name = file.substr(0, file.size() - 4);
        p.path = dir + "/" + std::string(file);
        struct stat st {};
        if (stat(p.path.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
        const std::string text = read_text(p.path);
        p.description = description_of(text);
        p.sha = nwiiu::analyzer::sha256({reinterpret_cast<const uint8_t*>(text.data()), text.size()}).substr(0, 8);
        out.push_back(std::move(p));
    }
    closedir(d);
    std::sort(out.begin(), out.end(), [](const Profile& a, const Profile& b) { return name_less(a.name, b.name); });
    return out;
}

inline int index_of(const std::vector<Profile>& list, std::string_view name) {
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].name == name) return static_cast<int>(i);
    return -1;
}

inline std::string read_last(const std::string& dir) {
    std::string name = read_text(dir + "/.last");
    while (!name.empty() && (name.back() == '\n' || name.back() == '\r' || name.back() == ' ')) name.pop_back();
    return name;
}

inline void write_last(const std::string& dir, const std::string& name) {
    const std::string path = dir + "/.last", tmp = path + ".new";
    FILE* f = std::fopen(tmp.c_str(), "w");
    if (f == nullptr) return;
    const bool ok = std::fputs((name + "\n").c_str(), f) >= 0;
    if (std::fclose(f) != 0 || !ok) return;
    std::remove(path.c_str());  // Horizon's rename does not replace
    std::rename(tmp.c_str(), path.c_str());
}

// Name under /nxport/runs/. A name too long for dir_name gets a hash so two profiles never share a folder.
inline std::string run_name(const std::string& name) {
    if (name.size() <= 32) return entrylog::dir_name(name.c_str());
    const std::string tag = nwiiu::analyzer::sha256({reinterpret_cast<const uint8_t*>(name.data()), name.size()}).substr(0, 6);
    return entrylog::dir_name((name.substr(0, 25) + "-" + tag).c_str());
}

// ---- menu input. `held` = the pad's held buttons as these bits; `ms` = time since the previous step.
inline constexpr uint32_t kUp = 1, kDown = 2, kA = 4, kB = 8, kOther = 16;
inline constexpr uint32_t kTouch = 32;  // nxhandheldA: a tap on the touch screen runs (handheld needs no button)
inline constexpr int kCountdownMs = 5000;
inline constexpr int kGraceMs = 300;  // the A that started the NRO is still down; hid may have no sample yet

enum class Act { stay, run, plain };

// Raw libnx HidNpadButton bits (A0 B1 X2 ZR9 Plus10 Up13 Right14 Down15, sticks 16-23) -> menu keys. Several keys run
// the entry because on HW (best27) A did not arrive while Up/Down did; stick directions never run (drift).
inline constexpr uint64_t kPadRun = 1u << 0 | 1u << 2 | 1u << 9 | 1u << 10 | 1u << 14, kPadPlain = 1u << 1,
                          kPadUp = 1u << 13 | 1u << 17 | 1u << 21, kPadDown = 1u << 15 | 1u << 19 | 1u << 23;
inline uint32_t menu_bits(uint64_t pad) {
    return (pad & kPadUp ? kUp : 0) | (pad & kPadDown ? kDown : 0) | (pad & kPadRun ? kA : 0) |
           (pad & kPadPlain ? kB : 0) | (pad & ~(kPadUp | kPadDown | kPadRun | kPadPlain) ? kOther : 0);
}

// Console layout (nx_profile_menu.cpp, 80x45 cells on 1280x720 = 16 px each): header line, blank line, then up to
// `rows` profile lines from first_row(). A tap at y (pixels) on a profile line picks that profile; -1 = not on one.
inline constexpr int kCellPx = 16, kListTopLine = 2;
inline size_t first_row(size_t index, size_t rows) { return index < rows ? 0 : index - rows + 1; }
inline int touch_row(int y, size_t index, size_t count, size_t rows) {
    if (y < kListTopLine * kCellPx) return -1;
    const size_t line = static_cast<size_t>(y / kCellPx - kListTopLine);
    const size_t row = first_row(index, rows) + line;
    return line < rows && row < count ? static_cast<int>(row) : -1;
}

struct Menu {
    size_t count;
    size_t index;
    int countdown_ms;  // < 0: none (cancelled by input)
    uint32_t prev = ~0u;
    int age_ms = 0;

    // No .last (first launch): the first entry auto-starts, so an unattended or stuck-button start never waits for ever.
    Menu(size_t n, int last)
        : count(n), index(last < 0 ? 0 : static_cast<size_t>(last)), countdown_ms(kCountdownMs) {}

    int seconds_left() const { return countdown_ms < 0 ? -1 : (countdown_ms + 999) / 1000; }

    Act step(uint32_t held, int ms) {
        age_ms += ms;
        const uint32_t down = age_ms < kGraceMs ? 0 : held & ~prev;
        prev = held;
        if (down != 0) {
            countdown_ms = -1;
            if (down & (kA | kTouch)) return Act::run;
            if (down & kB) return Act::plain;
            if (down & kUp) index = (index + count - 1) % count;
            if (down & kDown) index = (index + 1) % count;
        } else if (countdown_ms >= 0) {
            countdown_ms = std::max(0, countdown_ms - ms);
            if (countdown_ms == 0) return Act::run;
        }
        return Act::stay;
    }
};

struct Result {
    std::string name, sha;  // empty: no profile (plain env.txt)
    std::string path, overlay, missing;
    int base_keys = -1, overlay_keys = -1, profile_keys = -1;
};

// The env layers of one launch: <title_dir>/env.txt, then the NRO folder's env.txt (another folder only), then the
// chosen profile. load: int(const char* path) (keys set, -1 = no file). menu: int(const std::vector<Profile>&, int last)
// -> index, -1 = plain. A chosen profile is also NWIIU_NX_ENTRY (the run folder name, nx/entry_logs.h).
template <class Load, class MenuFn>
Result apply_layers(const char* argv0, std::string_view title_dir, Load&& load, MenuFn&& menu,
                    const std::string& overlay_override = {}) {
    Result r;
    r.base_keys = load((std::string(title_dir) + "/env.txt").c_str());
    r.overlay = overlay_override.empty() ? envov::overlay_path(argv0, title_dir) : overlay_override;
    if (!r.overlay.empty()) r.overlay_keys = load(r.overlay.c_str());
    std::string folder = argv0 != nullptr ? envov::folder_of(argv0) : std::string();
    if (folder.empty() || folder == "/") {
        // test rigs launch the NRO without a path: NWIIU_NX_PROFILE_DIR (title env.txt) names the folder instead.
        const char* forced = std::getenv("NWIIU_NX_PROFILE_DIR");
        if (forced == nullptr || forced[0] == '\0') return r;
        folder = forced;
    }
    const std::string dir = folder + "/profiles";
    const std::vector<Profile> list = scan(dir);
    int pick = -1;
    if (const char* want = std::getenv("NWIIU_NX_PROFILE"); want != nullptr && want[0] != '\0') {
        pick = index_of(list, want);
        if (pick < 0) r.missing = want;
    } else if (!list.empty()) {
        pick = menu(list, index_of(list, read_last(dir)));
        if (pick >= 0) write_last(dir, list[static_cast<size_t>(pick)].name);
    }
    if (pick < 0 || pick >= static_cast<int>(list.size())) return r;
    const Profile& p = list[static_cast<size_t>(pick)];
    r.name = p.name;
    r.sha = p.sha;
    r.path = p.path;
    r.profile_keys = load(p.path.c_str());
    setenv("NWIIU_NX_ENTRY", run_name(p.name).c_str(), 1);
    return r;
}

}  // namespace nwii::nx::profiles
