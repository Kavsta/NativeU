// nxdgather NWIIU_NX_DEPTH_GATHER=off|fetch|r32f (default off): fix arms for "HW brighter on shadow-map PCF draws"
// (nxright: Yoshi's shadow maps are ZF32_X24S8 render textures read with textureGather + ALU compare; the console
// returns "lit" where Metal and Ryujinx return shadowed; proof = nxshbench NXSH_GATHERPROBE=1, nx/gatherprobe.h).
//   r32f  runtime only: every sampled ZF32_X24S8 texture gets an RG32_Float image view of the same memory (same
//         8-byte texel, red = the depth float), swizzle R,R,R,1 like the depth TIC, so TLD4 reads a colour format.
//         No shader or pack change. Render-target use is untouched (only the sampling descriptor changes).
//   fetch shader side: DKSH built with nx_dksh_build --depth-gather=fetch (every non-shadow 2D textureGather ->
//         4 texelFetch, clamp-to-edge; dk_glsl rewrite_gather_fetch) sit as loose files in NWIIU_NX_DG_DIR (only the
//         shaders that gather, all their variant names); with the word on, a DKSH whose file name is in that folder
//         is loaded from there BEFORE the pack (the pack stays the stock one, no 570 MB second pack on the card).
//   cmp   not offered: the captured shadow samplers have depth compare OFF (TSC) and the translator emits a plain
//         gather + ALU compare (Latte FETCH4, no compare gather), so there is no compare mode to restore. Parses
//         as off (logged as unknown).
// Pure: no deko3d types (format numbers = DkImageFormat values), host-tested in tests/nx_depth_gather_test.cpp.
#pragma once

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace nwii::nx::depthgather {

enum class Mode : uint8_t { off = 0, fetch, r32f };

constexpr uint32_t kFmtRG32_Float = 22, kFmtZF32_X24S8 = 45;  // DkImageFormat

// empty / off / 0 -> off; fetch; r32f / 1 -> r32f; anything else (cmp too) -> off with known = false
inline Mode parse(const char* v, bool* known = nullptr) {
    if (known) *known = true;
    if (!v || !*v || !std::strcmp(v, "off") || !std::strcmp(v, "0")) return Mode::off;
    if (!std::strcmp(v, "fetch")) return Mode::fetch;
    if (!std::strcmp(v, "r32f") || !std::strcmp(v, "1")) return Mode::r32f;
    if (known) *known = false;
    return Mode::off;
}
inline const char* name(Mode m) { return m == Mode::fetch ? "fetch" : m == Mode::r32f ? "r32f" : "off"; }

// View format for the sampling descriptor of an image of `image_fmt`: 0 = keep (deko3d default view).
inline uint32_t view_format(Mode m, uint32_t image_fmt) {
    return m == Mode::r32f && image_fmt == kFmtZF32_X24S8 ? kFmtRG32_Float : 0;
}
// File name of a DKSH path (the override folder is flat: "<hash16>[.af|.p<bits>].<stage>.dksh")
inline const char* file_name(const char* path) {
    const char* s = std::strrchr(path, '/');
    return s ? s + 1 : path;
}
// a name the override folder may hold: ends in .dksh, no path separators, not hidden
inline bool override_name_ok(const char* n) {
    const size_t l = std::strlen(n);
    return l > 5 && n[0] != '.' && !std::strchr(n, '/') && std::strcmp(n + l - 5, ".dksh") == 0;
}

// The swizzle (0-3 = R G B A, 4 = zero, 5 = one) such a view needs to read like the depth TIC (R, R, R, 1).
constexpr uint8_t kDepthLikeSwizzle[4] = {0, 0, 0, 5};

// nxdgather2: the fetch override set must match the pack + words of the run. The DKSH in NWIIU_NX_DG_DIR are rebuilt
// with the build flags of ONE pack (cg3opt: --alpha-hw for the pack's meta/alpha_hw rows, --rsw-fold); loaded into a
// run whose pack/words do not apply those (rig 12-26: cg2 pack, no NWIIU_NX_HW_ALPHA / RSW_VIEW) the alpha-stripped
// shaders lose their alpha test and the rsw-folded ones ignore the component map = a different picture that has
// nothing to do with the gather. The folder carries dg_build.txt ("alpha_hw=<rows>", "rsw_fold=0|1", optional
// "pack=<name>", '#' comments); the runtime uses the set only when it fits, else the pack's own shaders stay.
struct Manifest {
    bool present{};
    int alpha_hw{-1};  // rows built with --alpha-hw (-1 = line missing)
    int rsw_fold{-1};  // 1 = built with --rsw-fold (-1 = line missing)
    std::string pack;
};
inline Manifest parse_manifest(const char* text) {
    Manifest m;
    if (!text) return m;
    m.present = true;
    for (const char* l = text; *l;) {
        const char* e = std::strchr(l, '\n');
        std::string line(l, e ? size_t(e - l) : std::strlen(l));
        l = e ? e + 1 : l + line.size();
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        const size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        char* end = nullptr;
        const long n = std::strtol(v.c_str(), &end, 10);
        const bool num = !v.empty() && end && *end == '\0' && n >= 0 && n < (1L << 30);
        if (k == "alpha_hw" && num) m.alpha_hw = int(n);
        else if (k == "rsw_fold" && num && n <= 1) m.rsw_fold = int(n);
        else if (k == "pack") m.pack = v;
    }
    return m;
}
// null = the set fits this run; otherwise the reason it is not used (one log line)
inline const char* manifest_mismatch(const Manifest& m, bool hw_alpha_on, bool rsw_view_on) {
    if (!m.present) return "no dg_build.txt in the folder (build flags unknown)";
    if (m.alpha_hw < 0 || m.rsw_fold < 0) return "dg_build.txt lacks alpha_hw= / rsw_fold=";
    if (m.alpha_hw > 0 && !hw_alpha_on) return "set built with --alpha-hw but the GPU alpha test is off (NWIIU_NX_HW_ALPHA / pack meta)";
    if (m.alpha_hw == 0 && hw_alpha_on) return "set built without --alpha-hw but the GPU alpha test is on";
    if (m.rsw_fold == 1 && !rsw_view_on) return "set built with --rsw-fold but RSW views are off (NWIIU_NX_RSW_VIEW / pack meta)";
    if (m.rsw_fold == 0 && rsw_view_on) return "set built without --rsw-fold but RSW views are on";
    return nullptr;
}

}  // namespace nwii::nx::depthgather
