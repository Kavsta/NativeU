// pmnx: per-title SD layout of a NativeU Switch build, so several titles (one NRO each) share one card.
// The title slug comes from the build (CMake NWIIU_NX_TITLE -> -DNWIIU_NX_TITLE_SLUG="..." on nx_platform.cpp; default
// "yoshi", the first port, so its paths stay byte-identical):
//   sdmc:/switch/nxport-<slug>/            env.txt, content/ (or content.wua), save/, dksh/, spv/, shaders.nxpak
//   sdmc:/nxport/<slug>_log.txt, <slug>_boot.txt   logs (stdout/stderr/frames stay in sdmc:/nxport/)
// The executable: NWIIU_NX_RPX (env) wins; else <root>/content.wua when present (a decrypted title kept as one
// .wua: exFAT cards / Ryujinx only, FAT32 caps files at 4 GiB); else <root>/content/code/<build default rpx>
// (NWIIU_NX_RPX_NAME, Yoshi pj023.rpx); else the only *.rpx in <root>/content/code.
// Header-only and free of libnx so the host tests can check the resolution (nx_title_paths_test).
#pragma once

#include <functional>
#include <string>
#include <vector>

#ifndef NWIIU_NX_RPX_NAME  // used by nx_main.cpp only
#define NWIIU_NX_RPX_NAME "pj023.rpx"
#endif

namespace nwii::nx::title {

// Defined once in nx_platform.cpp (compiled with -DNWIIU_NX_TITLE_SLUG), so every TU sees the same slug.
const char* slug();

// POSIX-style absolute path (libnx resolves "/..." on sdmc; std::filesystem treats it as absolute).
inline std::string root_for(const std::string& s) { return "/switch/nxport-" + s; }
inline std::string root() { return root_for(slug()); }
inline std::string path(const char* sub) { return root() + "/" + sub; }
inline std::string log_file_for(const std::string& s, const char* what) { return "sdmc:/nxport/" + s + "_" + what; }
inline std::string log_file(const char* what) { return log_file_for(slug(), what); }
// pmcsb31: the profile picker's title folder (env.txt base + profiles/, nx/profile_pick.h apply_layers) and the
// boot splash picture (NWIIU_SPLASH) of the running title. Yoshi: /switch/nxport-yoshi[/splash.img] as before.
inline std::string picker_root_for(const std::string& s) { return root_for(s); }
inline std::string picker_root() { return picker_root_for(slug()); }
inline std::string splash_file_for(const std::string& s) { return root_for(s) + "/splash.img"; }
inline std::string splash_file() { return splash_file_for(slug()); }

struct Input {
    std::string rpx;         // executable to load (for a .wua: the archive; the runner extracts its RPX)
    std::string title_root;  // what CafeFilesystem serves (content/code/meta parent, or the .wua)
    bool wua = false;
    std::string error;       // non-empty: nothing found
};

// exists(path) and list_rpx(dir) -> file names ending in .rpx; injected for the host test.
inline Input resolve_input(const std::string& root, const char* env_rpx, const std::string& default_rpx,
                           const std::function<bool(const std::string&)>& exists,
                           const std::function<std::vector<std::string>(const std::string&)>& list_rpx) {
    Input in;
    const auto parent2 = [](const std::string& p) {
        std::string r = p;
        for (int i = 0; i < 2; ++i) {
            const auto cut = r.find_last_of('/');
            r = cut == std::string::npos ? std::string() : r.substr(0, cut);
        }
        return r;
    };
    const auto is_wua = [](const std::string& p) {
        return p.size() > 4 && p.compare(p.size() - 4, 4, ".wua") == 0;
    };
    if (env_rpx != nullptr && env_rpx[0] != '\0') {
        in.rpx = env_rpx;
        in.wua = is_wua(in.rpx);
        in.title_root = in.wua ? in.rpx : parent2(in.rpx);
        return in;
    }
    const std::string wua = root + "/content.wua";
    if (exists(wua)) {
        in.rpx = in.title_root = wua;
        in.wua = true;
        return in;
    }
    const std::string code = root + "/content/code";
    if (!default_rpx.empty() && exists(code + "/" + default_rpx)) {
        in.rpx = code + "/" + default_rpx;
    } else {
        const auto found = list_rpx(code);
        if (found.size() == 1) {
            in.rpx = code + "/" + found.front();
        } else {
            in.error = found.empty() ? "no .rpx in " + code + " and no " + wua
                                     : std::to_string(found.size()) + " .rpx files in " + code + ": set NWIIU_NX_RPX";
            in.rpx = code + "/" + default_rpx;  // keeps the old behaviour: the loader reports the missing file
        }
    }
    in.title_root = root + "/content";
    return in;
}

}  // namespace nwii::nx::title
