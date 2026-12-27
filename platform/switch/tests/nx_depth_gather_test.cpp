// nxdgather: NWIIU_NX_DEPTH_GATHER word parse + r32f view rule (nx/depth_gather.h). Synthetic.
#include "nx/depth_gather.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace dg = nwii::nx::depthgather;
// DkImageFormat numbers (deko3d.h order) and bytes per texel, spelled out (this line has no nxref table)
namespace xr {
constexpr uint32_t kRGBA8_Unorm = 28, kRG32_Float = 22, kZF32 = 43, kZ24S8 = 44, kZF32_X24S8 = 45, kRGBA_BC1 = 57;
struct Fb { uint32_t bytes; };
inline Fb format_block(uint32_t f) { return {f == kZF32_X24S8 || f == kRG32_Float ? 8u : 4u}; }
}  // namespace xr

static void require(bool ok, const char* what) {
    if (!ok) { std::fprintf(stderr, "FAIL: %s\n", what); std::exit(1); }
}

int main() {
    bool known = false;
    require(dg::parse(nullptr, &known) == dg::Mode::off && known, "null -> off");
    require(dg::parse("", &known) == dg::Mode::off && known, "empty -> off");
    require(dg::parse("off", &known) == dg::Mode::off && known, "off");
    require(dg::parse("0") == dg::Mode::off, "0");
    require(dg::parse("fetch", &known) == dg::Mode::fetch && known, "fetch");
    require(dg::parse("r32f", &known) == dg::Mode::r32f && known, "r32f");
    require(dg::parse("1") == dg::Mode::r32f, "1 -> r32f");
    require(dg::parse("cmp", &known) == dg::Mode::off && !known, "cmp not offered");
    require(dg::parse("R32F", &known) == dg::Mode::off && !known, "case sensitive");
    require(std::string(dg::name(dg::Mode::r32f)) == "r32f" && std::string(dg::name(dg::Mode::fetch)) == "fetch", "names");
    // the format numbers are deko3d's (cross-checked with the nxref table, which mirrors deko3d.h)
    require(dg::kFmtZF32_X24S8 == xr::kZF32_X24S8 && dg::kFmtRG32_Float == xr::kRG32_Float, "format numbers");
    // same bytes per texel: the view reads the same memory texel for texel
    require(xr::format_block(xr::kZF32_X24S8).bytes == xr::format_block(xr::kRG32_Float).bytes, "same bpp");
    // only r32f and only ZF32_X24S8 get a view override
    require(dg::view_format(dg::Mode::r32f, xr::kZF32_X24S8) == xr::kRG32_Float, "r32f view");
    for (uint32_t f : {xr::kZF32, xr::kZ24S8, xr::kRGBA8_Unorm, xr::kRG32_Float, xr::kRGBA_BC1})
        require(dg::view_format(dg::Mode::r32f, f) == 0, "other formats keep their view");
    require(dg::view_format(dg::Mode::off, xr::kZF32_X24S8) == 0, "off keeps");
    require(dg::view_format(dg::Mode::fetch, xr::kZF32_X24S8) == 0, "fetch is shader side");
    require(dg::kDepthLikeSwizzle[0] == 0 && dg::kDepthLikeSwizzle[1] == 0 && dg::kDepthLikeSwizzle[2] == 0 &&
                dg::kDepthLikeSwizzle[3] == 5, "swizzle R,R,R,1");
    require(std::string(dg::file_name("sdmc:/switch/nxport-yoshi/dksh_cg/eb4a6829ae62ea15.af.frag.dksh")) ==
                "eb4a6829ae62ea15.af.frag.dksh", "file name");
    require(std::string(dg::file_name("x.frag.dksh")) == "x.frag.dksh", "file name no dir");
    require(dg::override_name_ok("7a8815c0f99744c4.frag.dksh") && dg::override_name_ok("7a8815c0f99744c4.p101.frag.dksh"),
            "override names");
    require(!dg::override_name_ok(".frag.dksh") && !dg::override_name_ok("._7a88.frag.dksh") &&
                !dg::override_name_ok("7a88.frag.glsl") && !dg::override_name_ok("a/b.dksh") && !dg::override_name_ok(""),
            "override names refused");
    // nxdgather2: the override set fits the run only when its build flags match the pack + words (rig 12-26:
    // cg3opt-built set in a cg2 run without HW_ALPHA / RSW_VIEW changed the picture on 56-64 % of pixels)
    {
        const auto none = dg::parse_manifest(nullptr);
        require(!none.present && dg::manifest_mismatch(none, true, true) != nullptr, "no manifest = not used");
        const auto cg3 = dg::parse_manifest("# dksh_dg_fetch for cg3opt\nalpha_hw=17\r\nrsw_fold=1\npack=shaders-cg3opt.nxpak\n");
        require(cg3.present && cg3.alpha_hw == 17 && cg3.rsw_fold == 1 && cg3.pack == "shaders-cg3opt.nxpak", "manifest parse");
        require(dg::manifest_mismatch(cg3, true, true) == nullptr, "cg3opt set in a cg3opt run (hw alpha + rsw views)");
        require(dg::manifest_mismatch(cg3, false, false) != nullptr, "cg3opt set in the rig's cg2 run refused");
        require(dg::manifest_mismatch(cg3, false, true) != nullptr, "alpha-hw set without the GPU alpha test refused");
        require(dg::manifest_mismatch(cg3, true, false) != nullptr, "rsw-folded set without rsw views refused");
        const auto plain = dg::parse_manifest("alpha_hw=0\nrsw_fold=0");
        require(dg::manifest_mismatch(plain, false, false) == nullptr, "plain set in a plain run");
        require(dg::manifest_mismatch(plain, true, false) != nullptr && dg::manifest_mismatch(plain, false, true) != nullptr,
                "plain set in a folded run refused");
        require(dg::manifest_mismatch(dg::parse_manifest("alpha_hw=0\n"), false, false) != nullptr, "rsw_fold line missing");
        require(dg::manifest_mismatch(dg::parse_manifest("alpha_hw=x\nrsw_fold=2\n"), false, false) != nullptr, "bad values");
    }
    std::printf("nx_depth_gather_test: ok\n");
    return 0;
}
